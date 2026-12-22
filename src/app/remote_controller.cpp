#include "remote_controller.hpp"

#include "destinations_controller.hpp"
#include "entry_error.hpp"
#include "line_map_model.hpp"
#include "live_controller.hpp"
#include "live_sources.hpp"
#include "mixer_channel_model.hpp"
#include "mixer_controller.hpp"
#include "session_facade.hpp"
#include "stack_controller.hpp"
#include "side_view.hpp"
#include "store_problems.hpp"
#include "web_sources.hpp"

#include <seventhslide/remote/remote_protocol.hpp>

#include <QAbstractItemModel>
#include <QDateTime>
#include <QList>
#include <QLocale>
#include <QLoggingCategory>
#include <QModelIndex>

#include <algorithm>
#include <exception>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace seventhslide::app {
namespace {

// The same category as the server's own log of what each token ran.
Q_LOGGING_CATEGORY(lc_api_tokens, "seventhslide.api", QtInfoMsg)

/// ``token`` as the server needs it: the scopes it names that the API knows.
remote::TokenGrant grant_of(const library::ApiToken& token)
{
    remote::TokenGrant grant{.id = token.id, .name = token.name, .scopes = {}};
    for (const auto& name : token.scopes) {
        if (const auto scope = remote::protocol::scope_named(name)) {
            grant.scopes.push_back(*scope);
        }
    }
    return grant;
}

/// Now, as the store keeps a time: ISO 8601, in UTC.
std::string now_text()
{
    return QDateTime::currentDateTimeUtc().toString(Qt::ISODate).toStdString();
}

/// What a token with ``scopes`` may do, in words. Every token may read, so
/// a token's access is reading alone, or what it may do besides.
QString access_text(const std::vector<std::string>& scopes)
{
    QStringList granted;
    const auto add = [&](std::string_view scope, const QString& name) {
        if (std::find(scopes.begin(), scopes.end(), scope) != scopes.end()) {
            granted.push_back(name);
        }
    };
    add(library::k_scope_control, RemoteController::tr("Control"));
    add(library::k_scope_rundown, RemoteController::tr("Rundown"));
    add(library::k_scope_library, RemoteController::tr("Library"));
    add(library::k_scope_setup, RemoteController::tr("Setup"));
    return granted.isEmpty() ? RemoteController::tr("Read") : QLocale().createSeparatedList(granted);
}

/// Why there are no tokens to make or revoke: no registry was loaded.
QString no_token_store()
{
    return RemoteController::tr("Tokens are kept in this computer's data folder, which is not open.");
}

QVariantMap failed(const QString& error)
{
    return {{QStringLiteral("error"), error}};
}

}  // namespace

RemoteController::RemoteController(SessionFacade& facade, QObject* parent)
    : QObject(parent)
    , facade_(facade)
    , bridge_(facade)
    , server_(bridge_, this)
    , events_(facade,
              bridge_,
              {.wants = [this](remote::Event event) { return server_.wants(event); },
               .raise =
                   [this](remote::Event event, const nlohmann::json& data) {
                       server_.send_event(event, data);
                   }},
              this)
    , position_pushes_(std::chrono::milliseconds(250),
                       [this] {
                           server_.mark_dirty(remote::Section::Program);
                           server_.mark_dirty(remote::Section::Preview);
                       })
    , source_pushes_(std::chrono::milliseconds(250), [this] {
        bridge_.note_source_frame();
        server_.mark_dirty(remote::Section::Program);
        server_.mark_dirty(remote::Section::Preview);
    })
    , used_pushes_(std::chrono::minutes(1), [this] { Q_EMIT tokensChanged(); })
{
    connect(&server_, &remote::RemoteServer::runningChanged, this,
            &RemoteController::statusChanged);
    // A client subscribed or left: the feed reads the show only while
    // someone listens.
    connect(&server_, &remote::RemoteServer::eventsWantedChanged, &events_,
            &ShowEventFeed::listeners_changed);
    // The store is asked each time, as OpenLibrary makes it when the
    // registry loads.
    server_.set_tokens({
        .find = [this](std::string_view secret) -> std::optional<remote::TokenGrant> {
            const auto* store = token_store();
            if (store == nullptr) {
                return std::nullopt;
            }
            if (const auto token = store->find(secret)) {
                return grant_of(*token);
            }
            return std::nullopt;
        },
        .live = [this](std::string_view id) {
            const auto* store = token_store();
            return store != nullptr && store->find_id(id).has_value();
        },
        .used = [this](std::string_view id) { note_used(id); },
    });
    wire_facade_signals();
    connect(&facade_, &SessionFacade::appSettingsChanged, this,
            &RemoteController::apply_settings);
    apply_settings();
}

