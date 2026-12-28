#pragma once

// Computers syncing a library over the link on this computer's loopback
// address, for the link and server tests: each its library, store and link,
// the store failing as its plan says (fault_store.hpp). It syncs when a test says.

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/crypto/password_box.hpp>
#include <seventhslide/crypto/signing.hpp>
#include <seventhslide/db/database.hpp>
#include <seventhslide/db/schema.hpp>
#include <seventhslide/db/state_tables.hpp>
#include <seventhslide/db/sync_bookkeeping.hpp>
#include <seventhslide/library/machine_store.hpp>
#include <seventhslide/link/library_store.hpp>
#include <seventhslide/link/link.hpp>
#include <seventhslide/link/peer.hpp>
#include <seventhslide/link/sync_node.hpp>
#include <seventhslide/sync/identity.hpp>
#include <seventhslide/sync/library_media.hpp>
#include <seventhslide/sync/member_list.hpp>
#include <seventhslide/sync/now_utc.hpp>
#include <seventhslide/sync/sync_pass.hpp>
#include <seventhslide/sync/sync_store.hpp>

#include "fault_store.hpp"
#include "member_test_helpers.hpp"
#include "sync_test_helpers.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"

#include <QByteArray>
#include <QHostAddress>
#include <QtLogging>
#include <QSqlQuery>
#include <QString>
#include <QTcpServer>
#include <QThread>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::test::link_fixture {

using seventhslide::crypto::SigningKey;
using seventhslide::db::Database;
using seventhslide::link::Link;
using seventhslide::sync::FolderStore;
using seventhslide::sync::Identity;
using seventhslide::test::copy_member_entries;
using seventhslide::test::entries_of;
using seventhslide::test::entry_digest;
using seventhslide::test::entry_machines;
using seventhslide::test::entry_numbers;
using seventhslide::test::entry_text;
using seventhslide::test::keep_entry;
using seventhslide::test::set_entry_aside;
using seventhslide::test::machine_of;
using seventhslide::test::MemberLog;
using seventhslide::test::named;
using seventhslide::sync::Numbered;
using seventhslide::sync::Outcome;
using seventhslide::sync::Role;

inline constexpr const char* k_passphrase = "lilies of the field";
inline constexpr const char* k_expires = "2999-01-01T00:00:00Z";
inline constexpr auto k_quick = seventhslide::crypto::k_box_params_quick;

inline Database new_library()
{
    seventhslide::test::ensure_qt_application();
    Database db = Database::open_memory();
    seventhslide::db::ensure_schema(db);
    seventhslide::db::create_state_tables(db);
    return db;
}

/// Skip the test unless this computer can listen at ``address`` on its
/// loopback: Linux and Windows can at any of 127.0.0.0/8, macOS only at the
/// ones added to lo0 (the macOS CI job adds them).
inline void need_loopback(const std::string& address)
{
    QTcpServer probe;
    if (!probe.listen(QHostAddress(QString::fromStdString(address)))) {
        SKIP("Needs the loopback address " + address + " (on macOS: sudo ifconfig lo0 alias " + address + " up)");
    }
}

/// The start of a frame of the link's (frames.hpp) that says ``payload``
/// bytes follow; ``kind`` is 0 for a message and 1 for bytes.
inline QByteArray frame_head(std::int64_t payload, char kind = 0)
{
    const auto n = static_cast<std::uint32_t>(payload + 1);
    const char head[] = {static_cast<char>(n >> 24), static_cast<char>(n >> 16), static_cast<char>(n >> 8),
                         static_cast<char>(n), kind};
    return {head, sizeof head};
}

/// The ``n``th of many keys' fingerprints, none of them a real key's.
inline std::string made_up_fingerprint(unsigned n)
{
    char hex[65];
    std::snprintf(hex, sizeof hex, "%064x", n);
    return hex;
}

