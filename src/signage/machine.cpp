#include "seventhslide/machine/machine.hpp"

#include "seventhslide/crypto/sha256.hpp"
#include "seventhslide/json/read.hpp"
#include "seventhslide/library/computer_key.hpp"
#include "seventhslide/library/library.hpp"
#include "seventhslide/library/machine_store.hpp"
#include "seventhslide/library/store_file.hpp"
#include "seventhslide/link/editions_in.hpp"
#include "seventhslide/link/library_sync.hpp"
#include "seventhslide/link/local_control.hpp"
#include "seventhslide/link/off_thread.hpp"
#include "seventhslide/link/peer.hpp"
#include "seventhslide/link/sync_settings.hpp"
#include "seventhslide/machine/player.hpp"
#include "seventhslide/platform/computer_name.hpp"
#include "seventhslide/sync/identity.hpp"
#include "seventhslide/sync/member_list.hpp"
#include "seventhslide/sync/now_utc.hpp"
#include "seventhslide/util/atomic_file.hpp"
#include "seventhslide/util/error_text.hpp"
#include "seventhslide/util/read_file.hpp"
#include "seventhslide/util/strings.hpp"
#include "seventhslide/version.hpp"
#include "utf8_text.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QLoggingCategory>
#include <QTimer>

#include <algorithm>
#include <chrono>
#include <system_error>
#include <utility>

