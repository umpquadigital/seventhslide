#include "remote_controller.hpp"

#include "destinations_controller.hpp"
#include "entry_error.hpp"
#include "lan_addresses.hpp"
#include "line_map_model.hpp"
#include "live_sources.hpp"
#include "mixer_channel_model.hpp"
#include "mixer_controller.hpp"
#include "qml_ids.hpp"
#include "rundown_controller.hpp"
#include "session_facade.hpp"
#include "stack_controller.hpp"
#include "side_view.hpp"
#include "store_problems.hpp"
#include "web_sources.hpp"

#include <seventhslide/util/enum_names.hpp>

#include <QAbstractItemModel>
#include <QDateTime>
#include <QLocale>
#include <QLoggingCategory>

#include <algorithm>
#include <array>
#include <exception>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace seventhslide::app {
namespace {

// The same category as the server's own log of what each token ran.
Q_LOGGING_CATEGORY(lc_api_tokens, "seventhslide.api", QtInfoMsg)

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
    const auto add = [&](library::Scope scope, const QString& name) {
        if (std::ranges::find(scopes, util::name_of(library::k_scopes, scope)) != scopes.end()) {
            granted.push_back(name);
        }
    };
    add(library::Scope::Control, RemoteController::tr("Control"));
    add(library::Scope::Rundown, RemoteController::tr("Services"));
    add(library::Scope::Library, RemoteController::tr("Library"));
    add(library::Scope::Setup, RemoteController::tr("Outputs"));
    return granted.isEmpty() ? RemoteController::tr("Read") : QLocale().createSeparatedList(granted);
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
    // The store is asked each time, as OpenLibrary makes it when the
    // registry loads.
    server_.set_tokens({
        .find = [this](std::string_view secret) {
            const auto* store = token_store();
            return store != nullptr ? store->find(secret) : std::nullopt;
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
    using remote::Section;
    auto& show = facade_.library_show();
    const auto mark = [this](Section section) {
        return [this, section] { server_.mark_dirty(section); };
    };
    // Most mutations only emit the broad sessionChanged. Mark every section and
    // let RemoteServer's per-section diff drop the ones that did not change.
    connect(&show, &ShowConsole::sessionChanged, this, [this] { server_.mark_all_dirty(); });
    // The open service renamed is no change to the session.
    connect(show.rundown(), &RundownController::nameChanged, this, mark(Section::Rundown));
    connect(show.stacks(), &StackController::stacksChanged, this, mark(Section::Stacks));
    connect(show.stacks(), &StackController::takeFadeMsChanged, this, mark(Section::Show));
    // Switched on or off, or run out at the end.
    connect(show.stacks(), &StackController::autoAdvanceChanged, this, mark(Section::AutoAdvance));
    for (const auto& [view, sections] :
         {std::pair{show.program(), std::array{Section::Program, Section::ProgramLines,
                                               Section::ProgramImages}},
          std::pair{show.preview(), std::array{Section::Preview, Section::PreviewLines,
                                               Section::PreviewImages}}}) {
        const auto mark_side = [this, sections] {
            for (const auto section : sections) {
                server_.mark_dirty(section);
            }
        };
        const auto mark_state = mark(sections.front());
        // A focus switch changes the controller's view, not the rundown or outputs.
        connect(&show, &ShowConsole::focusedStackChanged, this, mark_side);
        // Playback rides in the side's own section. Play state and length go at
        // once; the clock, which moves with every tick, goes at most four times
        // a second (a phone's seek bar and clock need no more).
        connect(&show, &ShowConsole::mediaStateChanged, this, mark_state);
        connect(view, &SideView::mediaPositionChanged, this, [this] { position_pushes_.poke(); });
        // A web page or a live source: what it says of itself (loading, a
        // problem, the page it is on) at once; its picture, as the clock, at
        // most four times a second.
        connect(view, &SideView::webStateChanged, this, mark_state);
        connect(view, &SideView::liveSourceStateChanged, this, mark_state);
        // Line-map updates fire *before* present_frames. Flush now so the remote
        // sees the new cursor without waiting for the output render to finish.
        const auto push_lines = [this, mark_side] {
            mark_side();
            server_.flush_now();
        };
        connect(view->lines(), &QAbstractItemModel::dataChanged, this, push_lines);
        connect(view->lines(), &QAbstractItemModel::modelReset, this, push_lines);
    }
    connect(show.web_sources(), &WebSources::framesChanged, this, [this] { source_pushes_.poke(); });
    connect(show.live_sources(), &LiveSources::framesChanged, this, [this] { source_pushes_.poke(); });
    // A strip of the Audio Mixer set, here or there. (Strips that come and go
    // do so with sessionChanged.)
    for (const MixerChannelModel* strips : {show.mixer()->stacks(), show.mixer()->outputs()}) {
        connect(strips, &QAbstractItemModel::dataChanged, this, mark(Section::Mixer));
    }
    // Destinations switched, opened, closed or lost, here or there, and what
    // a stream or a card says of itself. (Outputs switched come with
    // sessionChanged.)
    const auto mark_destinations = mark(Section::Destinations);
    connect(show.destinations(), &DestinationsController::changed, this, mark_destinations);
    connect(show.destinations(), &DestinationsController::statusChanged, this, mark_destinations);
    connect(show.destinations(), &DestinationsController::liveOnChanged, this, mark_destinations);
}

void RemoteController::apply_settings()
{
    if (!facade_.remote_enabled()) {
        server_.stop();
        return;
    }
    remote::RemoteServer::Config cfg;
    cfg.port = static_cast<quint16>(facade_.remote_port());
    cfg.pin = facade_.remote_pin();
    cfg.web_remote = facade_.webRemoteEnabled();
    if (server_.running() && server_.port() == cfg.port) {
        // Only the PIN and the web remote's switch can have moved; no need to
        // drop the listening socket, or the programs using the API.
        server_.set_pin(cfg.pin);
        server_.set_web_remote(cfg.web_remote);
    } else if (!server_.start(cfg)) {
        Q_EMIT statusChanged();
    }
}

QStringList RemoteController::joinUrls() const
{
    QStringList urls;
    for (const QString& address : remote_addresses()) {
        urls.push_back(QStringLiteral("http://%1:%2/").arg(address).arg(server_.port()));
    }
    return urls;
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
    const auto* store = token_store();
    if (store == nullptr || !store->held()) {
        return {};
    }
    return tr("This copy of SeventhSlide was opened while another was running, so tokens "
              "cannot be made or revoked in it. Close both copies, then open SeventhSlide "
              "again.");
}

QVariantMap RemoteController::makeToken(const QString& name, const QStringList& scopes)
try {
    auto* store = token_store();
    if (store == nullptr || store->held()) {
        return failed(tokensHeld());
    }
    const std::string wanted = name.toStdString();
    if (const auto problem = store->name_problem(wanted); !problem.empty()) {
        return failed(QString::fromStdString(problem));
    }
    const auto made = store->make(wanted, ids_from_list(scopes), now_text());
    if (!made) {
        // Asked for just now, so answered each time, not only the first.
        const QString could_not =
            tr("Could not save the token to %1").arg(QString::fromStdString(store->file().string()));
        return failed(store_write_failure(*store, could_not).value_or(could_not));
    }
    qCInfo(lc_api_tokens).noquote()
        << QStringLiteral("Made token \"%1\" (%2)")
               .arg(QString::fromStdString(made->token.name),
                    (QStringList{QStringLiteral("read")} + scopes).join(QStringLiteral(", ")));
    Q_EMIT tokensChanged();
    return {{QStringLiteral("secret"), QString::fromStdString(made->secret)}};
} catch (const std::exception& ex) {
    return failed(report_entry_error(__func__, ex));
}

QString RemoteController::revokeToken(const QString& id)
try {
    auto* store = token_store();
    if (store == nullptr || store->held()) {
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
    server_.token_revoked(token->id);
    Q_EMIT tokensChanged();
    return {};
} catch (const std::exception& ex) {
    return report_entry_error(__func__, ex);
}

void RemoteController::save_last_used()
{
    auto* store = token_store();
    // Beside another copy, the other writes them.
    if (store == nullptr || store->held()) {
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

} // namespace seventhslide::app