/// A computer: its library, store and link, listening on loopback. Its store
/// fails as ``faults`` says, a sync's calls and the link's alike; with no rule,
/// it is its folder's.
struct Computer {
    seventhslide::test::QtBootstrap qt;
    seventhslide::test::TempDir root;
    std::filesystem::path media{root.path / "media"};
    std::filesystem::path pieces{root.path / "pieces"};
    std::shared_ptr<seventhslide::test::FaultPlan> faults{std::make_shared<seventhslide::test::FaultPlan>()};
    /// Shared with the link, which holds it while it works on it.
    std::shared_ptr<seventhslide::test::FaultStore> shared_store{std::make_shared<seventhslide::test::FaultStore>(
        std::make_shared<FolderStore>(root.path / "sync"), faults)};
    seventhslide::test::FaultStore& store{*shared_store};
    Identity me;
    Database db;
    std::optional<seventhslide::sync::SyncPass> pass;
    /// What its last sync came to.
    Outcome last;
    Link link;
    std::string uid;
    std::vector<QString> closed;
    std::vector<QString> refused;
    /// What came that the list here did not let in yet (``Link::not_yet``).
    std::vector<QString> not_yet;
    /// What came and this computer could not keep (``Link::troubled``).
    std::vector<QString> troubles;
    /// The room the library's size limit leaves; -1 for no limit.
    std::int64_t room = -1;
    /// The library's size, as it tells a computer joining; 0 for none.
    std::int64_t size = 0;

    Computer(const std::string& machine, const std::string& name, const QHostAddress& listen_on = QHostAddress::LocalHost)
        : me(named(machine, name)), db(new_library()), link(me)
    {
        REQUIRE(link.listen(listen_on));
        QObject::connect(&link, &Link::peer_closed,
                         [this](seventhslide::link::Peer*, const QString& why) { closed.push_back(why); });
        QObject::connect(&link, &Link::refused, [this](const QString& why) { refused.push_back(why); });
        QObject::connect(&link, &Link::progress,
                         [this](const std::string&, const std::string& of, const std::map<std::string, std::int64_t>& applied) {
                             said[of] = {applied, seventhslide::sync::now_utc()};
                         });
        QObject::connect(&link, &Link::not_yet, [this](const QString& why) { not_yet.push_back(why); });
        QObject::connect(&link, &Link::troubled,
                         [this](const std::string&, const QString& why) { troubles.push_back(why); });
    }
    Computer(const Computer&) = delete;
    Computer& operator=(const Computer&) = delete;
    Computer(Computer&&) = delete;
    Computer& operator=(Computer&&) = delete;
    /// A held call let go first: the link waits for its threads.
    ~Computer() { faults->clear(); }

    /// Sync ``library`` over the link, which reads and writes its store
    /// through ``through`` when given, and reads its folder through ``files``
    /// when given (which must outlive the link).
    void share(const std::string& library, std::shared_ptr<seventhslide::sync::SyncStore> through = nullptr,
               seventhslide::link::LibraryStore* files = nullptr)
    {
        uid = library;
        pass.reset();
        seventhslide::link::SyncedLibrary shared{uid, me.machine, through ? std::move(through) : shared_store, media,
                                                 pieces, [this] { return missing(); },
                                                 [this] { return room; },
                                                 [this] { return last.held; },
                                                 [this] { return size; },
                                                 [this] { return last.waits; }};
        shared.files = files;
        link.add_library(std::move(shared));
    }
    const seventhslide::crypto::PublicKey& key() const { return me.key.public_key(); }
    quint16 port() const { return link.port(); }
    MemberLog members() { return {store, me, uid}; }
    /// This computer's own join entry, which it offers a library with.
    [[nodiscard]] std::string join_entry()
    {
        const auto read = seventhslide::sync::member_list(store, uid);
        REQUIRE(read.now() != nullptr);
        const auto own = seventhslide::sync::own_invite(*read.now(), me.machine);
        REQUIRE(own.has_value());
        reread();  // the link goes by the invite in it
        return own->entry;
    }
    seventhslide::sync::Members list() { return seventhslide::sync::read_members(store, uid); }