void RemoteController::wire_facade_signals()
{
    // Most mutations only emit the broad sessionChanged. Mark every section and
    // let RemoteServer's per-section diff drop the ones that did not change.
    connect(&facade_.library_show(), &ShowConsole::sessionChanged, this,
            [this] { server_.mark_all_dirty(); });
    StackController* stacks = facade_.library_show().stacks();
    connect(stacks, &StackController::stacksChanged, this,
            [this] { server_.mark_dirty(remote::Section::Stacks); });
    connect(stacks, &StackController::takeFadeMsChanged, this,
            [this] { server_.mark_dirty(remote::Section::Show); });
    // A focus switch changes the controller's view, not the rundown or outputs.
    connect(&facade_.library_show(), &ShowConsole::focusedStackChanged, this, [this] {
        for (const auto s : {remote::Section::Program, remote::Section::ProgramLines,
                             remote::Section::ProgramImages, remote::Section::Preview,
                             remote::Section::PreviewLines, remote::Section::PreviewImages}) {
            server_.mark_dirty(s);
        }
    });
    // Playback position rides in the program section, and a Preview's in the
    // preview section. Play state and length go at once; the clock, which
    // moves with every tick, goes at most four times a second (a phone's seek
    // bar and clock need no more).
    connect(&facade_.library_show(), &ShowConsole::mediaStateChanged, this, [this] {
        server_.mark_dirty(remote::Section::Program);
        server_.mark_dirty(remote::Section::Preview);
    });
    for (const auto& [view, section] :
         {std::pair{facade_.library_show().program(), remote::Section::Program},
          std::pair{facade_.library_show().preview(), remote::Section::Preview}}) {
        connect(view, &SideView::mediaPositionChanged, this,
                [this] { position_pushes_.poke(); });
        // A web page or a live source: what it says of itself (loading, a
        // problem, the page it is on) at once; its picture, as the clock, at
        // most four times a second.
        connect(view, &SideView::webStateChanged, this,
                [this, section] { server_.mark_dirty(section); });
        connect(view, &SideView::liveSourceStateChanged, this,
                [this, section] { server_.mark_dirty(section); });
    }
    if (WebSources* web = facade_.library_show().web_sources()) {
        connect(web, &WebSources::framesChanged, this, [this] { source_pushes_.poke(); });
    }
    if (LiveSources* live = facade_.library_show().live_sources()) {
        connect(live, &LiveSources::framesChanged, this, [this] { source_pushes_.poke(); });
    }
    // Switched on or off, or run out at the end.
    connect(stacks, &StackController::autoAdvanceChanged, this,
            [this] { server_.mark_dirty(remote::Section::AutoAdvance); });
    // A strip of the Audio Mixer set, here or there. (Strips that come and go
    // do so with sessionChanged.)
    MixerController* mixer = facade_.library_show().mixer();
    for (const MixerChannelModel* strips : {mixer->stacks(), mixer->outputs()}) {
        connect(strips, &QAbstractItemModel::dataChanged, this,
                [this] { server_.mark_dirty(remote::Section::Mixer); });
    }
    // Destinations switched, opened, closed or lost, here or there, and what
    // a stream or a card says of itself. (Outputs switched come with
    // sessionChanged.)
    DestinationsController* destinations = facade_.library_show().destinations();
    const auto push_destinations = [this] { server_.mark_dirty(remote::Section::Destinations); };
    connect(destinations, &DestinationsController::changed, this, push_destinations);
    connect(destinations, &DestinationsController::statusChanged, this, push_destinations);
    connect(destinations, &DestinationsController::liveOnChanged, this, push_destinations);
    // Line-map updates fire *before* present_frames. Flush now so the remote
    // sees the new cursor without waiting for the output render to finish.
    using Sections = std::vector<remote::Section>;
    for (const auto& [view, sections] :
         {std::pair{facade_.library_show().program(),
                    Sections{remote::Section::Program, remote::Section::ProgramLines,
                             remote::Section::ProgramImages}},
          std::pair{facade_.library_show().preview(),
                    Sections{remote::Section::Preview, remote::Section::PreviewLines,
                             remote::Section::PreviewImages}}}) {
        LineMapModel* lines = view->lines();
        if (lines == nullptr) {
            continue;
        }
        const auto push_lines = [this, sections] {
            for (const auto s : sections) {
                server_.mark_dirty(s);
            }
            server_.flush_now();
        };
        connect(lines, &QAbstractItemModel::dataChanged, this,
                [push_lines](const QModelIndex&, const QModelIndex&, const QList<int>&) {
                    push_lines();
                });
        connect(lines, &QAbstractItemModel::modelReset, this, push_lines);
    }
}

