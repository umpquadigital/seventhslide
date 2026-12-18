#include "seventhslide/server/server.hpp"

#include "seventhslide/json/read.hpp"
#include "seventhslide/library/computer_key.hpp"
#include "seventhslide/library/library.hpp"
#include "seventhslide/library/machine_store.hpp"
#include "seventhslide/link/admin.hpp"
#include "seventhslide/link/off_thread.hpp"
#include "seventhslide/link/sync_settings.hpp"
#include "seventhslide/link/tls.hpp"
#include "seventhslide/platform/computer_name.hpp"
#include "seventhslide/server/control.hpp"
#include "seventhslide/server/data_folder.hpp"
#include "seventhslide/server/settings_edit.hpp"
#include "seventhslide/sync/member_list.hpp"
#include "seventhslide/sync/now_utc.hpp"
#include "seventhslide/sync/sync_store.hpp"
#include "seventhslide/util/error_text.hpp"
#include "seventhslide/version.hpp"

#include <QCoreApplication>
#include <QLoggingCategory>
#include <QSqlDatabase>
#include <QSslSocket>
#include <QTimer>

#include <algorithm>
#include <stdexcept>
#include <system_error>

namespace seventhslide::server {
namespace {

Q_LOGGING_CATEGORY(lc_server, "seventhslide.server", QtInfoMsg)

using nlohmann::json;
namespace fs = std::filesystem;

constexpr int k_registry_format = 1;
/// The libraries it holds.
constexpr std::string_view k_held_filename = "held.json";
/// Where a library apart from the others is copied as it was (``take_apart``).
constexpr std::string_view k_apart_dirname = "apart";
/// How many such copies of each library are kept.
constexpr std::size_t k_apart_copies = 3;

/// The copies of library ``uid`` in ``folder``, oldest first, the newest
/// ``k_apart_copies`` of them: older ones go. One being made, or cut short
/// (``.copying``), is no copy, and is left be: a stale one goes just before
/// the next copy is made, on the library's thread (``Server::take_apart``).
std::vector<std::string> keep_copies(const fs::path& folder, const std::string& uid)
{
    std::vector<fs::path> copies;
    std::error_code ec;
    for (auto it = fs::directory_iterator(folder, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
        const auto& path = it->path();
        if (path.filename().string().starts_with(uid + "-") && path.extension() != ".copying") {
            copies.push_back(path);
        }
    }
    // Named by when, which sorts as it reads.
    std::ranges::sort(copies);
    while (copies.size() > k_apart_copies) {
        std::error_code ignored;
        fs::remove_all(copies.front(), ignored);
        copies.erase(copies.begin());
    }
    std::vector<std::string> out;
    for (const auto& copy : copies) {
        out.push_back(copy.string());
    }
    return out;
}

QString q(const std::string& s)
{
    return QString::fromStdString(s);
}

/// Why addresses typed for another computer will not do, in words; empty when they will.
std::string addresses_problem(const link::AddressesFor& read)
{
    if (!read.not_an_address.empty()) {
        return "\"" + read.not_an_address + "\" is not an address.";
    }
    if (!read.its_own.empty()) {
        return "\"" + read.its_own + "\" is one it gave itself, so it is reached there anyway.";
    }
    if (read.too_many) {
        return "A computer is given " + std::to_string(sync::k_most_addresses) + " addresses at most.";
    }
    return {};
}

/// The start of a key's fingerprint, in fours, for people to compare.
std::string short_fingerprint(const crypto::PublicKey& key)
{
    const auto fp = key.fingerprint();
    std::string out;
    for (std::size_t i = 0; i < 16; i += 4) {
        out += (out.empty() ? "" : " ") + fp.substr(i, 4);
    }
    return out;
}

}  // namespace

LibraryChoice choose_library(const std::vector<std::string>& uids, std::string_view text)
{
    if (text.empty()) {
        return {{}, "Name the library."};
    }
    std::vector<std::string> matches;
    for (const auto& uid : uids) {
        if (uid == text) {
            return {uid, {}};
        }
        if (uid.starts_with(text)) {
            matches.push_back(uid);
        }
    }
    if (matches.size() == 1) {
        return {matches.front(), {}};
    }
    if (matches.empty()) {
        return {{}, "This server holds no library \"" + std::string(text) + "\". Status lists them."};
    }
    return {{}, "More than one library starts \"" + std::string(text) + "\". Give more of it."};
}

std::string lacking_for_server(bool sqlite, bool tls, const std::vector<std::string>& plugin_folders)
{
    if (sqlite && tls) {
        return {};
    }
    std::string folders;
    for (const auto& folder : plugin_folders) {
        folders += (folders.empty() ? "" : ", ") + folder;
    }
    return std::string("This SeventhSlide cannot run as a server: Qt has ")
           + (sqlite ? "no TLS (the tls plugin, and OpenSSL)"
              : tls  ? "no SQLite driver (the sqldrivers plugin)"
                     : "no SQLite driver (the sqldrivers plugin) and no TLS (the tls plugin, and OpenSSL)")
           + ". It looked for plugins in: " + (folders.empty() ? "nowhere" : folders) + ".";
}

Server::Server(ServerOptions options, QObject* parent)
    : QObject(parent), options_(std::move(options)),
      held_file_(options_.data / k_held_filename),
      started_(QDateTime::currentDateTimeUtc())
{
    std::vector<std::string> plugin_folders;
    for (const auto& folder : QCoreApplication::libraryPaths()) {
        plugin_folders.push_back(folder.toStdString());
    }
    if (const auto lacking = lacking_for_server(QSqlDatabase::isDriverAvailable(QStringLiteral("QSQLITE")),
                                                link::use_openssl_tls() && QSslSocket::supportsSsl(),
                                                plugin_folders);
        !lacking.empty()) {
        throw std::runtime_error(lacking);
    }
    const auto shown = options_.data.string();
    prepare_data_folder(options_.data);
    if (!hold_data_folder(lock_, options_.data)) {
        throw std::runtime_error("Another SeventhSlide server is running with the data folder " + shown + ".");
    }

    machines_ = std::make_unique<library::MachineStore>(options_.data);
    machines_->load();
    if (machines_->machine_id().empty()) {
        throw std::runtime_error(machines_->load_error());
    }
    load_registry();
    // The same settings as a window's Sync page; a flag overrides one for this
    // run, and is not written back.
    const auto settings = link::SyncSettings::load(options_.data);
    auto name = !options_.name.empty() ? options_.name : settings.computer_name;
    if (name.empty()) {
        name = platform::computer_name();
    }
    if (name.empty()) {
        name = "SeventhSlide server";
    }
    const auto wanted_port = options_.port ? *options_.port : settings.port.value_or(link::k_usual_port);
    link::SyncNode::Options node{.machines = *machines_};
    node.data = options_.data;
    node.listen = options_.listen;
    node.port = wanted_port;
    node.addresses = !options_.addresses.empty() ? options_.addresses : settings.addresses;
    // Its addresses stay: on the list, the others reach it there, and every
    // invite names it. With none given, those it has here.
    node.publish_found_addresses = true;
    node.sync_automatically = settings.sync_automatically;
    node.upload_cap_kbit = settings.upload_cap_kbit;
    node.share_address = settings.share_address;
    node.discovery = options_.discovery && settings.discovery;
    node.discovery_options = options_.discovery_options;
    node.reach_options = options_.reach_options;
    node.syncs_at_once = options_.syncs_at_once;
    node.library.box_params = options_.box_params;
    node.auto_send = options_.auto_send;
    node.sync_now_quiet_ms = options_.sync_now_quiet_ms;
    node_ = std::make_unique<link::SyncNode>(
        sync::Identity{machines_->machine_id(), name, library::load_computer_key(options_.data)}, node);
    if (!node_->listening()) {
        throw std::runtime_error("The server cannot listen on port " + std::to_string(wanted_port)
                                 + ". Another program may be using it: choose another with "
                                   "--port.");
    }
    if (const auto bad = node_->unusable_addresses(); !bad.empty()) {
        throw std::runtime_error("\"" + bad.front() + "\" is not an address computers can reach: give "
                                 "--address as a name or number, with :port after it if "
                                 "the router forwards another port.");
    }
    connect(node_.get(), &link::SyncNode::apart, this, [this](const std::string& uid) { take_apart(uid); });
    hold_libraries();
    for (const auto& [uid, since] : held_) {
        look_at_copies(uid);
    }
    connect(&hold_again_, &QTimer::timeout, this, &Server::hold_libraries);
    hold_again_.start(options_.hold_again_ms);
    if (options_.control) {
        control_ = std::make_unique<Control>(*this);
        control_->listen(options_.data);
    }
    qCInfo(lc_server).noquote()
        << QStringLiteral("SeventhSlide %1 server \"%2\" (key %3) listening on port %4, holding %5 "
                          "library(ies), data in %6")
               .arg(QString::fromUtf8(seventhslide::version_string()), q(identity().computer),
                    q(short_fingerprint(identity().key.public_key())))
               .arg(port())
               .arg(held_.size())
               .arg(q(shown));
}

Server::~Server() = default;

std::vector<std::string> Server::addresses() const
{
    auto out = node_->addresses();
    if (out.empty()) {
        out.push_back("127.0.0.1:" + std::to_string(port()));
    }
    return out;
}

void Server::join(const std::string& code, std::function<void(json)> done)
{
    sync::SignedInvite invite;
    try {
        invite = sync::read_invite(code);
    } catch (const std::exception& ex) {
        done({{"ok", false}, {"error", util::message_for_people(ex)}});
        return;
    }
    const auto uid = invite.invite.library;
    if (!sync::is_library_uid(uid)) {
        done({{"ok", false}, {"error", "This invite is not for a library."}});
        return;
    }
    if (!sync::holds_library(invite.invite.role)) {
        done({{"ok", false},
              {"error", "This invite is for a signage machine. Enter it on that machine, which joins the "
                        "library to play its programs."}});
        return;
    }
    if (held_.contains(uid)) {
        done({{"ok", false}, {"error", "This server holds that library already."}});
        return;
    }
    const auto root = options_.data / library::k_libraries_dirname / uid;
    std::error_code ec;
    const bool was_there = fs::exists(root, ec);
    auto* lib = node_->hold_new(uid, root);
    if (lib == nullptr) {
        done({{"ok", false},
              {"error", "The server's id in the library could not be written in " + machines_->file().string() + "."}});
        return;
    }
    held_[uid] = sync::now_utc();
    save_registry();
    lib->run(
        [uid, code](sync::SyncStore& store, const sync::Identity& me) {
            sync::MemberLog(store, me, uid).join(sync::read_invite(code));
            return json{{"ok", true}, {"wrote", true}};
        },
        [this, uid, root, was_there, done = std::move(done)](json reply) {
            // On a turn of its own: on failure it lets go of the library whose
            // reply this is.
            QTimer::singleShot(0, this, [this, uid, root, was_there, done, reply = std::move(reply)]() mutable {
                if (!reply.value("ok", false)) {
                    node_->forget(uid);
                    held_.erase(uid);
                    save_registry();
                    if (!was_there) {
                        std::error_code ignored;
                        fs::remove_all(root, ignored);
                    }
                    done(std::move(reply));
                    return;
                }
                qCInfo(lc_server).noquote() << "Joining library" << q(uid);
                reply["library"] = uid;
                if (!node_->sync_automatically()) {
                    node_->sync_now();
                }
                reach().check();
                done(std::move(reply));
            });
        });
}

void Server::sync_now()
{
    node_->sync_now();
}

std::vector<std::string> Server::library_uids() const
{
    std::vector<std::string> out;
    for (const auto& [uid, since] : held_) {
        out.push_back(uid);
    }
    return out;
}

link::LibrarySync* Server::library(const std::string& uid) const
{
    return node_->library(uid);
}

void Server::admin(const std::string& uid, json request, std::function<void(json)> done)
{
    auto* lib = library(uid);
    if (lib == nullptr) {
        done({{"ok", false}, {"error", not_synced(uid)}});
        return;
    }
    const auto action = request.value("action", std::string());
    std::vector<std::string> joining_at;
    if (action == "invite") {
        // The computer joining may find no other, or may be reached out to
        // from here.
        request["from"] = {{"addresses", addresses()}};
        if (const auto it = request.find("joining_at"); it != request.end()) {
            if (!it->is_array() || !std::ranges::all_of(*it, [](const json& a) { return a.is_string(); })) {
                done({{"ok", false}, {"error", "Where the computer joining is: a list of addresses."}});
                return;
            }
            const auto read = link::read_addresses_for(it->get<std::vector<std::string>>());
            if (const auto problem = addresses_problem(read); !problem.empty()) {
                done({{"ok", false}, {"error", problem}});
                return;
            }
            joining_at = read.addresses;
        }
    }
    lib->admin(std::move(request), [this, uid, action, joining_at, done = std::move(done)](json reply) {
        if (reply.value("ok", false) && !joining_at.empty()) {
            reach().set_invite_addresses(uid, reply.value("invite_id", std::string()),
                                         reply.value("expires", std::string()), joining_at);
        }
        if (reply.value("ok", false)) {
            qCInfo(lc_server).noquote()
                << QStringLiteral("Admin work on library %1: %2").arg(q(uid.substr(0, 8)), q(action));
        } else {
            qCInfo(lc_server).noquote()
                << QStringLiteral("Admin work on library %1: %2, not done: %3")
                       .arg(q(uid.substr(0, 8)), q(action), q(reply.value("error", std::string())));
        }
        done(std::move(reply));
    });
}

json Server::reach_at(const std::string& uid, const std::string& who,
                      const std::optional<std::vector<std::string>>& addresses)
{
    auto* lib = library(uid);
    if (lib == nullptr) {
        return {{"ok", false}, {"error", not_synced(uid)}};
    }
    // Whom to reach: by the list as last read.
    const auto view = lib->files().view();
    const auto& members = view->members;
    const auto& list = members.known();
    const auto found = link::find_computer(list, who);
    if (found.member == nullptr && !members.unreadable().empty()) {
        return {{"ok", false}, {"error", members.unreadable()}};
    }
    if (found.member == nullptr) {
        if (who.empty() || found.ambiguous) {
            return {{"ok", false}, {"error", found.error}};
        }
        // Not a computer: an invite waiting for one, then.
        const auto invite = link::find_invite(list, who);
        if (!invite.invite) {
            return {{"ok", false},
                    {"error", invite.ambiguous ? invite.error
                                               : "Neither a computer nor an invite waiting in this library goes by \""
                                                     + who + "\". Status lists them."}};
        }
        if (addresses) {
            if (sync::invite_expired(*invite.invite)) {
                return {{"ok", false}, {"error", "That invite has run out."}};
            }
            const auto read = link::read_addresses_for(*addresses);
            if (const auto problem = addresses_problem(read); !problem.empty()) {
                return {{"ok", false}, {"error", problem}};
            }
            reach().set_invite_addresses(uid, invite.invite->id, invite.invite->expires, read.addresses);
        }
        return {{"ok", true},
                {"invite", invite.invite->id},
                {"addresses", reach().invite_addresses(uid, invite.invite->id)}};
    }
    if (found.member->machine == lib->machine()) {
        return {{"ok", false}, {"error", "That is this server. Give it where it is with --address."}};
    }
    const auto fingerprint = found.member->key.fingerprint();
    if (addresses) {
        const auto read = link::read_addresses_for(*addresses, found.member->addresses);
        if (const auto problem = addresses_problem(read); !problem.empty()) {
            return {{"ok", false}, {"error", problem}};
        }
        reach().set_typed_addresses(fingerprint, read.addresses);
    }
    return {{"ok", true}, {"name", found.member->name}, {"addresses", node_->typed_addresses(*found.member)}};
}

json Server::leave(const std::string& uid)
{
    auto* lib = library(uid);
    if (lib == nullptr && !unheld_.contains(uid)) {
        return {{"ok", false}, {"error", "This server holds no library " + uid + "."}};
    }
    const auto root = options_.data / library::k_libraries_dirname / uid;
    // Not synced, it wrote no leave; it is listed still if its key is.
    bool still_listed = false;
    // A list that cannot be read is as far as can be told: listed still.
    if (lib != nullptr) {
        const auto view = lib->files().view();
        const auto& read = view->members;
        const auto* self = read.now() != nullptr ? read.now()->find(lib->machine()) : nullptr;
        still_listed = read.now() == nullptr || (self != nullptr && !self->removed);
    } else {
        try {
            sync::FolderStore store(library::sync_root(root));
            const auto read = sync::member_list(store, uid);
            still_listed = read.now() == nullptr || !read.now()->on_list(identity().key.public_key()).empty();
        } catch (const std::exception&) {
            still_listed = true;  // as far as can be told
        }
    }
    node_->forget(uid);  // waits for its thread
    held_.erase(uid);
    unheld_.erase(uid);
    save_registry();

    const auto left = options_.data / "left";
    auto kept = left / (uid + "-" + QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss")).toStdString());
    std::error_code ec;
    fs::create_directories(left, ec);
    fs::rename(root, kept, ec);
    if (ec) {
        kept = root;  // not held, whatever is in it: no longer in held.json
    }
    qCInfo(lc_server).noquote()
        << QStringLiteral("Left library %1; its copy is in %2").arg(q(uid), q(kept.string()));
    return {{"ok", true}, {"kept_at", kept.string()}, {"still_listed", still_listed}};
}

void Server::take_apart(const std::string& uid)
{
    auto& tried = apart_tries_[uid];
    if (node_->refreshing(uid) || (tried.next.isValid() && QDateTime::currentDateTimeUtc() < tried.next)) {
        return;
    }
    // Copied once while it is apart: a try again takes it without another.
    std::optional<fs::path> to;
    if (auto* lib = library(uid); lib != nullptr && !tried.copied) {
        // What a copy cut short left goes first, on the library's thread,
        // where the copy is made next.
        lib->run(
            [folder = options_.data / k_apart_dirname, uid](sync::SyncStore&, const sync::Identity&) {
                std::error_code ec;
                std::vector<fs::path> left;
                for (auto it = fs::directory_iterator(folder, ec); !ec && it != fs::directory_iterator();
                     it.increment(ec)) {
                    if (it->path().filename().string().starts_with(uid + "-") && it->path().extension() == ".copying") {
                        left.push_back(it->path());
                    }
                }
                for (const auto& path : left) {
                    std::error_code ignored;
                    fs::remove_all(path, ignored);
                }
                return json{{"ok", true}};
            },
            [](const json&) {});
        const auto when = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss")).toStdString();
        to = options_.data / k_apart_dirname / (uid + "-" + when);
        qCWarning(lc_server).noquote()
            << QStringLiteral("This server and the others were apart too long to combine their changes in library "
                              "%1. It is copied as it is here to %2, and goes on as the others have it.")
                   .arg(q(uid), q(to->string()));
    }
    node_->refresh(uid, to, [this, uid](const link::SyncNode::Refreshed& out) {
        look_at_copies(uid);
        if (out.held_again && out.problem.empty()) {
            apart_tries_.erase(uid);
            return;
        }
        // Tried again after a while, longer each time.
        auto& again = apart_tries_[uid];
        again.copied = again.copied || out.copied;
        again.problem = out.problem;
        const auto wait = std::min<qint64>(options_.apart_retry_ms << std::min(again.failures, 6),
                                           60LL * 60 * 1000);
        ++again.failures;
        again.next = QDateTime::currentDateTimeUtc().addMSecs(wait);
        QTimer::singleShot(std::chrono::milliseconds(wait), this, [this, uid] {
            if (auto* lib = library(uid)) {
                lib->sync_now();
            }
        });
    });
}

void Server::look_at_copies(const std::string& uid)
{
    // Only the latest look is kept: one that ends after a later one says
    // nothing new.
    const auto look = ++copies_looked_[uid];
    link::run_off_thread(
        this, files_, [folder = options_.data / k_apart_dirname, uid] { return keep_copies(folder, uid); },
        [this, uid, look](std::vector<std::string> copies) {
            if (copies_looked_[uid] == look) {
                apart_copies_[uid] = std::move(copies);
            }
        });
}

bool Server::busy() const
{
    return node_->busy();
}

std::string Server::unheld_problem(const std::string& uid) const
{
    const auto reason = node_->not_held(uid);
    const std::string why =
        reason == link::SyncNode::NotHeld::AnotherKey
            ? "this server's sync key is not the one it joined this library with, so it does not sync it. Put the "
              "key back and start the server again, or let it go"
        : reason == link::SyncNode::NotHeld::Unreadable
            ? "this library's folder cannot all be read here, so it is not synced until it can be. Put it "
              "right, or let it go"
            : "this server has no place of its own in this library, so it does not sync it. Let it go";
    return why + " (seventhslide --server leave " + uid.substr(0, 8) + "), then join it again by a new invite.";
}

std::string Server::not_synced(const std::string& uid) const
{
    return unheld_.contains(uid) ? "Library " + uid.substr(0, 8) + ": " + unheld_problem(uid)
                                 : "This server holds no library " + uid + ".";
}

json Server::status() const
{
    std::error_code ec;
    const auto space = fs::space(options_.data, ec);
    const auto& me = identity();
    json addresses = json::array();
    for (const auto& a : this->addresses()) {
        addresses.push_back(a);
    }
    auto out = node_->status();
    for (const auto& uid : unheld_) {
        out["libraries"].push_back(
            {{"uid", uid},
             {"founded", false},
             {"standing", "not_synced"},
             {"joined", false},
             {"problem", unheld_problem(uid)},
             {"computers", json::array()},
             {"invites", json::array()},
             {"change_files", 0},
             {"media_bytes", 0}});
    }
    for (auto& lib : out["libraries"]) {
        const auto uid = lib.value("uid", std::string());
        const auto copies = apart_copies_.find(uid);
        lib["apart_copies"] = copies != apart_copies_.end() ? json(copies->second) : json::array();
        if (const auto tried = apart_tries_.find(uid); tried != apart_tries_.end()) {
            lib["apart_copied"] = tried->second.copied;
            if (!tried->second.problem.empty()) {
                lib["apart_problem"] = tried->second.problem;
            }
        }
    }
    out["ok"] = true;
    out["server"] = {{"name", me.computer},
                     {"fingerprint", short_fingerprint(me.key.public_key())},
                     {"version", seventhslide::version_string()},
                     {"port", port()},
                     {"addresses", std::move(addresses)},
                     {"data", options_.data.string()},
                     {"started", started_.toString(Qt::ISODate).toStdString()},
                     {"sync_automatically", node_->sync_automatically()},
                     {"disk_free", ec ? std::int64_t{-1} : static_cast<std::int64_t>(space.available)},
                     {"disk_total", ec ? std::int64_t{-1} : static_cast<std::int64_t>(space.capacity)}};
    return out;
}

json Server::settings() const
try {
    const auto saved = link::SyncSettings::load(options_.data);
    const bool discovering = node_->discovery() != nullptr;
    json flags = json::array();
    json after_restart = json::array();
    if (!options_.name.empty()) {
        flags.push_back("computer_name");
    }
    if (!options_.addresses.empty()) {
        flags.push_back("addresses");
    }
    if (options_.port) {
        flags.push_back("port");
    } else if (saved.port.value_or(link::k_usual_port) != port()) {
        after_restart.push_back("port");
    }
    if (!options_.discovery) {
        flags.push_back("discovery");
    } else if (saved.discovery != discovering) {
        after_restart.push_back("discovery");
    }
    json now_addresses = json::array();
    for (const auto& a : addresses()) {
        now_addresses.push_back(a);
    }
    return {{"ok", true},
            {"running", true},
            {"settings", settings_json(saved)},
            {"now",
             {{"computer_name", identity().computer},
              {"addresses", std::move(now_addresses)},
              {"port", port()},
              {"discovery", discovering},
              {"sync_automatically", node_->sync_automatically()},
              {"upload_cap_kbit", node_->upload_cap()},
              {"share_address", node_->share_address()}}},
            {"flags", std::move(flags)},
            {"after_restart", std::move(after_restart)}};
} catch (const std::runtime_error& ex) {
    qCWarning(lc_server).noquote() << "The settings could not be read:" << ex.what();
    return {{"ok", false}, {"error", util::message_for_people(ex)}};
}

json Server::set_settings(const json& changes)
try {
    auto saved = link::SyncSettings::load(options_.data);
    if (auto why = apply_settings_changes(saved, changes); !why.empty()) {
        return {{"ok", false}, {"error", std::move(why)}};
    }
    if (!saved.save(options_.data)) {
        return {{"ok", false}, {"error", "This computer's settings could not be saved."}};
    }
    if (changes.contains("computer_name") && options_.name.empty()) {
        node_->set_computer_name(saved.computer_name);
    }
    if (changes.contains("addresses") && options_.addresses.empty()) {
        node_->set_addresses(saved.addresses);
    }
    if (changes.contains("sync_automatically")) {
        node_->set_sync_automatically(saved.sync_automatically);
    }
    if (changes.contains("upload_cap_kbit")) {
        node_->set_upload_cap(saved.upload_cap_kbit);
    }
    if (changes.contains("share_address")) {
        node_->set_share_address(saved.share_address);
    }
    qCInfo(lc_server).noquote() << "Settings changed:" << q(changes.dump());
    return settings();
} catch (const std::runtime_error& ex) {
    qCWarning(lc_server).noquote() << "The settings could not be changed:" << ex.what();
    return {{"ok", false}, {"error", util::message_for_people(ex)}};
}

void Server::hold_libraries()
{
    for (const auto& [uid, since] : held_) {
        const bool tried = unheld_.contains(uid);
        if (library(uid) != nullptr || (tried && node_->not_held(uid) != link::SyncNode::NotHeld::Unreadable)) {
            continue;
        }
        if (node_->hold(uid, options_.data / library::k_libraries_dirname / uid) == nullptr) {
            unheld_.insert(uid);
        } else if (unheld_.erase(uid) > 0) {
            qCInfo(lc_server).noquote() << "Library" << q(uid) << "can be read again, and is synced";
        }
    }
}

void Server::load_registry()
{
    constexpr std::string_view what = "The file that lists the libraries this server holds";
    const auto got = held_file_.read();
    if (got.state == library::StoreFileRead::State::Missing) {
        return;
    }
    const auto& doc = got.doc;
    const auto refused = [&](std::string_view found = {}) {
        return std::runtime_error(library::store_file_refusal(
            what, held_file_.path(), got, "the server holds none, and must be invited to each again", found));
    };
    const auto format = doc.find("format");
    if (format != doc.end() && format->is_number_integer() && *format > k_registry_format) {
        throw std::runtime_error(library::store_file_refusal(what, held_file_.path(), *format));
    }
    const auto libraries = doc.find("libraries");
    if (format == doc.end() || *format != k_registry_format || libraries == doc.end() || !libraries->is_array()) {
        throw refused();
    }
    // Every library or none: one dropped would be lost at the next save.
    for (const auto& entry : *libraries) {
        const auto uid = seventhslide::json::str_or(entry, "uid");
        if (!sync::is_library_uid(uid)) {
            throw refused("it lists a library without its id");
        }
        held_[uid] = seventhslide::json::str_or(entry, "since");
    }
}

void Server::save_registry() const
{
    json libraries = json::array();
    for (const auto& [uid, since] : held_) {
        libraries.push_back({{"uid", uid}, {"since", since}});
    }
    if (!held_file_.write({{"format", k_registry_format}, {"libraries", std::move(libraries)}})) {
        qCWarning(lc_server).noquote() << "Could not write" << q(held_file_.path().string());
    }
}

}  // namespace seventhslide::server