    /// It syncs, by what the computers connected said, and the link hears of what
    /// it wrote. It did not fail.
    Outcome sync() { return sync_after(200); }
    /// Likewise, and it writes a snapshot of what it holds, unless there is one.
    void snapshot() { REQUIRE(sync_after(1).snapshot); }
    /// Likewise, and what it joined has come.
    Outcome joins()
    {
        REQUIRE(sync().arrived);
        return last;
    }
    /// Run a sync that writes a snapshot after ``files`` change files; the link
    /// hears of nothing.
    Outcome run_pass(std::int64_t files)
    {
        if (!pass || files != snapshot_after) {
            snapshot_after = files;
            pass.emplace(db, store, uid, me,
                         seventhslide::sync::SyncWith{.media = media,
                                                      .pieces = seventhslide::sync::PieceHashes(pieces),
                                                      .snapshot_after = files,
                                                      .now_and_then = now_and_then});
        }
        auto heard = link.heard(uid).heard;
        heard.settled = true;
        heard.members = said;
        last = pass->run(heard);
        return last;
    }
    Outcome sync_after(std::int64_t files)
    {
        run_pass(files);
        INFO(last.problem);
        REQUIRE(last.problem.empty());
        changed();
        return last;
    }
    std::int64_t snapshot_after = 0;
    /// ``SyncWith::now_and_then``, for the pass its next sync makes.
    std::chrono::milliseconds now_and_then{std::chrono::hours(1)};
    /// What each member said its library holds, and when.
    std::map<std::string, seventhslide::sync::Progress> said;
    /// The media files its records own that are not on the disk.
    [[nodiscard]] std::vector<seventhslide::db::MediaDigest> missing()
    {
        const auto here = seventhslide::sync::media_here(db);
        return seventhslide::sync::missing_media(media, here, seventhslide::sync::media_use(db, media, here, 0));
    }
    /// What was written to ``library``'s folder behind the link (this
    /// computer's own library when none is given) is read, waiting on the
    /// library's worker (``LibraryStore::wait_for_writes``), and
    /// every connection told (``Link::library_changed``), as the library's
    /// own thread does after it writes. Nothing else happens meanwhile: what
    /// the connections sent waits for the test's next turn of the events. A
    /// library the link does not hold has nothing to read.
    void changed(const std::string& library = {})
    {
        const auto which = library.empty() ? uid : library;
        if (auto* files = link.files(which)) {
            files->refresh();
            files->wait_for_writes();
        }
        link.library_changed(which);
    }
    /// The link reads ``library``'s folder again (this computer's own when
    /// none is given) and tells no connection: what a test wrote or broke
    /// behind the link is in the view the link and its connections go by.
    void reread(const std::string& library = {})
    {
        auto* files = link.files(library.empty() ? uid : library);
        REQUIRE(files != nullptr);
        const auto read = std::make_shared<bool>(false);
        files->refresh(&link, [read] { *read = true; });
        REQUIRE(seventhslide::test::wait_until([&read] { return *read; }));
    }
    std::string text(const std::string& sql)
    {
        QSqlQuery q(db.handle());
        REQUIRE(q.exec(QString::fromStdString(sql)));
        REQUIRE(q.next());
        return q.value(0).toString().toStdString();
    }
    void put_file(const std::string& path, const std::string& bytes)
    {
        std::filesystem::create_directories((media / path).parent_path());
        std::ofstream(media / path, std::ios::binary) << bytes;
    }
    std::string file(const std::string& path)
    {
        std::ifstream in(media / path, std::ios::binary);
        // On Windows a file just put in place can refuse to open for a moment
        // ("permission denied", a sharing violation): a virus scanner reads
        // it once the handle that wrote it closes. Wait that out.
        for (int tries = 0; !in && tries < 40 && std::filesystem::exists(media / path); ++tries) {
            QThread::msleep(50);
            in.clear();
            in.open(media / path, std::ios::binary);
        }
        return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    }
    bool has_file(const std::string& path) { return std::filesystem::exists(media / path); }
};

using seventhslide::test::run_events_for;
using seventhslide::test::settle_while;