namespace seventhslide::machine {
namespace {

namespace fs = std::filesystem;
using app::q;
using nlohmann::json;

Q_LOGGING_CATEGORY(lc_machine, "seventhslide.signage", QtInfoMsg)

constexpr std::string_view k_held_filename = "held.json";
constexpr std::string_view k_active_filename = "active.json";
constexpr std::string_view k_editions_dirname = "editions";
constexpr std::string_view k_updates_filename = "updates.json";
constexpr int k_registry_format = 2;

[[nodiscard]] json read_json_file(const fs::path& path)
{
    const auto text = util::read_file(path);
    return text ? json::parse(*text, nullptr, /*allow_exceptions=*/false) : json(nullptr);
}

/// Whether ``j`` was written.
bool write_json_file(const fs::path& path, const json& j)
{
    if (!util::write_file_atomically(path, j.dump(2))) {
        qCWarning(lc_machine).noquote() << "Could not write" << q(path.string());
        return false;
    }
    return true;
}

/// An edition read, and where its files are laid out.
struct Prepared {
    std::optional<signage::EditionContent> content;
    fs::path media;
    std::string error;
    /// A part or file of it was not here as its index names it, and what was
    /// there in its place is gone: to be fetched again.
    bool lacking = false;
};

[[nodiscard]] bool whole(const fs::path& file, std::int64_t size)
{
    std::error_code err;
    return fs::is_regular_file(file, err) && static_cast<std::int64_t>(fs::file_size(file, err)) == size && !err;
}

/// Read edition ``hash`` (``index``) from the folder by digest ``folder``,
/// and lay its files out by their paths under ``<folder>/<hash>/media``: hard
/// links where the disk has them, copies where not.
[[nodiscard]] Prepared prepare(const fs::path& folder, const std::string& hash, const signage::EditionIndex& index)
{
    Prepared out;
    try {
        out.content = signage::read_edition(index, [&](const std::string& sha256) {
            const auto part = link::EditionsIn::part_path(folder, sha256);
            auto text = util::read_file(part);
            if (!text || crypto::sha256_hex(*text) != sha256) {
                // Cut short as the power went.
                util::remove_quietly(part);
                out.lacking = true;
                throw std::runtime_error("a part of it is missing on this machine.");
            }
            return std::move(*text);
        });
    } catch (const std::exception& ex) {
        qCWarning(lc_machine).noquote() << "A program could not be read:" << ex.what();
        out.error = "The program could not be read: " + util::message_for_people(ex);
        return out;
    }
    const auto own = folder / hash;
    out.media = own / "media";
    std::error_code ec;
    fs::create_directories(out.media, ec);
    if (!util::write_file_atomically(link::EditionsIn::index_path(folder, hash),
                                     signage::edition_index_to_json(index).dump())) {
        out.error = "The program could not be kept on this machine: its disk may be full.";
        return out;
    }
    for (const auto& file : index.files) {
        const auto to = out.media / file.path;
        if (whole(to, file.size)) {
            continue;  // laid out before, whole
        }
        fs::create_directories(to.parent_path(), ec);
        fs::remove(to, ec);
        const auto from = link::EditionsIn::file_path(folder, file.root);
        if (!whole(from, file.size)) {
            fs::remove(from, ec);
            out.lacking = true;
            out.error = "A file of the program is missing on this machine.";
            return out;
        }
        if (!library::link_or_copy(from, to) || !whole(to, file.size)) {
            out.error = "A file of the program could not be laid out on this machine: its disk may be full.";
            return out;
        }
    }
    return out;
}

}  // namespace

json Playing::to_json() const
{
    return {{"library", library},     {"edition", edition}, {"program", program},  {"name", name},
            {"from", from},           {"from_name", from_name}, {"received_at", received_at},
            {"send", send},           {"sent_at", sent_at}};
}

std::optional<Playing> Playing::from_json(const json& j)
{
    if (!j.is_object()) {
        return std::nullopt;
    }
    using seventhslide::json::str_or;
    Playing out{str_or(j, "library"),     str_or(j, "edition"), str_or(j, "program"),
                str_or(j, "name"),        str_or(j, "from"),    str_or(j, "from_name"),
                str_or(j, "received_at"), str_or(j, "send"),    str_or(j, "sent_at")};
    // The edition names a folder here: 64 lower-case hex digits, nothing else.
    if (!sync::is_library_uid(out.library) || !sync::is_part_name(out.edition)) {
        return std::nullopt;
    }
    return out;
}

Machine::Machine(MachineOptions options)
    : options_(std::move(options)), held_file_(options_.data / k_held_filename)
{
    const auto shown = options_.data.string();
    std::error_code ec;
    fs::create_directories(options_.data / library::k_libraries_dirname, ec);
    if (ec) {
        throw std::runtime_error("The signage machine's folder " + shown + " could not be made: " + ec.message());
    }
    // Held by the system, so one a machine that died left behind is no
    // machine's, whatever the file says.
    switch (lock_.take(options_.data / "signage.lock")) {
    case util::FileLock::Got::Taken:
        break;
    case util::FileLock::Got::Held:
        throw std::runtime_error("Another signage machine is running with the folder " + shown + ".");
    case util::FileLock::Got::Failed:
        throw std::runtime_error("Whether another signage machine is running with the folder " + shown
                                 + " cannot be told, as its lock cannot be taken: " + lock_.error()
                                 + ". Keep the folder on a disk of this computer's.");
    }
    // What a crash left half written.
    for (const auto& dir : {options_.data, options_.data / k_editions_dirname / "parts"}) {
        util::remove_old_temps(dir, std::chrono::hours(1), util::Sweep::Folder);
    }
    // Its machine ids: its own, and one in each library it joins.
    machines_ = std::make_unique<library::MachineStore>(options_.data);
    auto& machine = *machines_;
    machine.load();
    if (machine.machine_id().empty()) {
        throw std::runtime_error(machine.load_error());
    }
    load_registry();
    // Named as it was last named; the name it is started with is its first.
    auto settings = link::SyncSettings::load(options_.data);
    auto name = settings.computer_name;
    if (name.empty() && !util::trim(options_.name).empty()) {
        name = util::trim(options_.name);
        settings.computer_name = name;
        if (!settings.save(options_.data)) {
            qCWarning(lc_machine).noquote() << "Its name could not be written in" << q(shown);
        }
    }
    if (name.empty()) {
        name = platform::computer_name();
    }
    if (name.empty()) {
        name = "Signage machine";
    }
    link::SyncNode::Options node{.machines = *machines_};
    node.data = options_.data;
    node.listen = options_.listen;
    node.port = options_.port ? *options_.port : settings.port.value_or(link::k_usual_port);
    // On a network it stays on: elsewhere it may take another free port.
    node.any_port_when_taken = !options_.port.has_value();
    node.addresses = settings.addresses;
    node.publish_found_addresses = true;
    node.share_address = settings.share_address;
    node.discovery = options_.discovery && settings.discovery;
    node.discovery_options = options_.discovery_options;
    node.reach_options = options_.reach_options;
    node.signage = true;
    node.editions = options_.data / k_editions_dirname;
    node_ = std::make_unique<link::SyncNode>(
        sync::Identity{machine.machine_id(), name, library::load_computer_key(options_.data)}, node);
    if (!node_->listening()) {
        throw std::runtime_error("The signage machine cannot take connections: no port is free.");
    }
    connect(node_.get(), &link::SyncNode::changed, this, &Machine::changed);
    connect(node_.get(), &link::SyncNode::changed, this, &Machine::leave_if_removed);
    // Seen from the computers that send to it, too (``problem``).
    const auto say = [this] { node_->signage_status_changed(); };
    connect(&node_->link(), &link::Link::troubled, this, say);
    connect(&node_->link(), &link::Link::keeps_again, this, say);
    connect(&node_->link(), &link::Link::name_set, this, [this](const std::string& uid, const std::string& given) {
        if (held_ && held_->uid == uid) {
            rename(given);
        }
    });
    connect(node_.get(), &link::SyncNode::edition_arrived, this, &Machine::edition_arrived);
    connect(node_.get(), &link::SyncNode::stop_asked, this, &Machine::stop_asked);
    connect(node_.get(), &link::SyncNode::send_unreadable, this, [this](const std::string&, const signage::Send&) {
        set_problem("The program sent was made by another version of SeventhSlide, and this one cannot read it.");
    });
    connect(node_->editions(), &link::EditionsIn::failed, this,
            [this](const std::string& /*uid*/, const std::string& /*hash*/, const QString& why) {
                set_problem(why.toStdString());
            });
    // Told now and then as it comes, not with every part and file.
    progress_.setSingleShot(true);
    progress_.setInterval(k_progress_ms);
    connect(&progress_, &QTimer::timeout, this, [this] { node_->signage_status_changed(); });
    connect(node_->editions(), &link::EditionsIn::progressed, this, [this](const std::string&) {
        if (!progress_.isActive()) {
            progress_.start();
        }
    });
    play_again_.setSingleShot(true);
    play_again_.setInterval(k_play_again_ms);
    connect(&play_again_, &QTimer::timeout, this, &Machine::go_on);
    editions_pool_.setMaxThreadCount(1);
    hardware_pool_.setMaxThreadCount(1);

    if (options_.hardware) {
        hardware_ = options_.hardware();
        if (options_.devices) {
            hardware_.take_devices(options_.devices());
        }
    }
    connect(&hardware_look_, &QTimer::timeout, this, &Machine::refresh_hardware);
    hardware_look_.start(k_hardware_look_ms);

    hold_library();
    connect(&hold_again_, &QTimer::timeout, this, [this] {
        if (hold_library()) {
            go_on();
        }
    });
    hold_again_.start(options_.hold_again_ms);
    // Paired from a computer of a library on its network, while linked to none.
    pairing_ = std::make_unique<link::PairingHost>(
        node_->link(), [this] { return identity().computer; }, [this] { return !linked(); },
        [this](const std::string& invite, std::function<void(std::string)> done) {
            join(invite, [done = std::move(done)](const json& reply) {
                done(reply.value("ok", false) ? std::string() : reply.value("error", std::string("It could not join.")));
            });
        },
        options_.pairing);
    connect(pairing_.get(), &link::PairingHost::changed, this, [this] {
        // What it plays is over the code: it stops, and goes on after.
        if (!pairing_->code().isEmpty()) {
            cancel_preparing();
            stop_player();
        } else if (!shows_) {
            play_kept();
        }
        emit changed();
    });
    node_->link().shared().pairs = [this] { return !linked(); };
    follow_pairing();
    start_updates();
    node_->set_signage_status([this](const std::string& uid) { return signage_status(uid); });
    play_kept();
    go_on();
    leave_if_removed();  // while it was off
    if (options_.control) {
        control_ = std::make_unique<link::LocalControl>(
            [this](const json& request, std::function<void(json)> reply) { answer(request, reply); });
        control_->listen(link::local_control_name(options_.data, k_control_prefix));
    }
    qCInfo(lc_machine).noquote()
        << QStringLiteral("SeventhSlide %1 signage machine \"%2\" on port %3, %4, data in %5")
               .arg(QString::fromUtf8(seventhslide::version_string()), q(identity().computer))
               .arg(port())
               .arg(held_ ? QStringLiteral("linked to library %1").arg(q(held_->uid)) : QStringLiteral("linked to no library"))
               .arg(q(shown));
}

Machine::~Machine() = default;

std::string Machine::problem() const
{
    if (!unheld_.empty() || !problem_.empty()) {
        return unheld_.empty() ? problem_ : unheld_;
    }
    if (!held_) {
        return {};
    }
    const auto& uid = held_->uid;
    auto* lib = node_->library(uid);
    if (lib == nullptr) {
        return {};
    }
    if (lib->files().view()->members.lost()) {
        return "Part of the library's list of computers is missing on this machine. It keeps playing, but gets nothing "
               "new until that has come from another computer. If it doesn't come, link the machine again.";
    }
    if (!node_->link().failing(uid).empty()) {
        return "This machine couldn't save what the other computers sent. Make sure its disk isn't full. It keeps "
               "trying.";
    }
    return node_->shut_out(uid) != link::SyncNode::ShutOut::No
               ? "The other computers don't share the library with this machine: they haven't heard that it joined, or "
                 "it was removed. Connect every computer of the library. If that doesn't help, link the machine again."
               : std::string();
}

void Machine::set_problem(std::string why)
{
    if (problem_ == why) {
        return;
    }
    problem_ = std::move(why);
    node_->signage_status_changed();
    emit changed();
}

void Machine::play_kept()
{
    if (!held_ || !pairing_->code().isEmpty()) {
        return;
    }
    // Stopped since, or of a library left: as this computer was going off.
    const auto taken = node_->editions()->taken(held_->uid);
    auto was = Playing::from_json(read_json_file(options_.data / k_active_filename));
    // Not yet linked again, it may be noted as the new library's already (``join``).
    if (!was || (linked() && was->library != held_->uid) || (taken && taken->stop())) {
        forget_kept();
        return;
    }
    const auto index = link::EditionsIn::read_index(node_->editions()->folder(), was->edition);
    if (!index) {
        set_problem("What it played before cannot be read.");
        return;
    }
    play(std::move(*was), *index, [this](const std::string& why) {
        qCWarning(lc_machine).noquote() << "What it played before cannot play now:" << q(why);
        set_problem(problem_.empty() ? why : problem_);
    });
}

void Machine::forget_kept()
{
    util::remove_quietly(options_.data / k_active_filename);
}

void Machine::go_on()
{
    if (!held_) {
        return;
    }
    if (const auto* lib = node_->library(held_->uid)) {
        node_->editions()->resume(held_->uid, lib->media());
    }
}

void Machine::cancel_preparing()
{
    ++turn_;
    preparing_ = false;
}

void Machine::start_updates()
{
    auto options = options_.updates;
    options.kept = options_.data / k_updates_filename;
    options.busy = [this] {
        if (preparing_) {
            return true;
        }
        // Coming now: one with no computer to come from may wait for days.
        const auto coming = held_ ? node_->editions()->progress(held_->uid) : json();
        return coming.is_object() && coming.value("source", false);
    };
    updater_ = std::make_unique<MachineUpdater>(std::move(options));
    connect(updater_.get(), &MachineUpdater::changed, this, [this] {
        node_->signage_status_changed();
        emit changed();
    });
    // What is replaced under it may be what it draws with.
    connect(updater_.get(), &MachineUpdater::install_began, this, [this] {
        cancel_preparing();
        stop_player();
        emit changed();
    });
    connect(updater_.get(), &MachineUpdater::not_installed, this, [this] {
        play_kept();
        go_on();
    });
    connect(updater_.get(), &MachineUpdater::installed, this, &Machine::quit_asked);

    auto& link = node_->link();
    connect(&link, &link::Link::update_asked, this, [this](link::Peer* peer, const std::string& version) {
        if (editor_here(*peer)) {
            updater_->update_now(version);
        }
    });
    connect(&link, &link::Link::update_settings_set, this,
            [this](const std::string& uid, const update::UpdateSettings& settings) {
                if (held_ && held_->uid == uid) {
                    updater_->set_settings(settings);
                }
            });
    connect(&link, &link::Link::update_check_asked, this, [this](const std::string& uid) {
        if (held_ && held_->uid == uid) {
            updater_->check();
        }
    });
}

bool Machine::editor_here(const link::Peer& peer) const
{
    auto* lib = held_ ? node_->library(held_->uid) : nullptr;
    const auto& key = peer.key();
    if (lib == nullptr || !key || !node_->reach().close_by(peer)) {
        return false;
    }
    const auto list = lib->members();
    return list && std::ranges::any_of(list->on_list(*key), [](const sync::Member* m) { return sync::edits(m->role); });
}

bool Machine::linked() const
{
    return held_ && node_->not_held(held_->uid) != link::SyncNode::NotHeld::Earlier;
}

void Machine::follow_pairing()
{
    if (auto* discovery = node_->discovery()) {
        discovery->set_pairs(!linked());
    }
    if (pairing_) {
        pairing_->follow_waits();
    }
}

bool Machine::hold_library()
{
    using NotHeld = link::SyncNode::NotHeld;
    if (!held_ || node_->library(held_->uid) != nullptr
        || (!unheld_.empty() && node_->not_held(held_->uid) != NotHeld::Unreadable)) {
        return false;
    }
    const auto& uid = held_->uid;
    std::string why;
    if (node_->hold(uid, options_.data / library::k_libraries_dirname / uid) == nullptr) {
        const auto reason = node_->not_held(uid);
        why = reason == NotHeld::AnotherKey
                  ? "This machine's sync key is not the one it joined its library with. Put the key back and restart "
                    "it, or have it leave the library, and link it again."
              : reason == NotHeld::Unreadable
                  ? "This machine's folder for its library cannot all be read. Put it right, or have it leave the "
                    "library, and link it again."
              : reason == NotHeld::Earlier
                  ? "This machine was linked by an earlier SeventhSlide. It keeps playing, but gets nothing new until "
                    "it is linked again."
                  : "This machine has no place of its own in its library. Have it leave the library, and link it "
                    "again.";
    }
    if (why == unheld_) {
        return why.empty();
    }
    unheld_ = std::move(why);
    if (!unheld_.empty()) {
        qCWarning(lc_machine).noquote() << q(unheld_);
    }
    follow_pairing();
    emit changed();
    return unheld_.empty();
}

void Machine::join(const std::string& code, std::function<void(json)> done)
{
    sync::SignedInvite invite;
    try {
        invite = sync::read_invite(util::trim(code));
    } catch (const std::exception& ex) {
        done(link::failure(util::message_for_people(ex)));
        return;
    }
    const auto uid = invite.invite.library;
    if (!sync::is_library_uid(uid)) {
        done(link::failure("This invite is not for a library."));
        return;
    }
    if (sync::holds_library(invite.invite.role)) {
        done(link::failure("This invite is for a computer that edits or views the library: enter it in "
                           "SeventhSlide's Settings on that computer. A signage machine needs an invite made "
                           "with Invite a Signage Machine."));
        return;
    }
    if (sync::invite_expired(invite.invite)) {
        done(link::failure("This invite has expired. Ask for a new one."));
        return;
    }
    // One library at a time; one an earlier version shared gives way to it.
    if (held_ && (linked() || held_->uid == uid)) {
        done(link::failure(held_->uid == uid ? "This machine belongs to that library already."
                                             : "This machine shows the library \"" + held_->name
                                                   + "\". Leave it first, with seventhslide --signage leave, "
                                                     "to show another."));
        return;
    }
    // The library of the one before would go with its reply.
    if (joining_) {
        done(link::failure("This machine is joining a library already."));
        return;
    }
    if (node_->joined_before(invite.invite)) {
        done(link::failure(link::SyncNode::k_joined_before));
        return;
    }
    const auto root = options_.data / library::k_libraries_dirname / uid;
    std::error_code ec;
    const bool was_there = fs::exists(root, ec);
    // Under the machine id its invite gives it, as any computer joins.
    auto* lib = node_->hold_joining(invite.invite, root);
    if (lib == nullptr) {
        done(link::failure("This machine's id in the library could not be written in " + machines_->file().string() + "."));
        return;
    }
    joining_ = true;
    lib->run(
        [uid, code = util::trim(code)](sync::SyncStore& store, const sync::Identity& me) {
            sync::MemberLog(store, me, uid).join(sync::read_invite(code));
            return json{{"ok", true}, {"wrote", true}};
        },
        [this, uid, root, was_there, name = invite.invite.name, done = std::move(done)](json reply) {
            // On a turn of its own: on failure it lets go of the library whose
            // reply this is.
            QTimer::singleShot(0, this, [this, uid, root, was_there, name, done, reply = std::move(reply)]() mutable {
                joining_ = false;
                if (!reply.value("ok", false)) {
                    node_->forget(uid);
                    if (!was_there) {
                        std::error_code ignored;
                        fs::remove_all(root, ignored);
                    }
                    done(std::move(reply));
                    return;
                }
                if (held_) {
                    // What it plays goes on, as this library's: after a restart
                    // too, and noted first, so that one between the two notes
                    // finds it.
                    if (auto kept = Playing::from_json(read_json_file(options_.data / k_active_filename))) {
                        kept->library = uid;
                        (void)write_json_file(options_.data / k_active_filename, kept->to_json());
                    }
                    if (playing_) {
                        playing_->library = uid;
                    }
                    unheld_.clear();
                }
                const auto earlier = std::exchange(held_, HeldLibrary{uid, name});
                save_registry();
                if (earlier) {
                    (void)put_aside(earlier->uid);
                    if (preparing_) {
                        play_kept();  // what was being made ready was the earlier one's
                    }
                }
                follow_pairing();
                qCInfo(lc_machine).noquote() << "Joining library" << q(uid);
                node_->reach().check();
                reply["library"] = uid;
                emit changed();
                done(std::move(reply));
            });
        });
}

fs::path Machine::put_aside(const std::string& uid)
{
    node_->forget(uid);  // waits for its thread; its machine id there goes with it
    node_->editions()->forget(uid);
    const auto root = options_.data / library::k_libraries_dirname / uid;
    const auto left = options_.data / "left";
    const auto kept =
        left / (uid + "-" + QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss-zzz")).toStdString());
    std::error_code ec;
    fs::create_directories(left, ec);
    fs::rename(root, kept, ec);
    return ec ? root : kept;
}

json Machine::leave()
{
    if (!held_) {
        return link::failure("This machine belongs to no library.");
    }
    const auto uid = held_->uid;
    const bool still_listed = node_->library(uid) != nullptr && !removed();
    held_.reset();
    unheld_.clear();
    save_registry();
    follow_pairing();
    problem_.clear();
    // Its program plays no more, nor does what was being made ready of it.
    cancel_preparing();
    play_again_.stop();
    stop_player();
    playing_.reset();
    forget_kept();
    const auto kept = put_aside(uid);
    qCInfo(lc_machine).noquote() << "Left library" << q(uid) << ", its folder kept in" << q(kept.string());
    emit changed();
    return {{"ok", true}, {"library", uid}, {"still_listed", still_listed}};
}

void Machine::rename(const std::string& name)
{
    if (name == identity().computer) {
        return;
    }
    try {
        auto settings = link::SyncSettings::load(options_.data);
        settings.computer_name = name;
        if (!settings.save(options_.data)) {
            set_problem("Its new name could not be written in " + options_.data.string() + ".");
            return;
        }
    } catch (const std::runtime_error& ex) {
        qCWarning(lc_machine).noquote() << "Its name was not changed:" << ex.what();
        set_problem("Its name was not changed: " + util::message_for_people(ex));
        return;
    }
    node_->set_computer_name(name);
    node_->signage_status_changed();
    emit changed();
}

void Machine::refresh_hardware()
{
    if (!options_.hardware) {
        return;
    }
    auto here = options_.hardware();
    if (!options_.devices) {
        take_hardware(std::move(here));
        return;
    }
    // The devices listed off this thread: a listing may take a while, and
    // what plays goes on meanwhile.
    link::run_off_thread(
        this, hardware_pool_, [devices = options_.devices] { return devices(); },
        [this, here = std::move(here)](model::MachineHardware devices) mutable {
            here.take_devices(std::move(devices));
            take_hardware(std::move(here));
        });
}

void Machine::take_hardware(model::MachineHardware now)
{
    if (now == hardware_) {
        return;
    }
    hardware_ = std::move(now);
    node_->signage_status_changed();
    emit changed();
}

std::optional<json> Machine::signage_status(const std::string& uid) const
{
    if (!held_ || held_->uid != uid) {
        return std::nullopt;
    }
    json playing = nullptr;
    if (playing_ && playing_->library == uid) {
        playing = playing_->to_json();
        playing.erase("library");
    }
    return json{{"name", identity().computer},
                {"app", std::string(version_string())},
                {"hardware", hardware_.to_json()},
                {"cannot", options_.cannot},
                {"playing", std::move(playing)},
                {"fetching", node_->editions()->progress(uid)},
                {"problem", problem().empty() ? json(nullptr) : json(problem())},
                {"update", updater_->status()},
                {"update_settings", updater_->settings().to_json()}};
}

std::string Machine::member_name(const std::string& uid, const std::string& machine) const
{
    const auto* lib = node_->library(uid);
    if (const auto list = lib != nullptr ? lib->members() : std::nullopt) {
        if (const auto* m = list->find(machine); m != nullptr && !m->name.empty()) {
            return m->name;
        }
    }
    return machine;
}

bool Machine::removed() const
{
    const auto* lib = held_ ? node_->library(held_->uid) : nullptr;
    const auto list = lib != nullptr ? lib->members() : std::nullopt;
    return list && list->turned_away(lib->machine());
}

void Machine::leave_if_removed()
{
    if (!removed()) {
        return;
    }
    // On a turn of its own: leaving lets go of the library that says so.
    QTimer::singleShot(0, this, [this] {
        if (removed()) {
            qCInfo(lc_machine).noquote() << "Removed from library" << q(held_->uid);
            (void)leave();
        }
    });
}

void Machine::edition_arrived(const std::string& uid, const signage::Send& send, const signage::EditionIndex& index)
{
    if (!held_ || held_->uid != uid) {
        return;
    }
    Playing next{uid,          send.edition,       index.program,  {},          send.sender,
                 member_name(uid, send.sender), sync::now_utc(), send.uid, send.sent_at};
    // Sent again what it plays: it plays on, as the newer Send.
    if (playing_ && shows_ && playing_->edition == send.edition) {
        next.name = playing_->name;
        cancel_preparing();
        now_playing(std::move(next));
        return;
    }
    play(std::move(next), index, [this](const std::string& why) {
        set_problem(why);
        // Tried again later; what played before it plays meanwhile.
        play_again_.start();
        if (!shows_ && updater_->state() != MachineUpdater::State::installing) {
            play_kept();
        }
    });
}

void Machine::now_playing(Playing now)
{
    playing_ = std::move(now);
    // Done as its Send says once it is played again after a restart.
    if (write_json_file(options_.data / k_active_filename, playing_->to_json())) {
        node_->editions()->done(playing_->library, playing_->send);
    }
    problem_.clear();
    node_->signage_status_changed();
    emit changed();
}

void Machine::play(Playing next, const signage::EditionIndex& index, std::function<void(std::string)> failed)
{
    // The newest asked for wins: a Stop or Leave of its library, or another
    // edition, while this one is made ready takes its place, and this one
    // ends without a word.
    cancel_preparing();
    const auto turn = turn_;
    preparing_ = true;
    // Read before the call: which of its arguments is made first is the
    // compiler's choice, and the second takes ``next``.
    auto lay_out = [folder = node_->editions()->folder(), hash = next.edition, index] {
        return prepare(folder, hash, index);
    };
    link::run_off_thread(
        this, editions_pool_, std::move(lay_out),
        [this, turn, next = std::move(next), failed = std::move(failed)](Prepared prepared) mutable {
            if (turn != turn_) {
                return;
            }
            preparing_ = false;
            if (!prepared.error.empty()) {
                failed(prepared.error);
                if (prepared.lacking) {
                    go_on();
                }
                return;
            }
            // Not while it is replaced: kept, it is played by the version
            // that takes its place, or by this one when none does.
            if (options_.player != nullptr && updater_->state() != MachineUpdater::State::installing) {
                if (auto why = show(*prepared.content, prepared.media); !why.empty()) {
                    failed(why);
                    return;
                }
            }
            shows_ = true;
            next.name = prepared.content->program.name;
            qCInfo(lc_machine).noquote() << QStringLiteral("Playing \"%1\", sent by %2")
                                                .arg(q(next.name), q(next.from_name));
            now_playing(std::move(next));
        });
}

std::string Machine::show(const signage::EditionContent& content, const fs::path& media)
{
    try {
        return options_.player->play(content, media);
    } catch (const std::exception& ex) {
        stop_player();
        qCWarning(lc_machine).noquote() << "A program could not play:" << ex.what();
        return "The program could not play: " + util::message_for_people(ex);
    }
}

void Machine::stop_player()
{
    if (options_.player != nullptr) {
        options_.player->stop();
    }
    shows_ = false;
}

void Machine::stop_asked(const std::string& uid, const signage::Send& send)
{
    if (!held_ || held_->uid != uid) {
        return;
    }
    // What of the library is being made ready plays no more, nor is what
    // went wrong with what was sent before.
    cancel_preparing();
    play_again_.stop();
    stop_player();
    forget_kept();
    if (std::exchange(playing_, std::nullopt)) {
        qCInfo(lc_machine).noquote() << QStringLiteral("Stopped by %1").arg(q(member_name(uid, send.sender)));
    }
    problem_.clear();
    node_->signage_status_changed();
    emit changed();
}

json Machine::status() const
{
    json library = nullptr;
    if (held_) {
        json connected = json::array();
        const auto* lib = node_->library(held_->uid);
        if (const auto list = lib != nullptr ? lib->members() : std::nullopt) {
            for (const auto* peer : node_->link().peers()) {
                if (!peer->ready() || !peer->key() || !peer->libraries().contains(held_->uid)) {
                    continue;
                }
                if (const auto on = list->on_list(*peer->key()); !on.empty()) {
                    connected.push_back(on.front()->name.empty() ? on.front()->machine : on.front()->name);
                }
            }
        }
        library = {{"uid", held_->uid},
                   {"name", held_->name},
                   {"connected", connected}};
    }
    return {{"ok", true},
            {"name", identity().computer},
            {"app", std::string(version_string())},
            {"addresses", addresses()},
            {"library", std::move(library)},
            {"problem", problem()},
            {"update", updater_->status()}};
}

void Machine::answer(const json& request, const std::function<void(json)>& reply)
{
    const auto command = request.is_object() ? request.value("command", std::string()) : std::string();
    if (command == "status") {
        reply(status());
        return;
    }
    if (command == "join") {
        const auto code = request.find("code");
        if (code == request.end() || !code->is_string()) {
            reply(link::failure("Give the invite."));
            return;
        }
        join(code->get<std::string>(), reply);
        return;
    }
    if (command == "leave") {
        reply(leave());
        return;
    }
    if (command == "quit") {
        // Who asked waits for this process to be gone.
        reply({{"ok", true}, {"pid", QCoreApplication::applicationPid()}});
        emit quit_asked();
        return;
    }
    reply(link::failure("That is not a request this signage machine knows."));
}

void Machine::load_registry()
{
    constexpr std::string_view what = "The file that keeps which library this signage machine is linked to";
    const auto got = held_file_.read();
    if (got.state == library::StoreFileRead::State::Missing) {
        return;
    }
    const auto& doc = got.doc;
    const auto refused = [&](std::string_view found = {}) {
        return std::runtime_error(library::store_file_refusal(
            what, held_file_.path(), got, "the machine is linked to none, and must be linked again", found));
    };
    const auto format = doc.find("format");
    if (format != doc.end() && format->is_number_integer() && *format > k_registry_format) {
        throw std::runtime_error(library::store_file_refusal(what, held_file_.path(), *format));
    }
    const auto entry = doc.find("library");
    if (format == doc.end() || *format != k_registry_format || entry == doc.end()) {
        throw refused();
    }
    if (entry->is_null()) {
        return;
    }
    using seventhslide::json::str_or;
    if (!sync::is_library_uid(str_or(*entry, "uid"))) {
        throw refused("it names a library without its id");
    }
    held_ = HeldLibrary{str_or(*entry, "uid"), str_or(*entry, "name")};
}

void Machine::save_registry() const
{
    const json library = held_ ? json{{"uid", held_->uid}, {"name", held_->name}} : json(nullptr);
    if (!held_file_.write({{"format", k_registry_format}, {"library", library}})) {
        qCWarning(lc_machine).noquote() << "Could not write" << q(held_file_.path().string());
    }
}

json ask_machine(const fs::path& data, const json& request, int timeout_ms)
{
    try {
        return link::ask_local(link::local_control_name(data, k_control_prefix), request, timeout_ms);
    } catch (const link::NobodyListening&) {
        throw link::NobodyListening("No signage machine is running with the folder " + data.string()
                                    + ". Start it with: seventhslide --signage");
    } catch (const std::exception&) {
        throw std::runtime_error("The signage machine did not answer. Its log may say why.");
    }
}

}  // namespace seventhslide::machine
