#include "sync_controller.hpp"

#include "font_controller.hpp"
#include "library_controller.hpp"
#include "library_registry_controller.hpp"
#include "media_controller.hpp"
#include "session_facade.hpp"
#include "signage_machines_controller.hpp"
#include "entry_error.hpp"
#include "join_progress.hpp"
#include "refusals.hpp"
#include "store_problems.hpp"
#include "sync_off.hpp"
#include "utf8_text.hpp"

#include <seventhslide/db/database.hpp>
#include <seventhslide/db/schema.hpp>
#include <seventhslide/db/signage_repository.hpp>
#include <seventhslide/db/sync_bookkeeping.hpp>
#include <seventhslide/library/computer_key.hpp>
#include <seventhslide/library/library.hpp>
#include <seventhslide/library/machine_store.hpp>
#include <seventhslide/link/local_control.hpp>
#include <seventhslide/link/off_thread.hpp>
#include <seventhslide/link/peer.hpp>
#include <seventhslide/platform/computer_name.hpp>
#include <seventhslide/sync/admin_key.hpp>
#include <seventhslide/sync/envelope.hpp>
#include <seventhslide/sync/member_list.hpp>

#include <QBuffer>
#include <QDeadlineTimer>
#include <QImage>
#include <QLocale>
#include <QLoggingCategory>
#include <QPainter>
#include <QPainterPath>
#include <QScopeGuard>
#include <QThreadPool>
#include <QUrl>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace seventhslide::app {
namespace {

Q_LOGGING_CATEGORY(lc_sync, "seventhslide.sync", QtInfoMsg)

using nlohmann::json;
namespace fs = std::filesystem;

/// What ``root``'s sync folder says of it.
struct SyncedAs {
    /// The library it syncs, as its member list names it; empty when it is not
    /// a synced library, or that could not be read.
    std::string uid;
    /// It may be one: something of its member list could not be read.
    bool unreadable = false;
    /// It is one an earlier version shared.
    bool earlier = false;
};

SyncedAs synced_as(const fs::path& root)
try {
    // A folder that will not list, or an entry that will not read, throws
    // (``sync::StoreUnreadable``).
    sync::FolderStore store(library::sync_root(root));
    if (store.of_earlier_version()) {
        return {.uid = {}, .earlier = true};
    }
    const auto entries = store.entries();
    for (const auto& name : entries) {
        const auto text = store.read_entry(name);
        try {
            const auto envelope = sync::unseal(text, "A sync member list entry");
            auto uid = envelope.body.value("library", std::string());
            if (sync::is_library_uid(uid)) {
                return {.uid = std::move(uid)};
            }
        } catch (const std::exception&) {
            // the next one may say
        }
    }
    return {.uid = {}, .unreadable = !entries.empty()};
} catch (const std::exception&) {
    return {.uid = {}, .unreadable = true};  // the first that cannot be read ends it: each may take a while
}

/// What library ``root``'s database says, for one whose sync folder cannot.
struct Stored {
    /// Empty when it cannot be read either.
    std::string uid;
    /// How many changes made here never synced.
    int unsynced = 0;
};

Stored stored(const fs::path& root)
try {
    const auto file = library::database_file(root);
    std::error_code ec;
    if (!fs::exists(file, ec)) {
        return {};
    }
    auto db = db::Database::open_file(file);
    return {db::library_uid(db), static_cast<int>(db.query_int64("SELECT COUNT(*) FROM sync_outbox"))};
} catch (const std::exception&) {
    return {};
}

/// What the line of a library an earlier version shared says: ``joined_again``
/// when the library that came of it is here too, all of it.
QString earlier_text(const fs::path& root, const QString& name, int unsynced, bool joined_again)
{
    const bool own = !has_mark(viewing_mark(root)) && !has_mark(arriving_mark(root));
    if (joined_again) {
        return own ? SyncController::tr("The earlier copy of “%1” is still here. Songs or services you changed on this "
                                        "computer and that never synced are only in it. Open it, export them, and "
                                        "import them into the new one before you remove it.")
                         .arg(name)
                   : SyncController::tr("The earlier copy of “%1” is still here. You can remove it.").arg(name);
    }
    if (has_mark(arriving_mark(root))) {
        return SyncController::tr("This copy can’t sync with this version. Remove it and join again by a new invite.");
    }
    if (!own) {
        return SyncController::tr("This copy can’t sync with this version. Ask for a new invite, or stop syncing it to "
                                  "keep it as your own.");
    }
    const auto text = SyncController::tr("Not synced since the update. Put it online again on one computer, then invite "
                                         "the others.");
    return unsynced == 0 ? text
                         : text + u' '
                               + SyncController::tr("Changes made on this computer that never synced: %1. They are "
                                                    "only in this copy.")
                                     .arg(unsynced);
}

/// Whether library ``root``'s folder is there.
bool is_there(const fs::path& root)
{
    std::error_code ec;
    return fs::is_directory(root, ec);
}

QStringList q_list(const std::vector<std::string>& strings)
{
    QStringList out;
    for (const auto& s : strings) {
        out.push_back(q(s));
    }
    return out;
}

std::vector<std::string> std_list(const QStringList& strings)
{
    std::vector<std::string> out;
    for (const auto& s : strings) {
        out.push_back(s.toStdString());
    }
    return out;
}

/// Why addresses typed for another computer will not do, in words; empty when they will.
QString addresses_problem(const link::AddressesFor& read)
{
    if (!read.not_an_address.empty()) {
        return SyncController::tr("“%1” is not an address.").arg(q(read.not_an_address));
    }
    if (!read.its_own.empty()) {
        return SyncController::tr("“%1” is one it gave itself, so it is reached there anyway.").arg(q(read.its_own));
    }
    if (read.too_many) {
        return SyncController::tr("A computer is given %n address(es) at most.", nullptr,
                                  static_cast<int>(sync::k_most_addresses));
    }
    return {};
}

/// Move library ``root``'s sync folder aside, kept beside it and not used.
std::error_code put_sync_aside(const fs::path& root)
{
    std::error_code ec;
    fs::rename(library::sync_root(root),
               root / ("sync-left-" + QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss-zzz")).toStdString()),
               ec);
    return ec;
}

QVariantMap reply_map(const json& reply)
{
    QVariantMap out;
    out[QStringLiteral("ok")] = reply.value("ok", false);
    for (const auto& [from, to] : {std::pair{"error", "error"},
                                   {"code", "code"},
                                   {"expires", "expires"},
                                   {"recovery_code", "recoveryCode"},
                                   {"id", "id"},
                                   {"removed", "removed"}}) {
        if (const auto it = reply.find(from); it != reply.end() && it->is_string()) {
            out[QLatin1String(to)] = q(it->get<std::string>());
        }
    }
    if (const auto it = reply.find("heard"); it != reply.end() && it->is_boolean()) {
        out[QStringLiteral("heard")] = it->get<bool>();
    }
    return out;
}

/// ``bytes`` in gigabytes, for the operator: "48.2 GB".
QString gigabytes(std::int64_t bytes)
{
    return QLocale().toString(static_cast<double>(bytes) / 1e9, 'f', 1) + QStringLiteral(" GB");
}

/// How much of its size limit a library uses: "1.2 of 5.0 GB used", or
/// "1.2 GB used, no limit" for none.
QString utilization_text(std::int64_t used, std::int64_t limit)
{
    const auto number = [](std::int64_t bytes) {
        return QLocale().toString(static_cast<double>(bytes) / 1e9, 'f', 1);
    };
    return limit > 0 ? SyncController::tr("%1 of %2 GB used").arg(number(used), number(limit))
                     : SyncController::tr("%1 GB used, no limit").arg(number(used));
}

using End = sync::Outcome::End;

/// Why the library does not sync until its user does something, for the operator;
/// empty when it does.
QString stopped_text(const link::LibrarySync::Report& report)
{
    if (report.end == End::PutBack) {
        return SyncController::tr("This library was put back from an older copy. Stop syncing it here, then join again "
                                  "with a new invite. Your copy stays here as a library of its own.");
    }
    if (report.end == End::NotEmpty) {
        return SyncController::tr("This library already holds something, so the shared one can’t be put into it. Stop "
                                  "syncing it here, then join again with a new invite.");
    }
    if (report.end == End::TooLarge && report.too_large) {
        const auto name = report.too_large->title.empty() ? SyncController::tr("A record")
                                                          : SyncController::tr("“%1”").arg(q(report.too_large->title));
        return SyncController::tr("%1 is too large to sync, so this library doesn’t sync on this computer. Make it "
                                  "smaller or delete it.")
            .arg(name);
    }
    return q(report.problem);
}

/// What another computer sent that cannot be read here, for the operator; empty for
/// nothing. One that a newer SeventhSlide made comes first: this computer's user can
/// see to it.
QString refused_text(const link::LibrarySync::Report& report)
{
    using Refused = link::LibrarySync::Report::Refused;
    if (report.refused.empty()) {
        return {};
    }
    const auto newer = std::ranges::find_if(report.refused, &Refused::newer);
    const auto& one = newer != report.refused.end() ? *newer : report.refused.front();
    const auto from = one.name.empty() ? SyncController::tr("another computer") : SyncController::tr("“%1”").arg(q(one.name));
    return one.newer ? SyncController::tr("A change from %1 was made by a newer SeventhSlide. Update SeventhSlide here.")
                           .arg(from)
                     : SyncController::tr("A change from %1 can’t be read. Nothing newer from it arrives here. Stop "
                                          "syncing there, then join again with a new invite.")
                           .arg(from);
}

}  // namespace

/// A library synced here.
struct SyncController::Held {
    std::string id;
    /// The node's (``SyncNode::hold``).
    link::LibrarySync* sync = nullptr;
    /// The library's folder.
    fs::path root;
    /// Joined here, and not all of it has arrived yet (``arriving_mark``).
    bool arriving = false;
    /// While arriving: how far it has come (``follow_joins``); none while
    /// that is not known.
    std::optional<double> progress;
    /// The size the others say it is (``Link::library_size``), kept once
    /// said: the computer it came from may go before the join ends.
    std::int64_t size = 0;
    /// The bytes of it here, as last measured (``joining_bytes_here``); none
    /// before the first measure. And whether a measure is under way.
    std::optional<std::int64_t> here;
    bool measuring = false;
    /// Why nobody shares it, as last seen: time alone changes that.
    link::SyncNode::ShutOut shut_out = link::SyncNode::ShutOut::No;
    /// Whether it is marked as one this computer only views
    /// (``viewing_mark``); none until its list says.
    std::optional<bool> viewing;