void RemoteController::apply_settings()
{
    const bool want = facade_.remoteEnabled();
    const int want_port = facade_.remotePort();

    if (!want) {
        if (server_.running()) {
            server_.stop();
            started_port_ = 0;
            Q_EMIT statusChanged();
        }
        return;
    }

    if (server_.running() && started_port_ == want_port) {
        // Only the PIN and the web remote's switch can have moved; no need to
        // drop the listening socket, or the programs using the API.
        server_.set_pin(facade_.remotePin());
        server_.set_web_remote(facade_.webRemoteEnabled());
        return;
    }

    remote::RemoteServer::Config cfg;
    cfg.port = static_cast<quint16>(want_port);
    cfg.pin = facade_.remotePin();
    cfg.web_remote = facade_.webRemoteEnabled();
    if (server_.start(cfg)) {
        started_port_ = server_.port();
    } else {
        started_port_ = 0;
    }
    Q_EMIT statusChanged();
}

QStringList RemoteController::joinUrls() const
{
    return facade_.list_remote_candidate_urls(server_.running() ? server_.port()
                                                             : facade_.remotePort());
}

library::ApiTokenStore* RemoteController::token_store() const
{
    return facade_.open_library().api_token_store();
}

QVariantList RemoteController::tokens() const
{
    QVariantList rows;
    const auto* store = token_store();
    if (store == nullptr) {
        return rows;
    }
    for (const auto& token : store->list()) {
        rows.push_back(QVariantMap{
            {QStringLiteral("id"), QString::fromStdString(token.id)},
            {QStringLiteral("name"), QString::fromStdString(token.name)},
            {QStringLiteral("access"), access_text(token.scopes)},
            {QStringLiteral("made"), QString::fromStdString(token.made)},
            {QStringLiteral("lastUsed"), QString::fromStdString(token.last_used)},
        });
    }
    return rows;
}

QString RemoteController::tokensHeld() const
{
    // The store's reason is the data folder's, which says nothing of tokens.
    const auto* store = token_store();
    if (store == nullptr || store->held().empty()) {
        return {};
    }
    return tr("This copy of SeventhSlide was opened while another was running, so tokens "
              "cannot be made or revoked in it. Close both copies, then open SeventhSlide "
              "again.");
}

QVariantMap RemoteController::makeToken(const QString& name, const QStringList& scopes)
try {
    auto* store = token_store();
    if (store == nullptr) {
        return failed(no_token_store());
    }
    if (!store->held().empty()) {
        return failed(tokensHeld());
    }
    const std::string wanted = name.toStdString();
    if (const auto problem = store->name_problem(wanted); !problem.empty()) {
        return failed(QString::fromStdString(problem));
    }
    std::vector<std::string> granted;
    for (const QString& scope : scopes) {
        granted.push_back(scope.toStdString());
    }
    const auto made = store->make(wanted, granted, now_text());
    if (!made) {
        // Asked for just now, so answered each time, not only the first.
        const QString could_not =
            tr("Could not save the token to %1").arg(QString::fromStdString(store->file().string()));
        return failed(store_write_failure(*store, could_not).value_or(could_not));
    }
    QStringList made_scopes;
    for (const auto& scope : made->token.scopes) {
        made_scopes.push_back(QString::fromStdString(scope));
    }
    qCInfo(lc_api_tokens).noquote() << QStringLiteral("Made token \"%1\" (%2)")
                                           .arg(QString::fromStdString(made->token.name),
                                                made_scopes.join(QStringLiteral(", ")));
    tokens_edited();
    return {{QStringLiteral("secret"), QString::fromStdString(made->secret)}};
} catch (const std::exception& ex) {
    return failed(report_entry_error(__func__, ex));
}

QString RemoteController::revokeToken(const QString& id)
try {
    auto* store = token_store();
    if (store == nullptr) {
        return no_token_store();
    }
    if (!store->held().empty()) {
        return tokensHeld();
    }
    const auto token = store->find_id(id.toStdString());
    if (!token) {
        return tr("This token has been revoked already.");
    }
    if (!store->revoke(token->id)) {
        const QString could_not =
            tr("Could not save the tokens to %1").arg(QString::fromStdString(store->file().string()));
        return store_write_failure(*store, could_not).value_or(could_not);
    }
    qCInfo(lc_api_tokens).noquote()
        << QStringLiteral("Revoked token \"%1\"").arg(QString::fromStdString(token->name));
    tokens_edited();
    return {};
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

void RemoteController::save_last_used()
{
    auto* store = token_store();
    // Beside another copy, the other writes them.
    if (store == nullptr || !store->held().empty()) {
        return;
    }
    if (!store->save_last_used()) {
        // The app is closing: only the log is left to hear of it.
        qCWarning(lc_api_tokens).noquote()
            << "Could not save when the API tokens were last used to"
            << QString::fromStdString(store->file().string());
    }
}

void RemoteController::note_used(std::string_view id)
{
    if (auto* store = token_store()) {
        store->note_used(id, now_text());
        used_pushes_.poke();
    }
}

void RemoteController::tokens_edited()
{
    // A revoked token's connections close at once.
    server_.tokens_changed();
    Q_EMIT tokensChanged();
}

} // namespace seventhslide::app