/// A time tests move on by hand: what a link's connections go by
/// (``PeerShared::clock``, ``use_for``), or a library's join wait
/// (``LibrarySync::Options::clock``, ``reader``). Read on any thread; each
/// read is counted (``reads``), so a test sees when the code looked.
class FakeClock {
public:
    /// From now on it goes as the steady clock does, plus what it was moved
    /// on by hand: the code's other clocks and this one keep together.
    void follow_real_time() { real_.store(true); }
    void advance(int ms) { moved_ += static_cast<std::int64_t>(ms) * 1'000'000; }
    [[nodiscard]] std::chrono::steady_clock::time_point now() const
    {
        reads_.fetch_add(1);
        const auto base = real_.load() ? std::chrono::steady_clock::now() : start_;
        return base + std::chrono::nanoseconds(moved_.load());
    }
    /// How many times it was read.
    [[nodiscard]] int reads() const { return reads_.load(); }
    /// The clock as an option takes it; this outlives what reads it.
    [[nodiscard]] std::function<std::chrono::steady_clock::time_point()> reader()
    {
        return [this] { return now(); };
    }
    /// ``on``'s connections go by this clock; it outlives them. It is moved on
    /// to the real time first: no earlier than what ``on`` noted by that.
    void use_for(Link& on)
    {
        link_ = &on;
        const std::chrono::nanoseconds behind = std::chrono::steady_clock::now() - now();
        moved_ += std::max<std::int64_t>(0, behind.count());
        on.shared().clock = reader();
    }
    /// Run the event loop until each connection ready now has looked twice
    /// more for what went unanswered (``Peer::sweeps``), or is gone: once at
    /// least since now, whole. Within ``ms``.
    bool looked(int ms = 20000)
    {
        std::map<const seventhslide::link::Peer*, std::uint64_t> before;
        for (const auto* peer : link_->peers()) {
            if (peer->ready()) {
                before.emplace(peer, peer->sweeps());
            }
        }
        return seventhslide::test::wait_until([&] {
            const auto now = link_->peers();
            return std::ranges::all_of(before, [&](const auto& looked_before) {
                const auto it = std::ranges::find(now, looked_before.first);
                return it == now.end() || (*it)->sweeps() >= looked_before.second + 2;
            });
        }, ms);
    }

private:
    const std::chrono::steady_clock::time_point start_ = std::chrono::steady_clock::now();
    std::atomic<std::int64_t> moved_ = 0;
    std::atomic<bool> real_ = false;
    mutable std::atomic<int> reads_ = 0;
    Link* link_ = nullptr;
};

/// ``settle_while`` any of ``computers``' links has anything on its way.
inline bool settle(std::initializer_list<Computer*> computers, int ms = seventhslide::test::scaled(20000))
{
    const std::vector<Computer*> all(computers);
    return settle_while(
        [&all] { return std::ranges::any_of(all, [](Computer* c) { return c->link.busy(); }); }, ms);
}

/// The warnings logged while it lives, from any thread. One at a time.
class LoggedWarnings {
public:
    LoggedWarnings()
    {
        lines().clear();
        previous() = qInstallMessageHandler(&take);
    }
    ~LoggedWarnings() { qInstallMessageHandler(previous()); }
    LoggedWarnings(const LoggedWarnings&) = delete;
    LoggedWarnings& operator=(const LoggedWarnings&) = delete;

    /// How many hold every one of ``parts``.
    [[nodiscard]] std::size_t count(std::initializer_list<std::string_view> parts) const
    {
        const std::lock_guard lock(mutex());
        return static_cast<std::size_t>(std::ranges::count_if(lines(), [&](const std::string& line) {
            return std::ranges::all_of(parts, [&](std::string_view p) { return line.find(p) != std::string::npos; });
        }));
    }
    [[nodiscard]] std::string all() const
    {
        const std::lock_guard lock(mutex());
        std::string out;
        for (const auto& line : lines()) {
            out += line + "\n";
        }
        return out;
    }

private:
    static void take(QtMsgType type, const QMessageLogContext& context, const QString& text)
    {
        if (type == QtWarningMsg) {
            const std::lock_guard lock(mutex());
            lines().push_back(text.toStdString());
        }
        if (previous() != nullptr) {
            previous()(type, context, text);
        }
    }
    static std::vector<std::string>& lines()
    {
        static std::vector<std::string> l;
        return l;
    }
    static std::mutex& mutex()
    {
        static std::mutex m;
        return m;
    }
    static QtMessageHandler& previous()
    {
        static QtMessageHandler h = nullptr;
        return h;
    }
};