    /// Its member list, as its folder was last read (``link::LibraryStore``):
    /// decided by only while it can be read now; shown as last known.
    [[nodiscard]] sync::MemberList list() const { return sync->files().view()->members; }
    /// The invite this computer joins it by, while its list (``read``) has not
    /// come; none while that cannot be read now.
    [[nodiscard]] std::optional<sync::SignedInvite> invite(const sync::MemberList& read) const
    {
        const auto* now = read.now();
        return now == nullptr || now->founded() ? std::nullopt : sync::own_invite(*now, sync->machine());
    }
};

SyncController::SyncController(SessionFacade& facade, Options options, QObject* parent)
    : QObject(parent), facade_(facade), options_(std::move(options)), admin_(new SyncAdmin(*this)),
      pairing_(new SignagePairing(*this)),
      log_(new CollaborationLog(
          [this](std::string uid, std::string text, std::function<void(std::string)> done) {
              node_->post_message(uid, std::move(text), std::move(done));
          },
          options_.data_dir, this))
{
    auto* machine = facade_.open_library().machine_store();
    if (machine == nullptr || machine->machine_id().empty()) {
        throw std::runtime_error(machine != nullptr ? machine->load_error()
                                                    : "This computer has no id yet: its settings were not read.");
    }
    settings_ = link::SyncSettings::load(options_.data_dir);
    link::SyncNode::Options node{.machines = *machine};
    node.data = options_.data_dir;
    node.network = options_.network;
    node.listen = options_.listen;
    port_at_start_ = settings_.port.value_or(options_.port);
    node.port = port_at_start_;
    // Found on the church network wherever it listens; and when a port was
    // wanted for a forward on the router, it says so (``portProblem``).
    node.any_port_when_taken = true;
    node.addresses = settings_.addresses;
    node.discovery = options_.announce && settings_.discovery;
    node.discovery_options = options_.discovery;
    node.sync_automatically = settings_.sync_automatically;
    node.upload_cap_kbit = settings_.upload_cap_kbit;
    node.share_address = settings_.share_address;
    node.picture = settings_.picture;
    node.sync_now_quiet_ms = options_.sync_now_quiet_ms;
    node.sync_now_reach_ms = options_.sync_now_reach_ms;
    node.sync_now_answer_ms = options_.sync_now_answer_ms;
    node.library.watch_edits = true;  // the window's
    node.library.edit_settle_ms = options_.edit_settle_ms;
    node.library.edit_check_ms = options_.edit_check_ms;
    node.reach_options.left_out_ms = options_.left_out_ms;
    node.library.box_params = options_.box_params;
    node_ = std::make_unique<link::SyncNode>(
        sync::Identity{machine->machine_id(), computerName().toStdString(),
                       library::load_computer_key(options_.data_dir)},
        node);
    if (const auto problem = store_problem_to_tell(node_->reach())) {
        facade_.tell_soon(*problem);
    }
    connect(node_.get(), &link::SyncNode::changed, this, &SyncController::changed);
    // The Signage page's machines: the list each library has, those connected
    // here, and the Sends the library has for them.
    facade_.signageMachines()->set_network(
        {[this](const std::string& uid) -> std::optional<sync::Members> {
             auto* lib = node_->library(uid);
             return lib != nullptr ? lib->members() : std::nullopt;
         },
         [this](const std::string& uid) {
             std::map<std::string, SignageMachinesController::Heard> out;
             for (const auto& [id, found] : node_->found_machines(uid)) {
                 out.emplace(id, SignageMachinesController::Heard{found.status, found.connected, found.through,
                                                                  found.heard, found.other_protocol});
             }
             return out;
         },
         [this](const std::string& uid) {
             auto* lib = node_->library(uid);
             return lib != nullptr ? lib->machine() : std::string();
         },
         [this](const std::string& uid) {
             auto* lib = node_->library(uid);
             return lib != nullptr ? lib->pieces() : std::filesystem::path();
         },
         [this](const std::string& uid, const std::string& to, const std::string& program,
                std::shared_ptr<const signage::Edition> edition, std::function<void(std::string)> done) {
             node_->send(uid, to, program, std::move(edition), std::move(done));
         },
         [this](const std::string& uid, const std::string& to, const std::string& version) {
             return node_->update_machine(uid, to, version);
         },
         [this](const std::string& uid, const std::string& to) { return node_->check_machine_updates(uid, to); },
         [this](const std::string& uid, const std::string& to, const update::UpdateSettings& settings) {
             return node_->set_update_settings(uid, to, settings);
         },
         [this](const std::string& uid, const std::string& to, const std::string& name) {
             return node_->rename_machine(uid, to, name);
         }});
    connect(node_.get(), &link::SyncNode::machines_changed, facade_.signageMachines(),
            [this](const std::string&) { facade_.signageMachines()->refresh(); });
    connect(node_.get(), &link::SyncNode::sends_changed, facade_.signageMachines(),
            [this](const std::string&) { facade_.signageMachines()->refresh(); });
    connect(node_.get(), &link::SyncNode::log_changed, this, [this](const std::string& uid) {
        if (const auto* held = open_held(); held != nullptr && held->sync->uid() == uid) {
            log_->refresh();
        }
    });
    connect(facade_.libraries(), &LibraryRegistryController::librariesChanged, this,
            &SyncController::follow_registry);
    // Nothing of the window keeps a controller that was not made.
    auto made = qScopeGuard([this] { end(); });
    facade_.set_read_only_check([this](const std::string& id) { return views_only(id); });
    facade_.libraries()->set_open_check([this](const std::string& id) {
        const auto why = why_not_open(id);
        // Let open while arriving: all of it is here, so it no longer is.
        if (auto* held = held_for_id(id); why.isEmpty() && held != nullptr && held->arriving) {
            all_arrived(*held);
        }
        return why;
    });
    // Off the list, a library is let go of (``follow_registry``).
    facade_.libraries()->set_delete_wait([this] { node_->link().wait_for_writes(); });
    facade_.media()->set_import_note(
        [this](const QStringList& titles, std::int64_t bytes) { return import_note(titles, bytes); });
    facade_.fonts()->set_import_note(
        [this](const QStringList& titles, std::int64_t bytes) { return import_note(titles, bytes); });
    // A library joined here has the fonts and Bibles the others have, no more:
    // the shipped ones are copied in only where it was made.
    const auto made_here = [this] {
        if (const auto* held = open_held()) {
            // Not while its list cannot be read: asked again as the library
            // next opens.
            return sync::made_here(held->list(), held->sync->machine()).value_or(false);
        }
        const auto* registry = facade_.open_library().registry();
        const auto* entry = registry != nullptr ? registry->find(open_id()) : nullptr;
        return entry == nullptr || !has_sync_folder(entry->root);
    };
    facade_.fonts()->set_may_take_shipped(made_here);
    facade_.library()->set_may_take_shipped(made_here);
    // A file the open library was waiting for shows wherever it is used.
    arrived_soon_.setSingleShot(true);
    arrived_soon_.setInterval(options_.arrived_ms);
    connect(&node_->link(), &link::Link::media_stored, this,
            [this](const std::string& uid, const std::string& path) {
                const auto* held = open_held();
                if (held == nullptr || held->sync->uid() != uid) {
                    return;
                }
                arrived_.push_back(path);
                if (!arrived_soon_.isActive()) {
                    arrived_soon_.start();
                }
                facade_.signageMachines()->library_changed();
            });
    connect(&arrived_soon_, &QTimer::timeout, this,
            [this] {
                facade_.media_arrived(std::exchange(arrived_, {}));
                follow_arrivals();
            });
    connect(&facade_, &SessionFacade::readyChanged, this, &SyncController::follow_open_library);
    connect(&facade_.library_show(), &ShowConsole::sessionChanged, this, &SyncController::follow_live);
    live_grace_.setSingleShot(true);
    connect(&live_grace_, &QTimer::timeout, this, &SyncController::let_live_go);
    connect(&facade_.library_show(), &ShowConsole::sessionChanged, this, &SyncController::follow_untold);
    untold_wait_.setSingleShot(true);
    connect(&untold_wait_, &QTimer::timeout, this, [this] {
        for (const auto& message : std::exchange(untold_, {})) {
            emit noticed(message);
        }
    });

    // A transfer that starts or ends says nothing here on its own (one going
    // out, above all): look every second, and tell when what is moving has
    // changed, so the bar's sync spins while it is and the words keep up.
    // Tell too when the states last worked out show a library busy that is
    // not, or idle that is busy: one that started and ended between two
    // looks. A child, named, so a test can hold it back.
    activity_.setParent(this);
    activity_.setObjectName(QStringLiteral("activity"));
    activity_.setInterval(1000);
    connect(&activity_, &QTimer::timeout, this, [this] {
        std::map<std::string, std::pair<std::size_t, std::size_t>> moving;
        bool shown_wrong = false;
        for (const auto& [id, held] : held_) {
            const bool now = active(*held);
            if (now) {
                const auto& uid = held->sync->uid();
                moving[id] = {node_->link().media_coming(uid).size(), node_->link().media_going(uid).size()};
            }
            if (states_ && states_->value(q(id)).toMap().value(QStringLiteral("active")).toBool() != now) {
                shown_wrong = true;
            }
        }
        if (moving != moving_ || shown_wrong) {
            moving_ = std::move(moving);
            changed();
        }
        follow_arrivals();
        follow_joins();
    });
    activity_.start();

    state_soon_.setSingleShot(true);
    state_soon_.setInterval(250);
    connect(&state_soon_, &QTimer::timeout, this, [this] {
        // A library joined here may be opened once all of it is here
        // (``all_here``). Nothing opens it by itself: the operator does.
        for (auto& entry : held_) {
            if (entry.second->arriving && all_here(*entry.second)) {
                all_arrived(*entry.second);
            }
        }
        follow_log();
        emit stateChanged();
    });

    follow_registry();
    made.dismiss();
}

SyncController::~SyncController()
{
    end();
}

void SyncController::end()
{
    facade_.set_read_only_check({});
    facade_.set_library_held(false);
    facade_.signageMachines()->set_network({});
    facade_.libraries()->set_open_check({});
    facade_.libraries()->set_delete_wait({});
    facade_.media()->set_import_note({});
    facade_.fonts()->set_import_note({});
    // Where a library came from is sync's to say.
    facade_.fonts()->set_may_take_shipped([] { return false; });
    facade_.library()->set_may_take_shipped([] { return false; });
    held_.clear();
    node_.reset();  // every library off the link, its thread waited for
}

QString SyncController::computerName() const
{
    return settings_.computer_name.empty() ? q(platform::computer_name()) : q(settings_.computer_name);
}

bool SyncController::pauseDuringServices() const
{
    return facade_.open_library().machine_settings().sync_pause_live;
}

QString SyncController::setComputerName(const QString& name)
{
    const auto trimmed = name.trimmed();
    if (trimmed.isEmpty()) {
        return tr("Give this computer a name the others will know it by.");
    }
    if (!sync::is_computer_name(trimmed.toStdString())) {
        return tr("A computer's name is at most %n character(s), with no line breaks or invisible characters.",
                  nullptr, static_cast<int>(sync::k_longest_computer_name));
    }
    auto settings = settings_;
    settings.computer_name = trimmed.toStdString();
    return keep_settings(std::move(settings), [this] { node_->set_computer_name(settings_.computer_name); });
}

QString SyncController::setComputerPicture(const QString& glyph, const QString& colour)
{
    sync::Picture picture;
    if (!glyph.isEmpty()) {
        picture = sync::picture_from_json({{"glyph", glyph.toStdString()}, {"colour", colour.toStdString()}});
        if (picture.empty()) {
            return tr("That picture cannot be used.");
        }
    }
    auto settings = settings_;
    settings.picture = std::move(picture);
    return keep_settings(std::move(settings), [this] { node_->set_computer_picture(settings_.picture); });
}

QString SyncController::setComputerPictureFile(const QString& url)
{
    const QUrl at(url);
    QImage image(at.isLocalFile() ? at.toLocalFile() : url);
    if (image.isNull()) {
        return tr("That file is not a picture SeventhSlide can read.");
    }
    // Its middle, square, cut to a circle: small enough for every computer's
    // list to carry.
    const int side = std::min(image.width(), image.height());
    image = image.copy((image.width() - side) / 2, (image.height() - side) / 2, side, side);
    std::string base64;
    for (const int size : {128, 96, 72, 56}) {
        QImage round(size, size, QImage::Format_ARGB32_Premultiplied);
        round.fill(Qt::transparent);
        {
            QPainter painter(&round);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setRenderHint(QPainter::SmoothPixmapTransform);
            QPainterPath circle;
            circle.addEllipse(0, 0, size, size);
            painter.setClipPath(circle);
            painter.drawImage(QRect(0, 0, size, size), image);
        }
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        round.save(&buffer, "PNG");
        base64 = png.toBase64().toStdString();
        if (base64.size() <= sync::k_largest_picture) {
            break;
        }
    }
    if (base64.size() > sync::k_largest_picture) {
        return tr("That picture is too detailed to share. Try a simpler one.");
    }
    auto settings = settings_;
    settings.picture = sync::Picture{{}, {}, std::move(base64)};
    return keep_settings(std::move(settings), [this] { node_->set_computer_picture(settings_.picture); });
}

QString SyncController::keep_settings(link::SyncSettings settings, const std::function<void()>& apply)
{
    if (!settings.save(options_.data_dir)) {
        return tr("This computer’s settings could not be saved.");
    }
    settings_ = std::move(settings);
    apply();
    emit settingsChanged();
    return {};
}

void SyncController::follow_log()
{
    const auto* held = open_held();
    if (held == nullptr) {
        log_->follow({}, nullptr, {});
        return;
    }
    log_->follow(held->sync->uid(), held->sync->shared_store(), held->sync->machine());
    log_->set_members(held->list().known());
}

QStringList SyncController::reachAddresses() const
{
    return q_list(settings_.addresses);
}

bool SyncController::portPending() const noexcept
{
    return settings_.port.value_or(options_.port) != port_at_start_;
}

QString SyncController::portProblem() const
{
    if (!options_.network || portPending()) {
        return {};
    }
    if (!node_->listening()) {
        return tr("This computer can’t take connections: no port could be had. It can still reach "
                  "the others.");
    }
    // Only where a port was counted on: anywhere does on the church network.
    const bool counted_on = settings_.port.has_value() || !settings_.addresses.empty();
    if (counted_on && port_at_start_ != 0 && node_->port() != port_at_start_) {
        return tr("Port %1 is taken by another program, so this computer is on port %2 for now. "
                  "Computers outside can’t reach it until %1 is free.")
            .arg(port_at_start_)
            .arg(node_->port());
    }
    return {};
}

QString SyncController::setReachAddresses(const QString& addresses)
{
    auto typed = link::read_typed_addresses(addresses.toStdString());
    if (!typed.not_an_address.empty()) {
        return tr("“%1” is not an address.").arg(q(typed.not_an_address));
    }
    if (typed.too_many) {
        return tr("A computer gives %n address(es) at most.", nullptr, static_cast<int>(sync::k_most_addresses));
    }
    auto settings = settings_;
    settings.addresses = std::move(typed.addresses);
    return keep_settings(std::move(settings), [this] { node_->set_addresses(settings_.addresses); });
}

QString SyncController::setChosenPort(const QString& port)
{
    const auto text = port.trimmed();
    auto settings = settings_;
    if (text.isEmpty()) {
        settings.port.reset();
    } else {
        bool ok = false;
        const auto value = text.toUInt(&ok);
        if (!ok || value == 0 || value > 65535) {
            return tr("A port is a whole number from 1 to 65535.");
        }
        settings.port = static_cast<std::uint16_t>(value);
    }
    // Taken up at the next start.
    return keep_settings(std::move(settings), [] {});
}

QString SyncController::setUploadCap(const QString& megabits)
{
    const auto kbit = link::read_upload_cap(megabits.toStdString());
    if (!kbit) {
        return tr("An upload speed cap is in megabits a second, from 0.1 to 10000. Leave it empty for none.");
    }
    auto settings = settings_;
    settings.upload_cap_kbit = *kbit;
    return keep_settings(std::move(settings), [this] { node_->set_upload_cap(settings_.upload_cap_kbit); });
}

QString SyncController::setShareAddress(bool share)
{
    auto settings = settings_;
    settings.share_address = share;
    return keep_settings(std::move(settings), [this] { node_->set_share_address(settings_.share_address); });
}

QString SyncController::setComputerAddresses(const QString& machine, const QStringList& addresses)
{
    const auto* held = open_held();
    if (held == nullptr) {
        return tr("The open library is not synced.");
    }
    const auto list = held->list();
    const auto* member = list.known().find(machine.toStdString());
    if (member == nullptr && !list.unreadable().empty()) {
        return q(list.unreadable());
    }
    if (member == nullptr || member->removed || member->machine == held->sync->machine()) {
        return tr("That is not another computer of this library.");
    }
    const auto read = link::read_addresses_for(std_list(addresses), member->addresses);
    if (const auto problem = addresses_problem(read); !problem.isEmpty()) {
        return problem;
    }
    node_->reach().set_typed_addresses(member->key.fingerprint(), read.addresses);
    changed();
    return {};
}

QString SyncController::setInviteAddresses(const QString& invite, const QStringList& addresses)
{
    const auto* held = open_held();
    if (held == nullptr) {
        return tr("The open library is not synced.");
    }
    const auto list = held->list();
    const auto waiting = sync::waiting_invites(list.known());
    const auto made = std::ranges::find(waiting, invite.toStdString(), &sync::InviteMade::id);
    if (made == waiting.end() && !list.unreadable().empty()) {
        return q(list.unreadable());
    }
    if (made == waiting.end()) {
        return tr("That invite is no longer waiting: it was used, withdrawn or has run out.");
    }
    const auto read = link::read_addresses_for(std_list(addresses));
    if (const auto problem = addresses_problem(read); !problem.isEmpty()) {
        return problem;
    }
    node_->reach().set_invite_addresses(held->sync->uid(), made->id, made->expires, read.addresses);
    changed();
    return {};
}

QVariantMap SyncController::readAddress(const QString& typed, const QStringList& itsOwn,
                                        const QStringList& added) const
{
    const auto read = link::read_addresses_for({typed.toStdString()}, std_list(itsOwn));
    if (const auto problem = addresses_problem(read); !problem.isEmpty()) {
        return {{QStringLiteral("error"), problem}};
    }
    if (read.addresses.empty()) {
        return {{QStringLiteral("error"), tr("Type a name or an address.")}};
    }
    const auto address = q(read.addresses.front());
    if (added.contains(address)) {
        return {{QStringLiteral("error"), tr("“%1” is added already.").arg(address)}};
    }
    if (std::cmp_greater_equal(added.size(), sync::k_most_addresses)) {
        return {{QStringLiteral("error"), addresses_problem({.too_many = true})}};
    }
    return {{QStringLiteral("address"), address}};
}

QString SyncController::setSyncAutomatically(bool automatically)
{
    auto settings = settings_;
    settings.sync_automatically = automatically;
    return keep_settings(std::move(settings), [this] {
        node_->set_sync_automatically(settings_.sync_automatically);
        changed();
    });
}

QString SyncController::setPauseDuringServices(bool pause)
{
    auto settings = facade_.open_library().machine_settings();
    settings.sync_pause_live = pause;
    if (!facade_.open_library().save_machine_settings(settings)) {
        return tr("This computer’s settings could not be saved.");
    }
    emit settingsChanged();
    follow_live();
    return {};
}

QString SyncController::passphraseProblem(const QString& passphrase) const
{
    const auto problem = sync::passphrase_problem(passphrase.toStdString());
    return problem ? q(*problem) : QString();
}

QVariantMap SyncController::readInvite(const QString& code) const
{
    try {
        const auto invite = sync::read_invite(code.trimmed().toStdString()).invite;
        const auto name = invite.name.empty() ? tr("a library") : tr("“%1”").arg(q(invite.name));
        switch (invite.role) {
        case sync::Role::Editor:
            return {{QStringLiteral("text"), tr("Join %1 as an editor").arg(name)}};
        case sync::Role::Viewer:
            return {{QStringLiteral("text"), tr("Join %1 as a viewer").arg(name)}};
        case sync::Role::Signage:
            return {{QStringLiteral("error"), signage_invite_here()}};
        }
        return {};
    } catch (const std::exception& ex) {
        // Read again at each keystroke of the code: said in place, and not
        // logged, as a code half pasted is not a failure.
        return {{QStringLiteral("error"), message_for_operator(ex)}};
    }
}

std::string SyncController::open_id() const
{
    const auto* registry = facade_.open_library().registry();
    if (registry == nullptr || !facade_.ready()) {
        return {};
    }
    return registry->active_id();
}

QString SyncController::name_of(const std::string& id) const
{
    const auto* registry = facade_.open_library().registry();
    const auto* entry = registry != nullptr ? registry->find(id) : nullptr;
    return entry != nullptr ? q(entry->name) : QString();
}

SyncController::Held* SyncController::held_for_id(const std::string& id) const
{
    const auto it = held_.find(id);
    return it == held_.end() ? nullptr : it->second.get();
}

SyncController::Held* SyncController::open_held() const
{
    const auto id = open_id();
    return id.empty() ? nullptr : held_for_id(id);
}

bool SyncController::all_here(const Held& held) const
{
    const auto report = held.sync->report();
    // By a sync that knew all there is to come. A change that cannot be read here
    // never comes, so it holds nothing back, but one that a newer SeventhSlide made
    // does until this one is updated.
    // Nor does what no computer connected has either: a computer that went off as it
    // sent, say.
    return report.arrived && report.end == End::Synced && report.settled && !held.sync->waits_nearby()
           && std::ranges::none_of(report.refused, &link::LibrarySync::Report::Refused::newer)
           && !held.sync->busy() && !held.sync->put_off() && node_->link().has_all_of(held.sync->uid());
}

void SyncController::all_arrived(Held& held)
{
    (void)set_mark(arriving_mark(held.root), "");
    // For this run: a mark that will not go is seen again at the next start.
    held.arriving = false;
    // The states say it (``state_of``), and are worked out again: neither
    // ``state_soon_``, which clears it, nor the open check goes through
    // ``changed``.
    states_.reset();
    open_.reset();
}

void SyncController::mark_viewing(Held& held)
try {
    // A mark kept on disk: by the list as it can be read now, else as it was.
    const auto read = held.list();
    const auto* list = read.now();
    const auto* me = list != nullptr ? list->find(held.sync->machine()) : nullptr;
    if (me == nullptr) {
        return;  // as it was
    }
    const bool viewing = !me->removed && !sync::edits(me->role);
    if (held.viewing != viewing
        && set_mark(viewing_mark(held.root), viewing ? "This computer only views the library.\n" : "")) {
        held.viewing = viewing;
    }
} catch (const std::exception& ex) {
    qCWarning(lc_sync).noquote() << "A library's list of computers could not be read:" << ex.what();
}

void SyncController::follow_registry()
{
    const auto* registry = facade_.open_library().registry();
    if (registry == nullptr) {
        return;
    }
    // Let go of first what is no longer here. One deleted is forgotten, so no
    // copy of it has its place next; one whose folder is away for now keeps
    // it, and so is no copy's either.
    std::erase_if(unheld_, [&](const auto& u) {
        const bool gone = registry->find(u.first) == nullptr;
        if (gone) {
            forget(u.second);
        }
        return gone;
    });
    for (auto it = held_.begin(); it != held_.end();) {
        const auto id = it->first;
        const auto uid = it->second->sync->uid();
        ++it;
        const auto* entry = registry->find(id);
        if (entry == nullptr) {
            let_go(id, true);
        } else if (!is_there(entry->root)) {
            let_go(id);
            unheld_[id] = {uid, NotHeld::Unreadable};
        }
    }
    // Tried again: one that could not be read, and a copy. Reading them may
    // hold the window up, so not while something is live.
    const bool again = !facade_.anything_live();
    for (const auto& entry : registry->entries()) {
        const auto it = unheld_.find(entry.id);
        const bool first = it == unheld_.end() && !held_.contains(entry.id);
        if ((first || (it != unheld_.end() && it->second.tried_again() && again)) && is_there(entry.root)) {
            hold_entry(entry);
        }
    }
    for (auto& [id, unheld] : unheld_) {
        if (unheld.reason != NotHeld::Earlier && has_place_elsewhere(unheld.uid, id)) {
            unheld.reason.reset();
        }
    }
    follow_open_library();
    changed();
}

void SyncController::hold_entry(const library::LibraryEntry& entry)
{
    unheld_.erase(entry.id);
    auto as = synced_as(entry.root);
    const bool readable = !as.uid.empty();
    if (!readable && !as.unreadable && !as.earlier && !has_mark(viewing_mark(entry.root))
        && !has_mark(arriving_mark(entry.root))) {
        return;  // a plain library
    }
    const auto in_database = readable ? Stored{} : stored(entry.root);
    const auto uid = readable ? std::move(as.uid) : in_database.uid;
    if (as.earlier) {
        if (!held_uid(uid)) {
            (void)node_->hold(uid, entry.root);  // not held: it says why in the log
        }
        unheld_[entry.id] = {uid, NotHeld::Earlier, in_database.unsynced,
                             has_mark(told_mark(entry.root)) || has_mark(arriving_mark(entry.root)),
                             mark_says(joined_again_mark(entry.root))};
    } else if (has_place_elsewhere(uid, entry.id)) {
        unheld_[entry.id] = {uid, std::nullopt};
    } else if (!readable) {
        unheld_[entry.id] = {uid, NotHeld::Unreadable};
    } else if (auto* sync = node_->hold(uid, entry.root)) {
        hold(entry.id, *sync);
    } else {
        unheld_[entry.id] = {uid, node_->not_held(uid).value_or(NotHeld::NoPlace)};
    }
}

bool SyncController::has_place_elsewhere(const std::string& uid, const std::string& id) const
{
    return held_uid(uid) || std::ranges::any_of(unheld_, [&](const auto& u) {
               return u.first != id && !uid.empty() && u.second.uid == uid && u.second.has_place();
           });
}

void SyncController::forget(const Unheld& unheld)
{
    if (unheld.reason && !unheld.uid.empty() && !held_uid(unheld.uid)) {
        node_->forget(unheld.uid);
    }
}

SyncController::Held& SyncController::hold(const std::string& id, link::LibrarySync& sync_here)
{
    unheld_.erase(id);
    auto held = std::make_unique<Held>();
    held->id = id;
    held->root = sync_here.root();
    held->arriving = has_mark(arriving_mark(held->root));
    held->sync = &sync_here;
    auto* sync = held->sync;
    connect(sync, &link::LibrarySync::applied, this, [this, id](const sync::Changed& changed) {
        if (id == open_id()) {
            facade_.reload_after_sync(changed);
        }
    });
    connect(sync, &link::LibrarySync::unsent_dropped, this, [this, id] {
        tell(tr("This computer only views “%1” now. Changes made here that had not reached the other "
                "computers yet are gone.")
                 .arg(name_of(id)));
    });
    connect(sync, &link::LibrarySync::rebuilt, this, [this, id] {
        tell(tr("“%1” was loaded again from what the other computers have.").arg(name_of(id)));
    });
    connect(sync, &link::LibrarySync::reportChanged, this, [this, id] {
        if (auto* reported = held_for_id(id)) {
            mark_viewing(*reported);
        }
        if (id == open_id()) {
            follow_open_library();
            facade_.fonts()->files_may_have_arrived();
        }
    });
    // An edit here: what a machine would be sent may be another.
    connect(sync, &link::LibrarySync::edited, this, [this, id] {
        if (id == open_id()) {
            facade_.signageMachines()->library_changed();
        }
    });
    auto& out = *held;
    held_[id] = std::move(held);
    mark_viewing(out);
    return out;
}

bool SyncController::held_uid(const std::string& uid) const
{
    return std::ranges::any_of(held_, [&](const auto& h) { return h.second->sync->uid() == uid; });
}

void SyncController::let_go(const std::string& id, bool for_good)
{
    const auto it = held_.find(id);
    if (it == held_.end()) {
        return;
    }
    const auto uid = it->second->sync->uid();
    held_.erase(it);
    if (for_good) {
        node_->forget(uid);
    } else {
        node_->let_go(uid);
    }
}

void SyncController::discard(const std::string& id)
{
    if (const auto why = facade_.libraries()->discard_library(q(id)); !why.isEmpty()) {
        qCWarning(lc_sync).noquote() << "A library not joined is left behind:" << why;
    }
}

bool SyncController::views_only(const std::string& id) const
{
    const auto* held = held_for_id(id);
    if (held == nullptr) {
        const auto* entry = unheld_.contains(id) ? facade_.open_library().registry()->find(id) : nullptr;
        return entry != nullptr && has_mark(viewing_mark(entry->root));
    }
    try {
        // As marked, while the list cannot be read now.
        const auto read = held->list();
        if (read.now() == nullptr) {
            return has_mark(viewing_mark(held->root));
        }
        const auto* me = read.now()->find(held->sync->machine());
        return me != nullptr && !me->removed && !sync::edits(me->role);
    } catch (const std::exception&) {
        return has_mark(viewing_mark(held->root));
    }
}

QString SyncController::signage_invite_here()
{
    return tr("This invite is for a signage machine. Enter it on that machine, which joins the "
              "library to play its programs.");
}

void SyncController::follow_open_library()
{
    facade_.set_read_only(views_only(open_id()));
    const auto* open = open_held();
    const auto report = open != nullptr ? open->sync->report() : link::LibrarySync::Report();
    facade_.set_library_held(report.holds_long);
    // Joined here now, perhaps: the shipped Bibles are not this computer's to
    // copy in.
    facade_.library()->recheck_taking_bibles();
    // A machine may have joined, or been removed.
    facade_.signageMachines()->refresh();
    follow_live();
    follow_arrivals();
    changed();
}

void SyncController::follow_arrivals()
{
    // As the bar counts them (``state_of``): a file is on its way while a
    // computer connected may have it.
    std::map<std::string, FileArrival> arrivals;
    std::set<std::string> elsewhere;
    if (const auto* held = open_held()) {
        const auto& uid = held->sync->uid();
        const auto& net = node_->link();
        const bool connected = std::ranges::any_of(net.peers(), [&](const link::Peer* p) {
            return p->ready() && p->holds_both(uid);
        });
        for (const auto& [path, arriving] : net.media_arriving(uid)) {
            arrivals[path] = {FileArrival::State::Downloading, arriving.bytes, arriving.size};
        }
        for (const auto& path : net.media_coming(uid)) {
            arrivals.try_emplace(path, FileArrival{});
        }
        for (const auto& d : held->sync->missing_media()) {
            const auto [it, added] = arrivals.try_emplace(d.path, FileArrival{});
            if (it->second.size == 0) {
                it->second.size = d.size;
            }
            if (added) {
                if (auto via = net.coming_through(uid, d.path)) {
                    it->second.state = FileArrival::State::Elsewhere;
                    it->second.via = std::move(*via);
                    elsewhere.insert(d.path);
                } else {
                    it->second.state = net.nobody_has(uid, d.path) ? FileArrival::State::Nowhere
                                       : connected                  ? FileArrival::State::Queued
                                                                    : FileArrival::State::Waiting;
                }
            }
        }
    }
    facade_.media()->set_arrivals(std::move(arrivals));
    facade_.media()->set_sync_paused(live_held_);
    // The bar's words follow what the others say is on its way to them.
    if (elsewhere != elsewhere_) {
        elsewhere_ = std::move(elsewhere);
        changed();
    }
}

void SyncController::follow_live()
{
    // While something is live, nothing syncs: no library takes in or sends
    // changes, and nothing goes either way over the network, so the show has
    // this computer's disk and network to itself. It goes on a moment after
    // the last item closes: the next is often about to start.
    if (!pauseDuringServices()) {
        let_live_go();
        return;
    }
    if (facade_.anything_live()) {
        const bool going_on = live_grace_.isActive();
        live_grace_.stop();
        if (!live_held_) {
            live_held_ = true;
            node_->set_paused(true);
            follow_arrivals();
            changed();
        } else if (going_on) {
            changed();
        }
    } else if (live_held_ && !live_grace_.isActive()) {
        live_grace_.start(options_.live_grace_ms);
        changed();
    }
}

void SyncController::let_live_go()
{
    live_grace_.stop();
    if (live_held_) {
        live_held_ = false;
        node_->set_paused(false);
        follow_arrivals();
        changed();
    }
}

void SyncController::tell(const QString& message)
{
    if (facade_.anything_live() || untold_wait_.isActive()) {
        untold_.push_back(message);
    } else {
        emit noticed(message);
    }
}

void SyncController::follow_untold()
{
    if (facade_.anything_live()) {
        untold_wait_.stop();
    } else if (!untold_.empty() && !untold_wait_.isActive()) {
        untold_wait_.start(options_.live_grace_ms);
    }
}

void SyncController::changed()
{
    states_.reset();
    open_.reset();
    if (!state_soon_.isActive()) {
        state_soon_.start();
    }
}

QVariantMap SyncController::state_of(const Held& held) const
{
    const auto report = held.sync->report();
    // Shown as last known; why it cannot be read now outranks all else.
    const auto read = held.list();
    const auto& list = read.known();
    const auto* me = list.find(held.sync->machine());
    const auto& uid = held.sync->uid();
    const bool connected = std::ranges::any_of(node_->link().peers(), [&](const link::Peer* p) {
        return p->ready() && p->holds_both(uid);
    });
    // What is missing here comes only from a computer that has it: what every
    // connected computer said it has not got, or sent wrong, is not
    // downloading, and never will be (a file lost on all of them).
    const auto missing = held.sync->missing_media();
    const auto nowhere = static_cast<int>(std::ranges::count_if(
        missing, [&](const db::MediaDigest& d) { return node_->link().nobody_has(uid, d.path); }));
    // A file on its way is often on no list of what is missing: the change file
    // that names it waits here until it has come.
    auto on_its_way = node_->link().media_coming(uid);
    // Not downloading either: what a computer connected is itself still
    // getting, and has none of to give yet.
    int elsewhere = 0;
    for (const auto& d : missing) {
        if (node_->link().nobody_has(uid, d.path)) {
            continue;
        }
        if (!on_its_way.contains(d.path) && node_->link().coming_through(uid, d.path)) {
            ++elsewhere;
        } else {
            on_its_way.insert(d.path);
        }
    }
    const auto coming = static_cast<int>(on_its_way.size());
    const auto going = static_cast<int>(node_->link().media_going(uid).size());
    // Said whatever the state, as syncing goes on meanwhile; the state itself once
    // nothing passing outranks it.
    QString no_snapshot;
    if (!report.snapshot_problem.empty()) {
        auto why = q(report.snapshot_problem);
        if (why.endsWith(u'.')) {
            why.chop(1);
        }
        no_snapshot =
            tr("%1. Old change files are kept until a snapshot can be written. Sync goes on.").arg(why);
    }
    // Said only once no computer connected has more of the library to give.
    const bool more_comes = node_->more_comes(uid);
    const bool long_waited = report.waiting_since.isValid()
                             && report.waiting_since.addDays(1) <= QDateTime::currentDateTimeUtc();
    const auto refused = refused_text(report);
    bool trouble = false;
    QString state;
    QString text;
    const auto& invite = held.invite(read);
    // Off the list, or never let on it (a move a removal cancelled): removed
    // all the same.
    const bool removed = list.turned_away(held.sync->machine());
    if (!read.unreadable().empty()) {
        state = QStringLiteral("problem");
        text = q(read.unreadable());
    } else if (removed) {
        state = QStringLiteral("removed");
        text = tr("This computer was removed from the library. To come back, stop syncing it here, then "
                  "join with a new invite.");
    } else if (const auto why = stopped_text(report); !why.isEmpty()) {
        state = QStringLiteral("problem");
        text = why;
    } else if (!report.opened) {
        state = QStringLiteral("starting");
        text = tr("Starting…");
    } else if (const auto shut = node_->shut_out(uid); shut == link::SyncNode::ShutOut::LeftOut) {
        state = QStringLiteral("problem");
        text = held.arriving
                   ? tr("The other computers don’t share this library with this one: they haven’t heard that it "
                        "joined, or it was removed. Connect every computer of the library. If that doesn’t help, "
                        "remove this library here, and ask for a new invite.")
                   : tr("The other computers don’t share this library with this one: they haven’t heard that it "
                        "joined, or it was removed. Connect every computer of the library. If that doesn’t help, "
                        "stop syncing this library here, then join again with a new invite. Your copy stays here "
                        "as a library of its own.");
    } else if (shut == link::SyncNode::ShutOut::RanOut) {
        state = QStringLiteral("problem");
        text = held.arriving ? tr("The invite ran out before the library could be reached. Remove this library "
                                  "here, and ask for a new invite.")
                             // All of it came first, and may have been worked in.
                             : tr("The invite ran out before the other computers heard that this one joined. Stop "
                                  "syncing this library here, then join again with a new invite. Your copy stays "
                                  "here as a library of its own.");
    } else if (held.arriving && !invite && !list.founded()) {
        // Its join entry, written before this, is gone or cannot be read: no
        // founding is let in without the invite it holds.
        state = QStringLiteral("problem");
        text = tr("What this computer joins the library by can’t be read. If it stays so, remove this library here "
                  "and ask for a new invite.");
    } else if (report.first_share) {
        state = QStringLiteral("sending");
        text = tr("Putting the library online…");
    } else if (!report.arrived && node_->waiting_for_sync_now()) {
        state = QStringLiteral("paused");
        text = tr("Waiting for Sync Now");
    } else if (!report.arrived && !node_->link().heard(uid).connected) {
        state = QStringLiteral("waiting");
        text = tr("Waiting for another computer that shares this library. Open SeventhSlide there. The library can "
                  "be opened here after that.");
        trouble = long_waited;
    } else if (!node_->link().failing(uid).empty()) {
        state = QStringLiteral("problem");
        text = tr("This computer couldn’t save what the other computers sent. Make sure its disk isn’t full. "
                  "SeventhSlide keeps trying.");
    } else if (!report.arrived && more_comes) {
        state = QStringLiteral("joining");
        text = tr("Getting the library…");
    } else if (report.end == End::WaitsForMove) {
        state = QStringLiteral("blocked");
        text = tr("Waiting to hear from the other computers.");
        trouble = long_waited;
    } else if (!refused.isEmpty()) {
        state = QStringLiteral("problem");
        text = refused;
    } else if (const auto viewer = held.sync->only_viewer(); !more_comes && !viewer.empty()) {
        // A viewer writes no snapshot, so waiting for an editor does not help.
        state = QStringLiteral("blocked");
        text = tr("Some changes are only on “%1”, which only views this library. Make it an editor to get them.")
                   .arg(q(viewer));
        trouble = true;
    } else if (!more_comes && (!report.arrived || report.end == End::WaitsForFiles || !report.waits.empty())) {
        state = QStringLiteral("blocked");
        text = tr("Waiting for another computer that can edit this library. Open SeventhSlide there.");
        trouble = long_waited;
    } else if (!report.media.over.empty()) {
        state = QStringLiteral("full");
        const auto& over = report.media.over;
        const auto others = static_cast<int>(over.size()) - 1;
        text = others == 0
                   ? tr("Over its size limit of %1: “%2” isn't syncing")
                         .arg(gigabytes(report.media.limit), q(over.front().title))
                   : tr("Over its size limit of %1: “%2” and %n other file(s) aren't syncing", nullptr, others)
                         .arg(gigabytes(report.media.limit), q(over.front().title));
    } else if (held.sync->paused()) {
        state = QStringLiteral("paused");
        text = node_->waiting_for_sync_now() ? tr("Waiting for Sync Now")
               : facade_.anything_live()     ? tr("Syncing waits until nothing is live")
                                             : tr("Syncing goes on in a moment");
    } else if (connected && coming > 0) {
        state = QStringLiteral("downloading");
        text = tr("Downloading %n file(s)", nullptr, coming);
    } else if (report.unsent) {
        state = QStringLiteral("sending");
        text = tr("Sending changes");
    } else if (going > 0) {
        state = QStringLiteral("sending");
        text = tr("Sending %n file(s)", nullptr, going);
    } else if (!no_snapshot.isEmpty()) {
        state = QStringLiteral("problem");
        text = no_snapshot;
    } else if (!connected) {
        state = QStringLiteral("waiting");
        text = tr("Waiting for the other computers");
    } else if (held.arriving && !all_here(held)) {
        state = QStringLiteral("joining");
        text = tr("Getting the library…");
    } else if (nowhere > 0) {
        state = QStringLiteral("missing");
        text = tr("%n file(s) missing here and on every computer connected", nullptr, nowhere);
    } else if (elsewhere > 0) {
        state = QStringLiteral("elsewhere");
        text = tr("Waiting for %n file(s) still on the way to another computer", nullptr, elsewhere);
    } else {
        state = QStringLiteral("uptodate");
        text = tr("Up to date");
    }
    trouble = trouble || state == QStringLiteral("problem") || state == QStringLiteral("removed")
              || state == QStringLiteral("full") || state == QStringLiteral("missing");
    QVariantMap out{{QStringLiteral("state"), state},
                    {QStringLiteral("text"), text},
                    {QStringLiteral("trouble"), trouble},
                    {QStringLiteral("snapshotProblem"), no_snapshot},
                    {QStringLiteral("viewOnly"), me != nullptr && !sync::edits(me->role)},
                    {QStringLiteral("active"), active(held)},
                    {QStringLiteral("arriving"), held.arriving},
                    {QStringLiteral("name"), name_of(held.id)},
                    {QStringLiteral("missing"), nowhere},
                    {QStringLiteral("elsewhere"), elsewhere}};
    if (held.arriving && held.progress) {
        out.insert(QStringLiteral("progress"), *held.progress);
    }
    return out;
}

void SyncController::follow_joins()
{
    const auto percent = [](const std::optional<double>& p) { return p ? static_cast<int>(*p * 100) : -1; };
    for (const auto& [id, held] : held_) {
        const auto& uid = held->sync->uid();
        if (const auto shut = node_->shut_out(uid); shut != held->shut_out) {
            held->shut_out = shut;
            changed();
        }
        if (!held->arriving) {
            continue;
        }
        if (const auto size = node_->link().library_size(uid); size > 0) {
            held->size = size;
        }
        // Missing once joined (none before), and no computer has them.
        std::int64_t not_coming = 0;
        for (const auto& file : held->sync->missing_media()) {
            if (node_->link().nobody_has(uid, file.path)) {
                not_coming += file.size;
            }
        }
        const auto progress = held->here ? join_progress(*held->here, held->size, not_coming) : std::nullopt;
        // The window is told when the whole percent moves, not each second.
        if (percent(progress) != percent(held->progress)) {
            held->progress = progress;
            changed();
        }
        // Measured once a size is said, and again while something moves: a
        // join waiting on a computer that is off walks no folder each second.
        if (!held->measuring && held->size > 0 && (!held->here || active(*held))) {
            held->measuring = true;
            link::run_off_thread(
                this, *QThreadPool::globalInstance(),
                [store = held->sync->shared_store(), media = held->sync->media()] {
                    return joining_bytes_here(*store, media);
                },
                [this, id](std::int64_t here) {
                    if (auto* again = held_for_id(id)) {
                        again->here = here;
                        again->measuring = false;
                    }
                });
        }
    }
}

bool SyncController::active(const Held& held) const
{
    return held.sync->busy() || node_->link().moving(held.sync->uid());
}

QVariantMap SyncController::libraryStates() const
{
    if (!states_) {
        QVariantMap out;
        for (const auto& [id, held] : held_) {
            out[q(id)] = state_of(*held);
        }
        const auto* registry = facade_.open_library().registry();
        for (const auto& [id, unheld] : unheld_) {
            const auto reason = unheld.reason;
            const auto* entry = registry != nullptr ? registry->find(id) : nullptr;
            if (reason == NotHeld::Earlier && entry != nullptr) {
                // Still on its way, it does not stand in for this one.
                const auto& again = unheld.joined_again;
                const bool joined_again =
                    !again.empty()
                    && (std::ranges::any_of(unheld_, [&](const auto& u) { return u.second.uid == again; })
                        || std::ranges::any_of(held_, [&](const auto& h) {
                               return !h.second->arriving && h.second->sync->uid() == again;
                           }));
                out[q(id)] = QVariantMap{
                    {QStringLiteral("state"), QStringLiteral("earlier")},
                    {QStringLiteral("text"),
                     earlier_text(entry->root, q(entry->name), unheld.unsynced, joined_again)},
                    {QStringLiteral("trouble"), true},
                    {QStringLiteral("viewOnly"), has_mark(viewing_mark(entry->root))},
                    {QStringLiteral("joinedAgain"), joined_again}};
                continue;
            }
            const auto text =
                !reason ? tr("Another library here is this same synced library, so this copy of it is not synced. Stop "
                             "syncing it to keep it as a library of its own, or remove it from the list of libraries.")
                : reason == NotHeld::AnotherKey
                    ? tr("This computer’s sync key is not the one it joined this library with. Put the key back from a "
                         "backup and open SeventhSlide again, or stop syncing it here, then join it again by a new "
                         "invite.")
                : reason == NotHeld::Unreadable
                    ? tr("This library’s sync folder cannot all be read, so it is not synced here. Press "
                         "Sync Now to try again, or start SeventhSlide again; or stop syncing it here, then join it "
                         "again by a new invite.")
                    : tr("This computer has no place of its own in this synced library here: stop syncing it, then "
                         "join it again by a new invite, or share it again if no other computer can invite.");
            out[q(id)] = QVariantMap{{QStringLiteral("state"), QStringLiteral("problem")},
                                     {QStringLiteral("text"), text},
                                     {QStringLiteral("trouble"), true}};
        }
        states_ = std::move(out);
    }
    return *states_;
}

QStringList SyncController::notTold() const
{
    QStringList out;
    const auto* registry = facade_.open_library().registry();
    for (const auto& [id, unheld] : unheld_) {
        const auto* entry = registry != nullptr ? registry->find(id) : nullptr;
        if (unheld.reason == NotHeld::Earlier && !unheld.told && entry != nullptr) {
            out.push_back(q(entry->name));
        }
    }
    return out;
}

void SyncController::told()
{
    const auto* registry = facade_.open_library().registry();
    for (auto& [id, unheld] : unheld_) {
        const auto* entry = registry != nullptr ? registry->find(id) : nullptr;
        if (unheld.reason == NotHeld::Earlier && !unheld.told && entry != nullptr) {
            (void)set_mark(told_mark(entry->root), "Said here: this library has to be shared again.\n");
            unheld.told = true;
        }
    }
    changed();
}

QVariantMap SyncController::openLibrary() const
{
    if (open_) {
        return *open_;
    }
    QVariantMap out;
    const auto* held = open_held();
    // One it cannot hold is synced all the same, with its problem: what
    // to do is to stop syncing it.
    const bool unheld = held == nullptr && unheld_.contains(open_id());
    out[QStringLiteral("synced")] = held != nullptr || unheld;
    if (unheld) {
        out.insert(libraryStates().value(q(open_id())).toMap());
    } else if (held != nullptr) {
        out.insert(libraryStates().value(q(held->id)).toMap());
    }
    // Over the state's: none until the window is ready.
    const auto* registry = facade_.open_library().registry();
    const auto* entry = registry != nullptr && facade_.ready() ? registry->active() : nullptr;
    out[QStringLiteral("name")] = entry != nullptr ? q(entry->name) : QString();
    if (held == nullptr) {
        open_ = out;
        return out;
    }
    const auto read = held->list();
    const auto& list = read.known();
    const auto& me = held->sync->machine();
    if (const auto* self = list.find(me)) {
        out[QStringLiteral("role")] = q(std::string(sync::role_name(self->role)));
    }
    const auto used = held->sync->report().media.used;
    out[QStringLiteral("sizeLimit")] = static_cast<double>(list.size_limit);
    out[QStringLiteral("sizeUsed")] = static_cast<double>(used);
    out[QStringLiteral("utilization")] = utilization_text(used, list.size_limit);
    // The computers on the list: one off it (removed, left, or joined again
    // under another machine id) is kept there for the files it sent, and
    // shown no more.
    QVariantList computers;
    for (const auto& [machine, m] : list.members) {
        if (m.removed) {
            continue;
        }
        const bool on = std::ranges::any_of(node_->link().peers(), [&](const link::Peer* p) {
            return p->ready() && p->key() == m.key && p->libraries().contains(held->sync->uid());
        });
        const auto heard = node_->last_heard(m.key);
        computers.push_back(QVariantMap{
            {QStringLiteral("key"), q(machine)},
            {QStringLiteral("machine"), q(machine)},
            {QStringLiteral("name"), q(m.name)},
            {QStringLiteral("role"), q(std::string(sync::role_name(m.role)))},
            {QStringLiteral("holdsAdminKey"), m.has_admin_key()},
            {QStringLiteral("connected"), on},
            {QStringLiteral("thisComputer"), machine == me},
            {QStringLiteral("lastHeard"), q(heard)},
            {QStringLiteral("joined"), q(m.joined)},
            {QStringLiteral("earlierEntry"), list.earlier_entry(m)},
            {QStringLiteral("founded"), m.founded},
            {QStringLiteral("addresses"), q_list(m.addresses)},
            {QStringLiteral("typedAddresses"), q_list(node_->typed_addresses(m))},
            {QStringLiteral("picture"), picture_map(m.picture)}});
    }
    // Then the invites waiting for their computers, each a row of its own.
    for (const auto& made : sync::waiting_invites(list)) {
        computers.push_back(QVariantMap{
            {QStringLiteral("key"), QStringLiteral("invite:") + q(made.id)},
            {QStringLiteral("invite"), q(made.id)},
            {QStringLiteral("name"), tr("Unclaimed Invite")},
            {QStringLiteral("role"), q(std::string(sync::role_name(made.role)))},
            {QStringLiteral("expires"), q(made.expires)},
            {QStringLiteral("holdsAdminKey"), false},
            {QStringLiteral("addresses"), QStringList()},
            {QStringLiteral("typedAddresses"), q_list(node_->reach().invite_addresses(held->sync->uid(), made.id))}});
    }
    out[QStringLiteral("computers")] = computers;
    open_ = out;
    return out;
}

QString SyncController::import_note(const QStringList& titles, std::int64_t bytes) const
{
    const auto* held = open_held();
    if (held == nullptr || titles.isEmpty()) {
        return {};
    }
    const auto media = held->sync->report().media;
    if (media.limit <= 0 || media.used + bytes <= media.limit) {
        return {};
    }
    const auto what = titles.size() == 1 ? tr("“%1” is").arg(titles.front())
                                         : tr("These %n files are", nullptr, static_cast<int>(titles.size()));
    return tr("This library is at %1 of its %2 size limit. %3 imported, but would go over it, so it "
              "stays on this computer and won't sync to the others until there is room.")
        .arg(gigabytes(media.used), gigabytes(media.limit), what);
}

QString SyncController::why_not_open(const std::string& id) const
{
    // A library joined here may be opened once all of it is here: opened part
    // way, what has not come yet (its outputs, a profile, its settings) is
    // missing from the window, and what the window makes of the gap would
    // go to every computer.
    const auto* held = held_for_id(id);
    if (held == nullptr) {
        const auto* entry = unheld_.contains(id) ? facade_.open_library().registry()->find(id) : nullptr;
        return entry != nullptr && has_mark(arriving_mark(entry->root))
                   ? tr("This library had not all arrived from the other computers, and is not synced here: its line "
                        "here says why.")
                   : QString();
    }
    const auto report = held->sync->report();
    if (report.arrived && (!held->arriving || all_here(*held))) {
        return {};
    }
    if (!report.opened && report.problem.empty()) {
        return tr("Sync is still opening this library. Try again in a moment.");
    }
    return tr("This library is still on its way from the other computers. It can be opened once it "
              "has arrived: the bar at the bottom of the window shows how it is getting on.");
}

link::LibrarySync* SyncController::open_sync() const
{
    const auto* held = open_held();
    return held != nullptr ? held->sync : nullptr;
}

std::string SyncController::open_name() const
{
    const auto* registry = facade_.open_library().registry();
    const auto* entry = registry != nullptr ? registry->active() : nullptr;
    return entry != nullptr ? entry->name : std::string();
}

void SyncController::began()
{
    ++working_;
    emit workingChanged();
}

void SyncController::done(const QString& action, const json& reply)
{
    --working_;
    emit workingChanged();
    if (!reply.value("ok", false)) {
        qCInfo(lc_sync).noquote() << action << "not done:" << q(reply.value("error", std::string()));
    }
    emit finished(action, reply_map(reply));
    changed();
}

void SyncController::run(Held& held,
                         std::function<json(sync::SyncStore&, const sync::Identity&)> work,
                         std::function<void(json)> then)
{
    // ``then`` on a turn of its own: it may let go of the library, and so of
    // the LibrarySync whose reply this is.
    held.sync->run(std::move(work), [this, then = std::move(then)](json reply) {
        QTimer::singleShot(0, this, [then, reply = std::move(reply)] { then(reply); });
    });
}

QString SyncController::clear_earlier_sync(const fs::path& root)
{
    std::error_code ec;
    const auto folder = library::sync_root(root);
    const bool left_there = fs::exists(folder, ec) && !fs::is_empty(folder, ec);
    auto& db = *facade_.open_library().database();
    if (left_there) {
        if (const auto moved = put_sync_aside(root)) {
            return tr("What this library synced with before could not be moved aside (%1).").arg(q(moved.message()));
        }
    }
    try {
        // Its signage machines were linked to the library it was.
        db::SignageRepository machines(db);
        for (const auto& machine : machines.machines_with_rows()) {
            machines.forget_machine(machine);
        }
        // A copy of one an earlier version shared is not to go by its id.
        const bool copy = std::ranges::any_of(
            unheld_, [uid = db::library_uid(db)](const auto& u) { return u.second.uid == uid; });
        if (db::SyncBookkeeping book(db); left_there || copy || book.synced_before()) {
            book.start_afresh();
        }
    } catch (const std::exception& ex) {
        return tr("This library could not start syncing afresh. %1")
            .arg(report_entry_error(__func__, ex));
    }
    return {};
}

QString SyncController::putOnline(const QString& passphrase)
{
    if (!facade_.ready() || facade_.open_library().database() == nullptr) {
        return refusal::no_library();
    }
    if (open_held() != nullptr) {
        return tr("This library is synced already.");
    }
    if (facade_.readOnly()) {
        return tr("This library is view only on this computer: stop syncing it here first.");
    }
    const auto unheld = unheld_.find(open_id());
    if (unheld != unheld_.end() && unheld->second.tried_again()) {
        return tr("This library is synced already, though it cannot be now: stop syncing it here first.");
    }
    if (const auto problem = sync::passphrase_problem(passphrase.toStdString())) {
        return q(*problem);
    }
    const auto* entry = facade_.open_library().registry()->active();
    auto uid = db::library_uid(*facade_.open_library().database());
    if (held_uid(uid)) {
        return tr("Another library on this computer is this library, synced: open that one.");
    }
    if (auto problem = clear_earlier_sync(entry->root); !problem.isEmpty()) {
        return problem;
    }
    if (unheld != unheld_.end()) {
        // The library it was is let go of here for good.
        forget(unheld->second);
        unheld_.erase(unheld);
    }
    uid = db::library_uid(*facade_.open_library().database());
    const auto id = entry->id;
    auto* sync = node_->hold_new(uid, entry->root);
    if (sync == nullptr) {
        return tr("This computer’s settings could not be saved.");
    }
    auto& held = hold(id, *sync);
    began();
    run(held,
        [uid, pass = passphrase.toStdString(), params = options_.box_params](sync::SyncStore& store,
                                                                            const sync::Identity& me) {
            const auto founded = sync::MemberLog(store, me, uid).found(pass, params);
            return json{{"ok", true}, {"wrote", true}, {"recovery_code", founded.recovery_code}};
        },
        [this, id](json reply) {
            if (auto* h = held_for_id(id); h != nullptr) {
                if (reply.value("ok", false)) {
                    if (!node_->sync_automatically()) {
                        node_->sync_now();
                    }
                } else {
                    let_go(id, true);
                }
            }
            follow_open_library();
            done(QStringLiteral("putOnline"), reply);
        });
    return {};
}

void SyncController::note_joined_again(const std::string& uid, const std::string& name)
{
    const auto* registry = facade_.open_library().registry();
    const auto named = [&](const auto& u) {
        const auto* entry = registry->find(u.first);
        return u.second.reason == NotHeld::Earlier && entry != nullptr && entry->name == name;
    };
    const auto it = std::ranges::find_if(unheld_, named);
    if (it != unheld_.end() && std::ranges::count_if(unheld_, named) == 1) {
        (void)set_mark(joined_again_mark(registry->find(it->first)->root), uid.c_str());
        it->second.joined_again = uid;
    }
}

QString SyncController::joinLibrary(const QString& code)
{
    const auto text = code.trimmed().toStdString();
    sync::SignedInvite invite;
    try {
        invite = sync::read_invite(text);
    } catch (const std::exception& ex) {
        // A code mistyped or half pasted is the operator's to put right, not
        // a failure: said, and not logged, as readInvite says it.
        return message_for_operator(ex);
    }
    if (sync::invite_expired(invite.invite)) {
        return tr("This invite has expired. Ask for a new one.");
    }
    if (!sync::holds_library(invite.invite.role)) {
        return signage_invite_here();
    }
    const auto uid = invite.invite.library;
    if (held_uid(uid)
        || std::ranges::any_of(unheld_, [&](const auto& u) { return u.second.uid == uid; })) {
        return tr("This computer has that library already: stop syncing the copy here first.");
    }
    if (node_->joined_before(invite.invite)) {
        return tr("This computer joined by this invite before. Ask for a new one.");
    }
    auto* registry = facade_.open_library().registry();
    if (registry == nullptr) {
        return tr("This computer’s list of libraries could not be read.");
    }
    const auto created = registry->create(invite.invite.name.empty() ? "Synced library" : invite.invite.name);
    if (!created.ok()) {
        return q(created.error);
    }
    const auto* entry = registry->find(created.id);
    const auto id = created.id;
    // Before anything of it is here: at no moment may it be opened short of the rest.
    std::error_code ec;
    fs::create_directories(library::sync_root(entry->root), ec);
    if (!set_mark(arriving_mark(entry->root), "Joined here: not all of the library has arrived yet.\n")) {
        const auto root = q(entry->root.string());
        discard(id);
        return tr("The library could not be made in %1.").arg(root);
    }
    auto* sync = node_->hold_joining(invite.invite, entry->root);
    if (sync == nullptr) {
        discard(id);
        return tr("This computer’s settings could not be saved.");
    }
    auto& held = hold(id, *sync);
    facade_.libraries()->refresh();
    began();
    run(held,
        [uid, text](sync::SyncStore& store, const sync::Identity& me) {
            sync::MemberLog(store, me, uid).join(sync::read_invite(text));
            return json{{"ok", true}, {"wrote", true}};
        },
        [this, id, uid, name = entry->name](json reply) {
            if (reply.value("ok", false)) {
                // Reach goes through the members the invite names (a
                // server), or the computer that made it (on the church
                // network), from the join entry, and keeps trying until the
                // library comes.
                note_joined_again(uid, name);
                reply["id"] = id;
                if (!node_->sync_automatically()) {
                    node_->sync_now();
                }
                if (options_.network) {
                    node_->reach().check();
                }
            } else if (const auto* joined = held_for_id(id); joined != nullptr && joined->sync->uid() == uid) {
                // Not joined: no library made for it is left behind, nor its
                // folder, which no library made later would take.
                let_go(id, true);
                discard(id);
            }
            done(QStringLiteral("join"), reply);
        });
    return {};
}

QString SyncController::stopSyncing(const QString& id_text)
{
    const auto id = id_text.toStdString();
    auto* held = held_for_id(id);
    if (held == nullptr && unheld_.contains(id)) {
        // Not held, it writes nothing: put aside next, as a stop says it is
        // done once it has begun. No computer has one of an earlier version on
        // a list it goes by, to hear that this one left.
        const bool earlier = unheld_.at(id).reason == NotHeld::Earlier;
        began();
        QTimer::singleShot(0, this, [this, id, earlier] { finish_stop(id, earlier); });
        return {};
    }
    if (held == nullptr) {
        return tr("That library is not synced.");
    }
    const auto uid = held->sync->uid();
    began();
    run(*held,
        [uid, sync = held->sync](sync::SyncStore& store, const sync::Identity& me) {
            const auto not_left = [](const std::string& why, const std::string& when) {
                return json{{"ok", false},
                            {"error", why + " To stop syncing it " + when
                                          + ", remove the library from this computer; the other computers are not "
                                            "told."}};
            };
            // Not while the list cannot be read: the leave goes on it, with what this
            // computer has of the library.
            // Where part of it is lost, none can be written: it stops without one.
            if (const auto read = sync::member_list(store, uid); read.lost()) {
                return json{{"ok", true}, {"untold", true}};
            } else if (read.now() == nullptr) {
                return not_left(read.unreadable(), "before then");
            }
            sync::MemberLog log(store, me, uid);
            const auto list = log.members();
            const auto* self = list.find(me.machine);
            const bool leaving = self != nullptr && !self->removed;
            if (leaving) {
                sync::FileCounts here;
                try {
                    here = sync->files_here(list);
                } catch (const std::exception& ex) {
                    return not_left(util::message_for_people(ex), "here");
                }
                log.leave(here[me.machine]);
            }
            // What the others are to have: this computer's last entries (its
            // leave, now or from a stop that went no further); none when it
            // was never on the list.
            const auto mine = self != nullptr ? sync::member_list(store, uid).last_of(me.key.public_key())
                                              : std::vector<std::string>();
            return json{{"ok", true}, {"wrote", leaving}, {"entries", mine}};
        },
        [this, id](json reply) {
            if (!reply.value("ok", false)) {
                done(QStringLiteral("stopSyncing"), reply);  // still synced, as it was
                return;
            }
            if (reply.value("untold", false)) {
                finish_stop(id, false);
                return;
            }
            // Not syncing automatically, nothing would carry the leave out.
            if (!node_->sync_automatically()) {
                node_->sync_now();
            }
            await_leave(id, reply.value("entries", std::vector<std::string>()));
        });
    return {};
}

void SyncController::await_leave(const std::string& id, const std::vector<std::string>& entries)
{
    const auto* held = held_for_id(id);
    if (entries.empty() || held == nullptr) {
        finish_stop(id, true);
        return;
    }
    // Until a computer connected now says it has the leave, or a while has
    // passed: once the library is put aside, nothing here sends it.
    const auto uid = held->sync->uid();
    auto* poll = new QTimer(this);
    poll->setInterval(200);
    // Noted as it is said: it may close the connection right after.
    const auto taken = std::make_shared<bool>(false);
    const auto look = [&link = node_->link(), uid, entries, taken] {
        *taken = *taken || std::ranges::any_of(link.peers(), [&](const link::Peer* p) {
            return p->ready() && p->has_all(uid, entries);
        });
    };
    connect(&node_->link(), &link::Link::heard_from, poll, look);
    connect(poll, &QTimer::timeout, this,
            [this, poll, id, look, taken, until = QDeadlineTimer(options_.leave_wait_ms)] {
                look();
                if (*taken || until.hasExpired()) {
                    // Stopped now, so it cannot fire again before it is deleted.
                    poll->stop();
                    poll->deleteLater();
                    finish_stop(id, *taken);
                }
            });
    poll->start();
}

void SyncController::finish_stop(const std::string& id, bool heard)
{
    const auto* held = held_for_id(id);
    const auto* registry = facade_.open_library().registry();
    const auto* entry = registry != nullptr ? registry->find(id) : nullptr;
    if (held == nullptr && (!unheld_.contains(id) || entry == nullptr)) {
        done(QStringLiteral("stopSyncing"),
             link::failure(tr("That library is no longer on this computer.").toStdString()));
        return;
    }
    const auto root = held != nullptr ? held->sync->root() : entry->root;
    const bool was_held = held != nullptr;
    const auto was = was_held ? Unheld{held->sync->uid(), std::nullopt} : unheld_.at(id);
    let_go(id);
    unheld_.erase(id);
    // A plain library again: what it synced with is kept beside it, not used.
    const auto ec = put_sync_aside(root);
    if (ec) {
        // Synced still, with this computer off its list; its place here still
        // its own, whatever copy of it is listed before it.
        unheld_[id] = was_held ? Unheld{was.uid, NotHeld::Unreadable} : was;
        follow_registry();
        done(QStringLiteral("stopSyncing"),
             link::failure(tr("The library's sync folder could not be moved aside (%1), so it still counts as "
                              "synced here. Try “Stop syncing” again.")
                               .arg(q(ec.message()))
                               .toStdString()));
        return;
    }
    if (was_held) {
        node_->forget(was.uid);
    } else {
        forget(was);
    }
    try {
        // Its own library from now on, under a uid of its own.
        auto db = db::Database::open_file(library::database_file(root));
        db::SyncBookkeeping(db).leave_synced_library();
    } catch (const std::exception& ex) {
        follow_open_library();
        done(QStringLiteral("stopSyncing"),
             link::failure(tr("The library stopped syncing, but could not be made a library of its "
                              "own. %1 Do not put it online again until it is.")
                               .arg(report_entry_error(__func__, ex))
                               .toStdString()));
        return;
    }
    follow_registry();  // a copy of it here may be no copy now
    done(QStringLiteral("stopSyncing"), json{{"ok", true}, {"heard", heard}});
}

void SyncController::syncNow()
{
    // Nothing is live: the moment after the last item need not be waited out.
    if (!facade_.anything_live()) {
        let_live_go();
        follow_registry();
    }
    node_->sync_now();
    changed();
}

}  // namespace seventhslide::app