/// Whether every fetch of ``c``'s has ended, whoever owned it: no connection
/// or link holds anything in its fetch table.
inline bool fetches_nothing(Computer& c)
{
    return c.link.shared().fetches.empty();
}

/// Why ``c``'s connections closed, for a failing test to say.
inline std::string why(const Computer& c)
{
    std::string out;
    for (const auto& w : c.closed) {
        out += (out.empty() ? "" : " | ") + w.toStdString();
    }
    return out;
}

/// The options of a node of its own, its data in ``data``: on loopback at any
/// port when it has the ``network``, finding no one by itself, its key boxes
/// quick to open. ``machines`` outlives the node.
inline seventhslide::link::SyncNode::Options node_options(seventhslide::library::MachineStore& machines,
                                                          const std::filesystem::path& data, bool network = false)
{
    seventhslide::link::SyncNode::Options options{.machines = machines};
    options.data = data;
    options.network = network;
    options.listen = QHostAddress::LocalHost;
    options.port = 0;
    options.discovery = false;
    options.library.box_params = k_quick;
    return options;
}

/// A library put online on ``church``: founded, shared, its first file sent.
/// ``files``, pictures and videos by media path with their bytes, are in it
/// too, or in place of its own of that path.
inline MemberLog::Founded put_online(Computer& church, const std::map<std::string, std::string>& files = {})
{
    seventhslide::test::fill_library(church.db);
    std::map<std::string, std::string> all{
        {"images/ab12.png", "lilies"}, {"videos/cd34.mp4", "welcome"}, {"audio/ef56.mp3", "prelude"}};
    for (const auto& [path, bytes] : files) {
        if (all.insert_or_assign(path, bytes).second) {
            const std::string table = path.starts_with("videos/") ? "video_files" : "image_files";
            const auto name = path.substr(path.find('/') + 1);
            church.db.exec("INSERT INTO " + table + " (filename, display_name) VALUES ('" + name + "', '" + name
                           + "')");
        }
    }
    for (const auto& [path, bytes] : all) {
        church.put_file(path, bytes);
    }
    church.share(seventhslide::db::library_uid(church.db));
    auto founded = church.members().found(k_passphrase, k_quick);
    REQUIRE(church.sync().files_sent > 0);
    return founded;
}

/// An invite naming ``church``, at no address: the computer joining waits to
/// be reached (``Reach::set_invite_addresses``).
inline std::string invite_to_reach(Computer& church, const seventhslide::crypto::SigningKey& admin)
{
    auto code = church.members().invite(Role::Viewer, k_expires, admin, {},
                                        seventhslide::sync::ComputerAddress{church.me.machine, church.key(), {}});
    church.reread();
    return code;
}

/// ``joiner`` joins ``uid`` through the computer at ``port``, on an invite.
inline void join_through(Computer& joiner, const std::string& uid, const std::string& code,
                  const seventhslide::crypto::PublicKey& key, quint16 port)
{
    joiner.share(uid);
    joiner.members().join(seventhslide::sync::read_invite(code));
    joiner.link.connect_to("127.0.0.1", port, key, {{uid, joiner.join_entry()}});
}

/// ``joiner`` joins ``church``'s library through it, on an invite of its own.
inline void join_library(Computer& joiner, Computer& church, const MemberLog::Founded& founded,
                         Role role = Role::Editor)
{
    const auto code = church.members().invite(role, k_expires, founded.admin);
    church.reread();
    join_through(joiner, church.uid, code, church.key(), church.port());
}

/// ``work`` done with ``library``'s store, on its thread.
inline void work_in(seventhslide::link::LibrarySync& library,
                    std::function<void(seventhslide::sync::SyncStore&, const Identity&)> work)
{
    bool done = false;
    library.run(
        [work = std::move(work)](seventhslide::sync::SyncStore& store, const Identity& who) {
            work(store, who);
            return nlohmann::json{{"ok", true}, {"wrote", true}};
        },
        [&done](const nlohmann::json& reply) { done = reply.value("ok", false); });
    REQUIRE(wait_until([&done] { return done; }));
}

}  // namespace seventhslide::test::link_fixture
