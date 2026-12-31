// The link (link.hpp): SeventhSlides syncing a library over TLS, here between
// computers on this computer's loopback address.
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <seventhslide/crypto/password_box.hpp>
#include <seventhslide/crypto/sha256.hpp>
#include <seventhslide/crypto/signing.hpp>
#include <seventhslide/db/database.hpp>
#include <seventhslide/db/schema.hpp>
#include <seventhslide/db/sync_records.hpp>
#include <seventhslide/link/frames.hpp>
#include <seventhslide/link/link.hpp>
#include <seventhslide/link/media_in.hpp>
#include <seventhslide/link/outbox.hpp>
#include <seventhslide/link/peer_shared.hpp>
#include <seventhslide/link/put.hpp>
#include <seventhslide/link/sync_node.hpp>
#include <seventhslide/link/tls.hpp>
#include <seventhslide/signage/edition.hpp>
#include <seventhslide/signage/send.hpp>
#include <seventhslide/signage/program.hpp>
#include <seventhslide/sync/file_bytes.hpp>
#include <seventhslide/sync/identity.hpp>
#include <seventhslide/sync/media_pieces.hpp>
#include <seventhslide/sync/member_list.hpp>
#include <seventhslide/sync/shared_log.hpp>
#include <seventhslide/sync/signed_file.hpp>
#include <seventhslide/sync/snapshot_file.hpp>
#include <seventhslide/sync/snapshot_state.hpp>
#include <seventhslide/sync/sync_store.hpp>
#include <seventhslide/util/read_file.hpp>
#include <seventhslide/version.hpp>

#include "../src/link/peer_internal.hpp"
#include "held_thread_helpers.hpp"
#include "link_test_helpers.hpp"
#include "store_file_helpers.hpp"
#include "sync_test_helpers.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QHostAddress>
#include <QLoggingCategory>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QSqlQuery>
#include <QSslConfiguration>
#include <QSslSocket>
#include <QString>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>

#if !defined(_WIN32)
#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#endif

#include <atomic>
#include <filesystem>
#include <functional>
#include <future>
#include <optional>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <iterator>
#include <limits>
#include <map>
#include <ranges>
#include <set>
#include <stdexcept>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using Catch::Matchers::ContainsSubstring;
using seventhslide::crypto::SigningKey;
using seventhslide::db::Database;
using seventhslide::link::Link;
using seventhslide::sync::FolderStore;
using seventhslide::sync::Identity;
using seventhslide::sync::Numbered;
using seventhslide::sync::Role;
using seventhslide::sync::k_media_piece_bytes;
using seventhslide::sync::count_of;
using seventhslide::test::Fault;
using seventhslide::test::FaultStore;
using seventhslide::test::HeldThread;
using seventhslide::test::StoreOp;
using seventhslide::test::wait_until;

namespace {

using namespace seventhslide::test::link_fixture;

/// What the index of ``name`` in ``c``'s store says.
seventhslide::sync::SnapshotLabel label_of(Computer& c, const seventhslide::sync::SnapshotName& name)
{
    const auto list = c.list();
    const auto* writer = list.find(name.machine);
    REQUIRE(writer != nullptr);
    return seventhslide::sync::read_snapshot_index(c.uid, name, writer->key, c.store.read_snapshot(name));
}

/// Snapshot ``name`` in ``c``'s store, its parts put together: a throw when one is
/// not there or not sound.
seventhslide::sync::ReplicatedState read_whole(Computer& c, const seventhslide::sync::SnapshotName& name)
{
    return seventhslide::sync::read_snapshot_state(
        label_of(c, name), [&](const seventhslide::sync::SnapshotPartRef& part) { return c.store.read_part(part.sha256); });
}

/// A snapshot as a ``have`` names it: written by ``machine``, of ``files`` files,
/// all its own.
nlohmann::json one_holding(const std::string& machine, std::int64_t files)
{
    return nlohmann::json::array({machine, nlohmann::json{{machine, files}}});
}

/// A computer that speaks the protocol by hand: whatever a test makes it
/// say, as one bent on mischief could.
struct RawPeer {
    Identity me;
    QSslSocket socket;
    seventhslide::link::FrameReader reader;
    std::vector<nlohmann::json> got;
    std::vector<QByteArray> bytes;
    /// The member list entries it says it has when asked for their names (``has_entries``).
    std::vector<std::string> entries;
    /// How many of them it names in one answer.
    std::size_t named_at_once = 10000;

    explicit RawPeer(const std::string& name) : me(named(name))
    {
        socket.setSslConfiguration(seventhslide::link::tls_configuration(me));
        QObject::connect(&socket, &QSslSocket::sslErrors, [](const QList<QSslError>&) {});
    }

    /// Connect, running the event loop meanwhile: the computer at the other
    /// end answers from this same thread. False once it is turned away.
    bool connect_to(quint16 port)
    {
        socket.connectToHostEncrypted("127.0.0.1", port);
        QElapsedTimer timer;
        timer.start();
        while (!socket.isEncrypted() && socket.state() != QAbstractSocket::UnconnectedState
               && timer.elapsed() < seventhslide::test::scaled(5000)) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        }
        return socket.isEncrypted();
    }
    void send(const nlohmann::json& message) { socket.write(seventhslide::link::encode_message(message)); }
    /// ``text`` as a message, written out by hand: what no JSON library here
    /// would write.
    void send_text(const std::string& text)
    {
        socket.write(frame_head(static_cast<std::int64_t>(text.size())) + QByteArray::fromStdString(text));
    }
    void send_bytes(const QByteArray& b) { socket.write(seventhslide::link::encode_bytes(b)); }
    /// Say it has the member list entries named ``digests`` of ``library``, in this order,
    /// the last one naming all before it; and that again when asked for their names.
    void has_entries(const std::string& library, std::vector<std::string> digests)
    {
        entries = std::move(digests);
        const auto ends = entries.empty() ? std::vector<std::string>() : std::vector{entries.back()};
        send({{"type", "have"}, {"library", library}, {"ends", ends}});
    }
    /// Ask for the member list entries named ``digests``.
    void want_entries(const std::string& library, const std::vector<std::string>& digests)
    {
        send({{"type", "want"}, {"library", library}, {"members", digests}});
    }
    /// Send the entry ``text``, as the one it is.
    void send_entry(const std::string& library, const std::string& text)
    {
        send_entry(library, seventhslide::sync::entry_name(text).digest, text);
    }
    void send_entry(const std::string& library, const std::string& digest, const std::string& text)
    {
        send({{"type", "member"}, {"library", library}, {"digest", digest}, {"text", text}});
    }
    /// The join entry the invite ``code`` makes for this computer, written by
    /// hand: an expired invite's too.
    [[nodiscard]] std::string join_entry(const std::string& library, const std::string& code,
                                         const std::string& machine = {}) const
    {
        const auto as = machine.empty() ? me.machine : machine;
        const auto invite = seventhslide::test::made_for(as, seventhslide::sync::read_invite(code));
        const nlohmann::json computer{{"machine", as}, {"key", me.key.public_key().base64()}, {"name", me.computer}};
        return seventhslide::sync::seal_entry({{"format", seventhslide::sync::k_member_format},
                                               {"library", library},
                                               {"machine", as},
                                               {"sequence", 1},
                                               {"seen", invite.invite.seen},
                                               {"time", "2026-01-01T00:00:00Z"},
                                               {"kind", "join"},
                                               {"computer", computer},
                                               {"invite", invite.sealed}},
                                              {{seventhslide::sync::k_signed_as_computer, &me.key},
                                               {seventhslide::sync::k_signed_as_invite, &*invite.secret}});
    }
    /// ``app``: the SeventhSlide version it says it runs; none for one that
    /// says none, as before protocol 13.
    void hello(const std::string& library, const std::string& invite = {}, nlohmann::json name = "Raw",
               int version = seventhslide::link::k_protocol_version, const std::string& app = {})
    {
        nlohmann::json offered{{"library", library}};
        if (!invite.empty()) {
            offered["join"] = join_entry(library, invite);
        }
        nlohmann::json hello{{"type", "hello"},
                             {"version", version},
                             {"machine", me.machine},
                             {"name", std::move(name)},
                             {"libraries", nlohmann::json::array({offered})}};
        if (!app.empty()) {
            hello["app"] = app;
        }
        send(hello);
    }
    /// Run everything for ``ms``, reading what arrives.
    void run(std::initializer_list<Computer*> computers, int ms = 400)
    {
        seventhslide::test::run_events_for(ms);
        read();
        (void)computers;
    }
    /// Run everything until a ``type`` message has come, for up to ``ms``;
    /// whether it came.
    bool run_until(const std::string& type, int ms = seventhslide::test::scaled(5000))
    {
        return seventhslide::test::wait_until(
            [&] {
                read();
                return first(type) != nullptr;
            },
            ms);
    }
    /// Run everything until the other end has closed the connection, for up
    /// to ``ms``, reading what came before it; whether it did.
    bool run_until_closed(int ms = seventhslide::test::scaled(5000))
    {
        return seventhslide::test::wait_until(
            [&] {
                read();
                return !connected();
            },
            ms);
    }
    /// Take in what has arrived.
    void read()
    {
        reader.feed(socket.readAll());
        while (auto frame = reader.next()) {
            if (frame->bytes) {
                bytes.push_back(frame->payload);
            } else {
                got.push_back(nlohmann::json::parse(frame->payload.toStdString()));
                if (const auto& m = got.back(); m.value("type", "") == "want_entries") {
                    const auto after = std::ranges::find(entries, m.value("after", ""));
                    const auto from = after == entries.end() ? entries.begin() : std::next(after);
                    const auto to = std::ranges::next(from, static_cast<std::ptrdiff_t>(named_at_once), entries.end());
                    send({{"type", "entries"},
                          {"library", m.at("library")},
                          {"entries", std::vector<std::string>(from, to)},
                          {"more", to != entries.end()}});
                }
            }
        }
    }
    [[nodiscard]] bool connected() const { return socket.state() == QAbstractSocket::ConnectedState; }
    [[nodiscard]] const nlohmann::json* first(const std::string& type) const
    {
        for (const auto& m : got) {
            if (m.value("type", "") == type) {
                return &m;
            }
        }
        return nullptr;
    }
};

/// Run everything, ``raw`` reading what comes, until ``done``, for up to
/// ``ms``: whether it came to be.
template <class Done>
bool run_until(RawPeer& raw, Done&& done, int ms = seventhslide::test::scaled(20000))
{
    return wait_until(
        [&] {
            raw.read();
            return done();
        },
        ms);
}

/// What names ``church``'s first entry, which every connection may ask for: what comes
/// back for it comes after the answers to all that was sent before.
std::string founding_of(Computer& church) { return entry_digest(church.store, "church", 1); }

/// The name ``of`` gives its computer, which rests on its join entry ``join``.
std::string name_after(const RawPeer& of, const std::string& library, const std::string& join, const std::string& name)
{
    return seventhslide::sync::seal_entry({{"format", seventhslide::sync::k_member_format},
                                           {"library", library},
                                           {"machine", of.me.machine},
                                           {"sequence", 2},
                                           {"seen", {seventhslide::sync::entry_name(join).digest}},
                                           {"time", "2026-01-01T00:00:00Z"},
                                           {"kind", "name"},
                                           {"name", name}},
                                          {{seventhslide::sync::k_signed_as_computer, &of.me.key}});
}

/// ``entry`` with one letter of a signature another, which what names it says nothing of.
std::string with_a_signature_misread(std::string entry)
{
    const std::string_view field = "\"signature\":\"";
    const auto at = entry.find(field);
    REQUIRE(at != std::string::npos);
    auto& c = entry.at(at + field.size() + 5);
    c = c == 'A' ? 'B' : 'A';
    return entry;
}

/// ``raw`` is let in to ``church``'s library by a new invite for ``role``,
/// which is returned; its join entry is not sent.
std::string admit(RawPeer& raw, Computer& church, const MemberLog::Founded& founded, Role role = Role::Editor)
{
    REQUIRE(raw.connect_to(church.port()));
    auto code = church.members().invite(role, k_expires, founded.admin);
    raw.hello(church.uid, code);
    REQUIRE(raw.run_until("have"));
    return code;
}

/// A video of ``size`` bytes, no two megabytes alike.
std::string big_video(std::size_t size)
{
    std::string video;
    video.reserve(size + 32);
    for (int i = 0; video.size() < size; ++i) {
        video += "frame " + std::to_string(i) + '\n';
    }
    video.resize(size);
    return video;
}

/// ``server`` invited to ``church``'s library as a viewer given the locked
/// admin key, saying where it is, and holding all of it.
void pair_server(Computer& church, Computer& server, const MemberLog::Founded& founded)
{
    join_library(server, church, founded, Role::Viewer);
    REQUIRE(settle({&church, &server}));
    church.members().set_key_holder(machine_of("server"), true, founded.admin);
    church.changed();
    REQUIRE(settle({&church, &server}));
    server.members().set_addresses({"127.0.0.1:" + std::to_string(server.port())});
    server.changed(church.uid);
    REQUIRE(settle({&church, &server}));
}

}  // namespace

TEST_CASE("A computer joining is told the library's size by the computers it joins through, and told again "
          "when it changes",
          "[link]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    const auto founded = put_online(church);
    CHECK(laptop.link.library_size(church.uid) == 0);
    church.size = 5000;
    join_library(laptop, church, founded);
    REQUIRE(seventhslide::test::wait_until([&] { return laptop.link.library_size(church.uid) == 5000; }));
    // The church says nothing of the laptop's size, which has none to say.
    CHECK(church.link.library_size(church.uid) == 0);

    church.size = 7000;
    church.link.library_changed(church.uid);
    REQUIRE(seventhslide::test::wait_until([&] { return laptop.link.library_size(church.uid) == 7000; }));
}

TEST_CASE("A computer joins a library over the link, and the two stay in step", "[link]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    const auto founded = put_online(church);
    join_library(laptop, church, founded);
    REQUIRE(settle({&church, &laptop}));
    INFO("church closed: " << why(church) << "; laptop closed: " << why(laptop));
    REQUIRE(church.link.peers().size() == 1);
    REQUIRE(laptop.link.peers().size() == 1);
    CHECK(church.link.peers().front()->machine() == machine_of("laptop"));
    CHECK(laptop.link.peers().front()->name() == "Church PC");
    CHECK(laptop.refused.empty());
    CHECK(church.refused.empty());

    // The laptop has the church's member list (its founding, and the invite
    // said), admin key, change file and media; the church has the laptop's
    // join entry.
    CHECK(entry_numbers(laptop.store, "church") == std::vector<std::int64_t>{1, 2});
    CHECK(laptop.store.admin_keys().size() == 1);
    CHECK(laptop.store.sequences(Numbered::Changes, "church") == std::vector<std::int64_t>{1});
    CHECK(laptop.file("images/ab12.png") == "lilies");
    CHECK(laptop.file("videos/cd34.mp4") == "welcome");
    CHECK(laptop.file("audio/ef56.mp3") == "prelude");
    REQUIRE(church.list().find(machine_of("laptop")) != nullptr);
    CHECK(church.list().find(machine_of("laptop"))->role == Role::Editor);

    CHECK(laptop.joins().files_applied == 1);
    seventhslide::test::check_same_records(laptop.db, church.db);

    // A change on the laptop reaches the church at once, and one back.
    laptop.db.exec("UPDATE songs SET key = 'A' WHERE title = 'Amazing Grace'");
    REQUIRE(laptop.sync().sent.size() == 1);
    REQUIRE(settle({&church, &laptop}));
    CHECK(church.sync().files_applied == 1);
    CHECK(church.text("SELECT key FROM songs WHERE title = 'Amazing Grace'") == "A");
    church.db.exec("UPDATE services SET name = 'Divine Service'");
    church.sync();
    REQUIRE(settle({&church, &laptop}));
    CHECK(laptop.sync().files_applied == 1);
    CHECK(laptop.text("SELECT name FROM services") == "Divine Service");
    seventhslide::test::check_same_records(laptop.db, church.db);
}

TEST_CASE("A computer says what it has applied, and old files let go of are not fetched again",
          "[link][housekeeping]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    // Each of its syncs lets go of what it can.
    church.now_and_then = std::chrono::milliseconds(0);
    const auto founded = put_online(church);
    join_library(laptop, church, founded);
    REQUIRE(settle({&church, &laptop}));
    laptop.joins();
    laptop.sync();
    church.db.exec("UPDATE songs SET key = 'A' WHERE title = 'Amazing Grace'");
    church.sync();
    REQUIRE(settle({&church, &laptop}));
    CHECK(laptop.sync().files_applied == 1);
    REQUIRE(settle({&church, &laptop}));
    REQUIRE(church.said.contains(machine_of("laptop")));
    CHECK(church.said.at(machine_of("laptop")).applied == seventhslide::sync::FileCounts{{"church", 2}});

    // The church lets its old files go, by what the laptop said.
    REQUIRE_FALSE(church.store.sequences(Numbered::Changes, "church").empty());
    church.snapshot();
    REQUIRE(church.store.sequences(Numbered::Changes, "church").empty());
    // The laptop still has them, and says so: they are not fetched back.
    laptop.changed(church.uid);
    church.changed();
    REQUIRE(settle({&church, &laptop}));
    CHECK(church.store.sequences(Numbered::Changes, "church").empty());
    CHECK(church.refused.empty());
    // The snapshot reached the laptop.
    CHECK(laptop.store.snapshots() == church.store.snapshots());

    // A computer joining later, through the church alone, joins from the
    // snapshot, and gets the edits made since: none of those let go of is
    // asked for.
    church.db.exec("UPDATE songs SET key = 'D' WHERE title = 'Amazing Grace'");
    REQUIRE(church.sync().sent.size() == 1);
    Computer office{"office", "Office"};
    join_library(office, church, founded);
    REQUIRE(settle({&church, &office}));
    CHECK(office.store.sequences(Numbered::Changes, "church") == church.store.sequences(Numbered::Changes, "church"));
    office.joins();
    office.sync();
    CHECK(office.text("SELECT key FROM songs WHERE title = 'Amazing Grace'") == "D");
}

TEST_CASE("A computer connected lacks an edit made here until it says it has it, or has applied it",
          "[link][housekeeping]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    const auto founded = put_online(church);
    join_library(laptop, church, founded);
    REQUIRE(settle({&church, &laptop}));
    laptop.joins();
    laptop.sync();
    REQUIRE(settle({&church, &laptop}));
    REQUIRE(laptop.link.peers().size() == 1);
    auto* church_there = laptop.link.peers().front();
    CHECK_FALSE(church_there->lacks_own(church.uid));
    CHECK_FALSE(laptop.link.others_lack_own());

    // The church hears of the laptop's edit, and fetches it, only once it
    // reads again.
    bool held = true;
    church.link.shared().hold_reading = [&held] { return held; };
    const auto release = qScopeGuard([&] {
        held = false;
        church.link.shared().hold_reading = nullptr;
    });
    laptop.db.exec("UPDATE songs SET key = 'A' WHERE title = 'Amazing Grace'");
    REQUIRE(laptop.sync().sent.size() == 1);
    REQUIRE(settle({&laptop}));
    CHECK(church_there->lacks_own(church.uid));
    CHECK(laptop.link.others_lack_own());

    // Paused there, it fetches nothing: not waited for.
    church.link.set_paused(true);
    REQUIRE(seventhslide::test::wait_until([&] { return church_there->paused_there(); }));
    CHECK_FALSE(church_there->lacks_own(church.uid));
    church.link.set_paused(false);
    REQUIRE(seventhslide::test::wait_until([&] { return !church_there->paused_there(); }));
    CHECK(church_there->lacks_own(church.uid));

    held = false;
    REQUIRE(settle({&church, &laptop}));
    CHECK(church.store.sequences(Numbered::Changes, machine_of("laptop")) == std::vector<std::int64_t>{1});
    CHECK_FALSE(church_there->lacks_own(church.uid));

    // So with a member list entry of its own: a new name.
    held = true;
    laptop.members().rename("Laptop in the hall");
    laptop.changed(church.uid);
    REQUIRE(settle({&laptop}));
    CHECK(church_there->lacks_own(church.uid));
    held = false;
    REQUIRE(settle({&church, &laptop}));
    CHECK(church.list().find(machine_of("laptop"))->name == "Laptop in the hall");
    CHECK_FALSE(church_there->lacks_own(church.uid));

    // Applied there and let go of as old, it is not among what the church
    // has, but among what it applied.
    CHECK(church.sync().files_applied == 1);
    church.store.drop_changes_through(machine_of("laptop"), 1);
    REQUIRE(church.store.sequences(Numbered::Changes, machine_of("laptop")).empty());
    church.changed();
    REQUIRE(settle({&church, &laptop}));
    CHECK(church_there->their_last(church.uid, Numbered::Changes, machine_of("laptop")) == 0);
    CHECK_FALSE(church_there->lacks_own(church.uid));
    CHECK_FALSE(laptop.link.others_lack_own());
}

TEST_CASE("A computer on the list under two machine ids is a member under either", "[link]")
{
    Computer church{"church", "Church PC"};
    std::set<std::string> said_for;
    QObject::connect(&church.link, &Link::progress,
                     [&](const std::string&, const std::string& machine, const std::map<std::string, std::int64_t>&) {
                         said_for.insert(machine);
                     });
    const auto founded = put_online(church);
    const auto made_first = church.members().invite(Role::Editor, k_expires, founded.admin);
    Computer laptop{"laptop", "Laptop"};
    join_library(laptop, church, founded, Role::Viewer);
    REQUIRE(settle({&church, &laptop}));
    // It joins again under another id, as an editor, by an invite that had
    // not seen it join: both stay.
    MemberLog(church.store, named("laptop-2", "Laptop"), church.uid)
        .join(seventhslide::sync::read_invite(made_first));
    REQUIRE(church.list().on_list(laptop.key()).size() == 2);
    church.changed();
    REQUIRE(settle({&church, &laptop}));

    SECTION("what it says it applied is kept for both")
    {
        laptop.joins();
        laptop.sync();
        REQUIRE(settle({&church, &laptop}));
        CHECK(said_for.contains(machine_of("laptop")));
        CHECK(said_for.contains(machine_of("laptop-2")));
    }
    SECTION("it lacks what this computer made until off the list under both")
    {
        REQUIRE(church.link.peers().size() == 1);
        auto* laptop_there = church.link.peers().front();
        laptop.link.shared().hold_reading = [] { return true; };
        const auto release = qScopeGuard([&] { laptop.link.shared().hold_reading = nullptr; });
        church.members().set_size_limit(7, founded.admin);
        church.changed();
        REQUIRE(settle({&church}));
        CHECK(laptop_there->lacks_own(church.uid));
        church.members().remove(machine_of("laptop"), founded.admin);
        church.reread();
        CHECK(laptop_there->lacks_own(church.uid));
        church.members().remove(machine_of("laptop-2"), founded.admin);
        church.reread();
        CHECK_FALSE(laptop_there->lacks_own(church.uid));
    }
    SECTION("it is sent the locked admin key, as its editor id may hold it")
    {
        laptop.link.peers().front()->close("the day ends");
        REQUIRE(settle({&church, &laptop}));
        RawPeer raw("laptop");
        REQUIRE(raw.connect_to(church.port()));
        raw.hello(church.uid);
        REQUIRE(raw.run_until("have"));
        raw.send({{"type", "want"},
                  {"library", church.uid},
                  {"admin_keys", {founded.admin.public_key().fingerprint()}}});
        CHECK(raw.run_until("admin_key"));
    }
}

TEST_CASE("Two computers join at once through the same computer, and all three stay in step",
          "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    Computer office{"office", "Office"};
    const auto founded = put_online(church);
    const auto laptop_code = church.members().invite(Role::Editor, k_expires, founded.admin);
    const auto office_code = church.members().invite(Role::Viewer, k_expires, founded.admin);
    join_through(laptop, church.uid, laptop_code, church.key(), church.port());
    join_through(office, church.uid, office_code, church.key(), church.port());
    REQUIRE(settle({&church, &laptop, &office}));
    INFO("church: " << why(church) << "; laptop: " << why(laptop) << "; office: " << why(office));
    laptop.joins();
    office.joins();
    laptop.sync();
    office.sync();
    REQUIRE(settle({&church, &laptop, &office}));

    for (auto* c : {&church, &laptop, &office}) {
        INFO(c->me.machine);
        const auto list = c->list();
        REQUIRE(list.find(machine_of("laptop")) != nullptr);
        REQUIRE(list.find(machine_of("office")) != nullptr);
        CHECK(list.find(machine_of("laptop"))->role == Role::Editor);
        CHECK(list.find(machine_of("office"))->role == Role::Viewer);
        CHECK(list.refused.empty());
    }
    // An edit on the laptop reaches the office, through the church.
    laptop.db.exec("UPDATE songs SET key = 'B' WHERE title = 'Amazing Grace'");
    laptop.sync();
    REQUIRE(settle({&church, &laptop, &office}));
    church.sync();
    REQUIRE(settle({&church, &laptop, &office}));
    office.sync();
    CHECK(office.text("SELECT key FROM songs WHERE title = 'Amazing Grace'") == "B");
    seventhslide::test::check_same_records(office.db, laptop.db);
}

TEST_CASE("A server passes the library between computers that never meet", "[link]")
{
    Computer church{"church", "Church PC"};
    Computer server{"server", "Church server"};
    Computer laptop{"laptop", "Laptop"};
    const auto founded = put_online(church);

    // Invited as a viewer given the locked admin key, it says where it is.
    pair_server(church, server, founded);
    INFO("church closed: " << why(church) << "; server closed: " << why(server));
    REQUIRE(server.store.sequences(Numbered::Changes, "church") == std::vector<std::int64_t>{1});
    CHECK(server.store.admin_keys().size() == 1);
    CHECK(server.file("images/ab12.png") == "lilies");
    REQUIRE(server.list().find(machine_of("server")) != nullptr);
    CHECK(server.list().find(machine_of("server"))->role == Role::Viewer);
    CHECK(server.list().find(machine_of("server"))->holds_admin_key);

    // The laptop joins through the server, which the invite names.
    const auto code = church.members().invite(Role::Editor, k_expires, founded.admin);
    const auto invite = seventhslide::sync::read_invite(code);
    REQUIRE(invite.invite.through.size() == 1);
    CHECK(invite.invite.through[0].key == server.key());
    join_through(laptop, church.uid, code, server.key(), server.port());
    REQUIRE(settle({&church, &server, &laptop}));
    CHECK(laptop.store.sequences(Numbered::Changes, "church") == std::vector<std::int64_t>{1});
    CHECK(laptop.file("videos/cd34.mp4") == "welcome");
    REQUIRE(laptop.joins().files_applied == 1);
    // Its join entry went through the server to the church.
    CHECK(church.list().find(machine_of("laptop")) != nullptr);
    CHECK(church.link.peers().size() == 1);
    CHECK(server.link.peers().size() == 2);
    CHECK(laptop.link.peers().size() == 1);

    // A change on the laptop reaches the church through the server, media
    // and all.
    laptop.put_file("images/new1.png", "a new picture");
    laptop.db.exec("INSERT INTO image_files (filename, display_name) VALUES ('new1.png', 'New')");
    REQUIRE(laptop.sync().sent.size() == 1);
    REQUIRE(settle({&church, &server, &laptop}));
    CHECK(server.file("images/new1.png") == "a new picture");
    CHECK(church.file("images/new1.png") == "a new picture");
    CHECK(church.sync().files_applied == 1);
    seventhslide::test::check_same_records(laptop.db, church.db);
    CHECK(church.refused.empty());
    CHECK(server.refused.empty());
    CHECK(laptop.refused.empty());
}

TEST_CASE("A transfer cut off mid-video resumes where it stopped", "[link]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    // Three pieces, the last one short.
    const auto video = big_video(2 * k_media_piece_bytes + 1024 * 1024);
    const auto founded = put_online(church, {{"videos/cd34.mp4", video}});

    // The laptop's connection drops once the first piece of the video is in.
    join_library(laptop, church, founded);
    std::vector<std::int64_t> progress;
    std::map<std::string, seventhslide::link::Arriving> arriving;
    REQUIRE(laptop.link.peers().size() == 1);
    QObject::connect(laptop.link.peers().front(), &seventhslide::link::Peer::media_progress,
                     [&](const std::string&, const std::string& path, std::int64_t bytes) {
                         if (path == "videos/cd34.mp4" && !laptop.link.peers().empty()) {
                             progress.push_back(bytes);
                             arriving = laptop.link.media_arriving(church.uid);
                             laptop.link.peers().front()->close("the network cable came out");
                         }
                     });
    REQUIRE(settle({&church, &laptop}));
    REQUIRE(progress.size() == 1);
    // How far it had come, of how much, as the window is told.
    CHECK(arriving == std::map<std::string, seventhslide::link::Arriving>{
                          {"videos/cd34.mp4", {progress.front(), static_cast<std::int64_t>(video.size())}}});
    CHECK(laptop.link.media_arriving(church.uid).empty());
    // Only a whole piece, checked, goes on the disk.
    const auto cut_at = progress.front();
    CHECK(cut_at == k_media_piece_bytes);
    CHECK(laptop.link.peers().empty());
    CHECK(static_cast<std::int64_t>(std::filesystem::file_size(laptop.media / "videos/cd34.mp4.part"))
          == cut_at);
    CHECK_FALSE(laptop.has_file("videos/cd34.mp4"));
    // What the connection held for its video it stored as it closed: the
    // edit is here, and taken in, its video still to come.
    CHECK(laptop.store.sequences(Numbered::Changes, "church") == std::vector<std::int64_t>{1});
    CHECK(laptop.joins().files_applied == 1);
    REQUIRE(laptop.missing().size() == 1);
    CHECK(laptop.missing().front().path == "videos/cd34.mp4");
    // Half a piece written when the power went: cut back to the piece's start.
    std::ofstream(laptop.media / "videos/cd34.mp4.part", std::ios::binary | std::ios::app)
        << video.substr(static_cast<std::size_t>(cut_at), 1000);

    // Connected again, the video goes on from where it stopped.
    progress.clear();
    laptop.link.connect_to("127.0.0.1", church.port(), church.key(), {{church.uid, laptop.join_entry()}});
    REQUIRE(laptop.link.peers().size() == 1);
    QObject::connect(laptop.link.peers().front(), &seventhslide::link::Peer::media_progress,
                     [&](const std::string&, const std::string& path, std::int64_t bytes) {
                         if (path == "videos/cd34.mp4") {
                             progress.push_back(bytes);
                         }
                     });
    REQUIRE(settle({&church, &laptop}));
    REQUIRE_FALSE(progress.empty());
    CHECK(progress.front() == cut_at + k_media_piece_bytes);
    CHECK(laptop.file("videos/cd34.mp4") == video);
    CHECK_FALSE(std::filesystem::exists(laptop.media / "videos/cd34.mp4.part"));
    CHECK(laptop.store.sequences(Numbered::Changes, "church") == std::vector<std::int64_t>{1});
    CHECK(laptop.refused.empty());
    (void)laptop.sync();
    CHECK(laptop.missing().empty());
}

TEST_CASE("A library is all here once nothing of it is still to come, a file no one has aside",
          "[link]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    // Two pieces: the first comes while the change file waits.
    const std::string video(2 * k_media_piece_bytes, 'v');
    seventhslide::test::fill_library(church.db);
    church.put_file("videos/cd34.mp4", video);
    church.put_file("audio/ef56.mp3", "prelude");
    church.share(seventhslide::db::library_uid(church.db));
    const auto founded = church.members().found(k_passphrase, k_quick);
    REQUIRE(church.sync().files_sent > 0);
    // The church has lost one of its files since: no computer has it now.
    std::filesystem::remove(church.media / "audio/ef56.mp3");

    // Before anyone has said what they have, nothing is known to be all here.
    join_library(laptop, church, founded);
    CHECK_FALSE(laptop.link.has_all_of(church.uid));

    // While the change file waits for its video, it is not.
    REQUIRE(laptop.link.peers().size() == 1);
    bool looked = false;
    bool all_here_meanwhile = false;
    QObject::connect(laptop.link.peers().front(), &seventhslide::link::Peer::media_progress,
                     [&](const std::string&, const std::string& path, std::int64_t bytes) {
                         if (path == "videos/cd34.mp4" && bytes < static_cast<std::int64_t>(video.size())) {
                             looked = true;
                             all_here_meanwhile = all_here_meanwhile || laptop.link.has_all_of(church.uid);
                         }
                     });
    REQUIRE(settle({&church, &laptop}));
    CHECK(looked);
    CHECK_FALSE(all_here_meanwhile);

    // All through: the file the church lost does not hold it back, taken in
    // or not.
    CHECK(laptop.link.has_all_of(church.uid));
    REQUIRE(laptop.joins().files_applied > 0);
    // Missing after the sync, it is asked for again, as the node does: until the
    // church says again that it has not got it, it may come.
    laptop.link.fetch_more(church.uid);
    REQUIRE(settle({&church, &laptop}));
    CHECK_FALSE(laptop.has_file("audio/ef56.mp3"));
    CHECK_FALSE(laptop.missing().empty());
    CHECK(laptop.file("videos/cd34.mp4") == video);
    CHECK(laptop.link.has_all_of(church.uid));
    // The church said it has not got it: no one here has.
    CHECK(laptop.link.nobody_has(church.uid, "audio/ef56.mp3"));
    CHECK_FALSE(laptop.link.nobody_has(church.uid, "videos/cd34.mp4"));

    // No connection: nothing is known.
    laptop.link.peers().front()->close("the network cable came out");
    REQUIRE(settle({&church, &laptop}));
    CHECK_FALSE(laptop.link.has_all_of(church.uid));
    CHECK_FALSE(laptop.link.nobody_has(church.uid, "audio/ef56.mp3"));
}

TEST_CASE("A library is all here while a long shared log still comes", "[link]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    const auto founded = put_online(church);
    church.snapshot();
    seventhslide::sync::LogBook notes(church.store, church.me, church.uid);
    constexpr std::size_t k_notes = 5 * seventhslide::link::k_want_batch;
    for (std::size_t i = 0; i < k_notes; ++i) {
        notes.post_message("Service at ten");
    }
    const auto notes_here = [&] { return laptop.store.sequences(Numbered::Log, "church").size(); };
    join_library(laptop, church, founded);
    REQUIRE(seventhslide::test::wait_until([&] { return laptop.link.has_all_of(church.uid); }));
    CHECK(notes_here() < k_notes);
    CHECK(laptop.joins().files_applied > 0);
    // A list entry and a change of now come between them.
    church.members().set_size_limit(1'000'000'000, founded.admin);
    church.db.exec("INSERT INTO songs (title, lyrics) VALUES ('Be Thou My Vision', 'x')");
    REQUIRE(church.sync().files_sent > 0);
    church.changed();
    const auto last = church.store.sequences(Numbered::Changes, "church").back();
    CHECK(seventhslide::test::wait_until([&] {
        const auto here = laptop.store.sequences(Numbered::Changes, "church");
        return !here.empty() && here.back() == last && laptop.list().size_limit == 1'000'000'000;
    }));
    CHECK(notes_here() < k_notes);
    REQUIRE(settle({&church, &laptop}));
    CHECK(notes_here() >= k_notes);
}

TEST_CASE("Only members get a connection, and a viewer no admin key", "[link]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);

    SECTION("a stranger")
    {
        Computer stranger{"stranger", "Someone"};
        stranger.share(church.uid);
        stranger.link.connect_to("127.0.0.1", church.port(), church.key());
        REQUIRE(settle({&church, &stranger}));
        CHECK(church.link.peers().empty());
        CHECK(stranger.link.peers().empty());
        REQUIRE_FALSE(church.closed.empty());
        CHECK_THAT(church.closed.front().toStdString(), ContainsSubstring("shares no library"));
        CHECK(stranger.store.machines(Numbered::Changes).empty());
    }
    SECTION("not the computer expected")
    {
        Computer laptop{"laptop", "Laptop"};
        const auto code = church.members().invite(Role::Editor, k_expires, founded.admin);
        join_through(laptop, church.uid, code, SigningKey::generate().public_key(), church.port());
        REQUIRE(settle({&church, &laptop}));
        CHECK(laptop.link.peers().empty());
        REQUIRE_FALSE(laptop.closed.empty());
        CHECK_THAT(laptop.closed.front().toStdString(), ContainsSubstring("not the one expected"));
        CHECK(laptop.store.machines(Numbered::Changes).empty());
    }
    SECTION("a removed computer, until it joins again by an invite it holds")
    {
        Computer laptop{"laptop", "Laptop"};
        join_library(laptop, church, founded);
        REQUIRE(settle({&church, &laptop}));
        REQUIRE(laptop.link.peers().size() == 1);
        const auto made_before = church.members().invite(Role::Editor, k_expires, founded.admin);
        church.members().remove(machine_of("laptop"), founded.admin);
        church.changed();
        // The connection it has is taken back, once it has the entry that
        // removed it.
        CHECK(seventhslide::test::wait_until([&] { return church.link.peers().empty() && laptop.link.peers().empty(); }));
        CHECK(laptop.list().find(machine_of("laptop"))->removed);
        laptop.link.connect_to("127.0.0.1", church.port(), church.key());
        REQUIRE(settle({&church, &laptop}));
        CHECK(laptop.link.peers().empty());
        CHECK(church.link.peers().empty());

        // Joining again, under a new machine id.
        RawPeer again("laptop-2");
        REQUIRE(again.connect_to(church.port()));
        const auto closes = church.closed.size();
        SECTION("one made before it was removed")
        {
            again.hello(church.uid, made_before);
            CHECK(again.run_until("have"));
        }
        SECTION("one withdrawn: it is kept out")
        {
            church.members().withdraw_invite(seventhslide::sync::read_invite(made_before).invite.id, founded.admin);
            church.reread();
            again.hello(church.uid, made_before);
            CHECK(seventhslide::test::wait_until([&] { return church.closed.size() > closes && !again.connected(); }));
            REQUIRE(church.closed.size() > closes);
            CHECK_THAT(church.closed.back().toStdString(), ContainsSubstring("shares no library"));
        }
    }
    SECTION("a computer that left, joining again by any invite")
    {
        Computer laptop{"laptop", "Laptop"};
        join_library(laptop, church, founded);
        REQUIRE(settle({&church, &laptop}));
        const auto made_before = church.members().invite(Role::Editor, k_expires, founded.admin);
        laptop.members().leave();
        laptop.changed(church.uid);
        REQUIRE(settle({&church, &laptop}));
        REQUIRE(church.list().find(machine_of("laptop"))->removed);
        for (auto* peer : laptop.link.peers()) {
            peer->close("the day ends");
        }
        REQUIRE(settle({&church, &laptop}));

        RawPeer again("laptop-2");
        REQUIRE(again.connect_to(church.port()));
        again.hello(church.uid, made_before);
        CHECK(again.run_until("have"));
    }
    SECTION("a member joining again under a new machine id")
    {
        Computer laptop{"laptop", "Laptop"};
        join_library(laptop, church, founded);
        REQUIRE(settle({&church, &laptop}));
        laptop.link.peers().front()->close("the day ends");
        REQUIRE(settle({&church, &laptop}));

        RawPeer again("laptop-2");
        REQUIRE(again.connect_to(church.port()));
        again.hello(church.uid, church.members().invite(Role::Editor, k_expires, founded.admin));
        CHECK(again.run_until("have"));
    }
    SECTION("a viewer")
    {
        Computer pew{"pew", "Pew tablet"};
        join_library(pew, church, founded, Role::Viewer);
        REQUIRE(settle({&church, &pew}));
        CHECK(pew.store.sequences(Numbered::Changes, "church") == std::vector<std::int64_t>{1});
        CHECK(pew.file("images/ab12.png") == "lilies");
        CHECK(pew.store.admin_keys().empty());
        REQUIRE(church.list().find(machine_of("pew")) != nullptr);
        CHECK(church.list().find(machine_of("pew"))->role == Role::Viewer);
        // What it changes anyway goes nowhere.
        pew.joins();
        pew.sync();
        pew.db.exec("UPDATE songs SET key = 'Z' WHERE title = 'Amazing Grace'");
        CHECK(pew.sync().sent.empty());
        REQUIRE(settle({&church, &pew}));
        CHECK(church.store.sequences(Numbered::Changes, machine_of("pew")).empty());
    }
}

TEST_CASE("Nothing a computer on the network sends brings a SeventhSlide down", "[link]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    const auto code = church.members().invite(Role::Editor, k_expires, founded.admin);

    SECTION("a hello whose name is not text")
    {
        RawPeer raw("raw");
        REQUIRE(raw.connect_to(church.port()));
        raw.hello(church.uid, code, 1);
        // Taken as no name: the invite still lets it in.
        CHECK(raw.run_until("have"));
    }
    SECTION("a machine id that would leave the folder")
    {
        RawPeer raw("raw");
        raw.me.machine = "../../escape";
        REQUIRE(raw.connect_to(church.port()));
        raw.hello(church.uid, code);
        REQUIRE(raw.run_until_closed());
        CHECK_THAT(church.closed.back().toStdString(), ContainsSubstring("machine id"));
    }
    SECTION("values of the wrong kind everywhere")
    {
        RawPeer raw("raw");
        REQUIRE(raw.connect_to(church.port()));
        raw.hello(church.uid, code);
        raw.send({{"type", "media"}, {"library", church.uid}, {"path", "images/x.png"}, {"offset", 0}, {"last", "yes"}});
        raw.send_bytes("x");
        raw.send({{"type", "want"}, {"library", church.uid}, {"changes", {{"..", 1}}}, {"admin_keys", {"../../x"}}});
        raw.send_entry(church.uid, std::string(64, 'a'), "{\"format\":1,\"body\":{\"machine\":5},\"signatures\":[]}");
        raw.send({{"type", "have"}, {"library", church.uid}, {"changes", {{"church", "many"}}}});
        raw.run({&church});
        raw.send({{"type", 7}});
        CHECK(raw.run_until_closed());
    }
    SECTION("files said to be coming that are not files, or too many")
    {
        const bool too_many = GENERATE(false, true);
        RawPeer raw("raw");
        REQUIRE(raw.connect_to(church.port()));
        raw.hello(church.uid, code);
        REQUIRE(raw.run_until("have"));
        std::vector<std::string> paths{"../../etc/passwd"};
        if (too_many) {
            paths.assign(1001, "images/a.png");
        }
        raw.send({{"type", "coming"}, {"library", church.uid}, {"paths", paths}});
        CHECK(raw.run_until_closed());
    }
    SECTION("frames that are not frames")
    {
        RawPeer raw("raw");
        REQUIRE(raw.connect_to(church.port()));
        raw.socket.write(QByteArray("\xff\xff\xff\xff\x07garbage", 12));
        CHECK(raw.run_until_closed());
    }
    SECTION("a message nested deeper than any")
    {
        RawPeer raw("raw");
        REQUIRE(raw.connect_to(church.port()));
        raw.hello(church.uid, code);
        REQUIRE(raw.run_until("have"));
        // As deep as six hundred kilobytes of brackets go, in a field no
        // version knows.
        const std::string deep = std::string(200000, '[') + std::string(200000, ']');
        raw.send_text(R"({"type":"have","library":")" + church.uid + R"(","more":)" + deep + "}");
        REQUIRE(seventhslide::test::wait_until([&] { return !raw.connected(); }, seventhslide::test::scaled(5000)));
        CHECK_THAT(church.closed.back().toStdString(), ContainsSubstring("nested too deep"));
    }
    // The church is still there, and still syncs.
    Computer laptop{"laptop", "Laptop"};
    join_library(laptop, church, founded);
    REQUIRE(settle({&church, &laptop}));
    CHECK(laptop.store.sequences(Numbered::Changes, "church") == std::vector<std::int64_t>{1});
}

namespace {

/// ``raw`` joins ``church``'s library by an invite for ``role``, as a computer
/// does: it says it has its join entry, and sends it when asked.
void join_raw(RawPeer& raw, Computer& church, const MemberLog::Founded& founded, Role role = Role::Editor)
{
    const auto code = admit(raw, church, founded, role);
    const auto join = raw.join_entry(church.uid, code);
    raw.has_entries(church.uid, {seventhslide::sync::entry_name(join).digest});
    REQUIRE(raw.run_until("want"));
    raw.send_entry(church.uid, join);
    // On the list the church's connections go by.
    REQUIRE(seventhslide::test::wait_until([&] {
        const auto view = church.link.files(church.uid)->view();
        const auto* list = view->members.now();
        return list != nullptr && list->find(raw.me.machine) != nullptr;
    }));
}

/// The church's connection from ``raw``: none when there is none.
seventhslide::link::Peer* church_side(Computer& church, const RawPeer& raw)
{
    return church.link.peer_with(raw.me.key.public_key());
}

/// The ``n``th of many machine ids, none of them a computer's.
std::string made_up_machine(unsigned n)
{
    char hex[33];
    std::snprintf(hex, sizeof hex, "%032x", n);
    return hex;
}

}  // namespace

TEST_CASE("A have that is not one closes its connection, whatever is asked of it meanwhile",
          "[link][hardening]")
{
    // An editor asks for admin keys, and every computer for snapshots.
    const auto field = GENERATE(std::string("snapshots"), std::string("admin_keys"));
    INFO(field);
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    RawPeer pew("pew");
    admit(pew, church, founded);
    RawPeer raw("raw");
    admit(raw, church, founded);

    // A change file is asked of it, then it says it has something that is no
    // list, then sends that file.
    const auto next = church.store.sequences(Numbered::Changes, "church").back() + 1;
    raw.send({{"type", "have"}, {"library", church.uid}, {"changes", {{"church", next}}}});
    REQUIRE(raw.run_until("want"));
    raw.send({{"type", "have"},
              {"library", church.uid},
              {"changes", {{"church", next}}},
              {field, field == "snapshots" ? nlohmann::json(5) : nlohmann::json("x")}});
    raw.send({{"type", "change"},
              {"library", church.uid},
              {"machine", "church"},
              {"sequence", next},
              {"text", "not a change file"}});
    REQUIRE(seventhslide::test::wait_until([&] { return !raw.connected(); }, seventhslide::test::scaled(5000)));
    CHECK_THAT(church.closed.back().toStdString(), ContainsSubstring(field));

    // The other connection is still served.
    pew.want_entries(church.uid, {founding_of(church)});
    REQUIRE(pew.run_until("member"));
    CHECK(pew.connected());
}

TEST_CASE("A computer says hello once: another closes the connection", "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    int ready = 0;
    QObject::connect(&church.link, &Link::peer_ready, [&](seventhslide::link::Peer*) { ++ready; });
    RawPeer raw("raw");
    const auto code = admit(raw, church, founded);
    for (int i = 0; i < 3; ++i) {
        raw.hello(church.uid, code, "Raw " + std::to_string(i));
    }
    REQUIRE(seventhslide::test::wait_until([&] { return !raw.connected(); }, seventhslide::test::scaled(5000)));
    CHECK_THAT(church.closed.back().toStdString(), ContainsSubstring("second hello"));
    CHECK(ready == 1);
}

namespace {

/// What ``raw`` asks of ``library``: the church's change file ``n``, and the
/// member list entries named ``entries``.
void ask(RawPeer& raw, const std::string& library, std::int64_t n, const std::vector<std::string>& entries = {})
{
    raw.send({{"type", "want"},
              {"library", library},
              {"changes", nlohmann::json::array({nlohmann::json::array({"church", n})})},
              {"members", entries}});
}

/// ``raw``, its library taken back, is sent the church's member list entries
/// it asks for and nothing else; once it says it has them all, its connection
/// closes.
void listed_only(RawPeer& raw, Computer& church)
{
    // The one that took it back is the church's last, after every other here.
    const auto removal = entry_digest(church.store, "church", entry_numbers(church.store, "church").back());
    raw.got.clear();
    ask(raw, church.uid, 2, {removal});
    REQUIRE(raw.run_until("member"));
    CHECK(raw.first("member")->at("digest") == removal);
    CHECK(raw.first("change") == nullptr);
    CHECK(raw.connected());
    raw.has_entries(church.uid, {removal});
    CHECK(raw.run_until_closed(seventhslide::test::scaled(20000)));
    CHECK(raw.first("change") == nullptr);
    CHECK(raw.first("admin_key") == nullptr);
    REQUIRE_FALSE(church.closed.empty());
    CHECK_THAT(church.closed.back().toStdString(), ContainsSubstring("no longer share"));
}

}  // namespace

TEST_CASE("A computer removed while connected is sent nothing more but the member list, and its connection closes",
          "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    RawPeer raw("raw");
    join_raw(raw, church, founded);
    // A member is sent what it asks for.
    ask(raw, church.uid, 1);
    REQUIRE(raw.run_until("change"));

    raw.got.clear();
    church.members().remove(machine_of("raw"), founded.admin);
    church.changed();
    church.db.exec("UPDATE songs SET key = 'A' WHERE title = 'Amazing Grace'");
    REQUIRE(church.sync().sent.size() == 1);
    listed_only(raw, church);
}

TEST_CASE("An invite withdrawn while its computer joins by it takes back the library", "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    RawPeer raw("raw");
    const auto code = admit(raw, church, founded);

    raw.got.clear();
    church.members().withdraw_invite(seventhslide::sync::read_invite(code).invite.id, founded.admin);
    church.changed();
    raw.send({{"type", "want"},
              {"library", church.uid},
              {"admin_keys", {founded.admin.public_key().fingerprint()}}});
    listed_only(raw, church);
}

TEST_CASE("A computer let in by an invite is taken back once the password changes before its join counts",
          "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    RawPeer raw("raw");
    admit(raw, church, founded);

    raw.got.clear();
    const auto changed = church.members().replace_admin("cedars of lebanon", founded.admin, k_quick);
    church.changed();
    // Not the new locked admin key, nor anything else but the list.
    raw.send({{"type", "want"},
              {"library", church.uid},
              {"admin_keys", {changed.admin.public_key().fingerprint()}}});
    listed_only(raw, church);
}

TEST_CASE("What was asked of a computer that then has nothing of the library is asked of another at once",
          "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    RawPeer leaving("leaving");
    join_raw(leaving, church, founded);
    RawPeer staying("staying");
    join_raw(staying, church, founded);
    // Both have a change file that the church lacks: it is asked of the first that said so.
    const auto next = church.store.sequences(Numbered::Changes, "church").back() + 1;
    const nlohmann::json has{{"type", "have"}, {"library", church.uid}, {"changes", {{"church", next}}}};
    leaving.got.clear();
    leaving.send(has);
    REQUIRE(leaving.run_until("want"));
    staying.got.clear();
    staying.send(has);
    auto* leaving_there = church_side(church, leaving);
    REQUIRE(leaving_there != nullptr);
    const auto* staying_there = church_side(church, staying);
    REQUIRE(wait_until([&] { return staying_there->their_last(church.uid, Numbered::Changes, "church") == next; }));
    CHECK(staying.first("want") == nullptr);
    leaving.send({{"type", "have"}, {"library", church.uid}, {"nothing", true}});
    CHECK(staying.run_until("want"));
    CHECK_FALSE(leaving_there->busy());
}

TEST_CASE("A computer that pastes a new invite while connected is let in by that one from then on",
          "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    RawPeer raw("raw");
    const auto first = admit(raw, church, founded);
    // A second invite, pasted under a new machine id: offered again with it.
    const auto second = church.members().invite(Role::Editor, k_expires, founded.admin);
    raw.send({{"type", "offer"}, {"library", church.uid},
              {"join", raw.join_entry(church.uid, second, machine_of("raw-2"))}});
    raw.got.clear();
    REQUIRE(raw.run_until("have"));
    // The first is withdrawn: the second still lets it in.
    church.members().withdraw_invite(seventhslide::sync::read_invite(first).invite.id, founded.admin);
    church.changed();
    raw.got.clear();
    ask(raw, church.uid, 1);
    CHECK(raw.run_until("change"));
    CHECK(raw.connected());
}

TEST_CASE("A computer taken back is sent no entry written since, and is closed after a while whatever it says",
          "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    church.link.shared().taken_back_ms = seventhslide::test::scaled(1000);
    const auto founded = put_online(church);
    RawPeer raw("raw");
    join_raw(raw, church, founded);
    church.members().remove(machine_of("raw"), founded.admin);
    church.changed();
    // An entry written after it was taken back: who is where now.
    church.members().set_addresses({"192.0.2.7:7433"});
    church.changed();
    raw.got.clear();
    ask(raw, church.uid, 1, {entry_digest(church.store, "church", entry_numbers(church.store, "church").back())});
    CHECK(raw.run_until_closed(seventhslide::test::scaled(20000)));
    CHECK(raw.first("member") == nullptr);
    CHECK(raw.first("change") == nullptr);
    REQUIRE_FALSE(church.closed.empty());
    CHECK_THAT(church.closed.back().toStdString(), ContainsSubstring("no longer share"));
}

TEST_CASE("A computer taken back that joined again is shared with again over the connection there is",
          "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    RawPeer raw("raw");
    join_raw(raw, church, founded);
    church.members().remove(machine_of("raw"), founded.admin);
    church.changed();
    raw.got.clear();
    ask(raw, church.uid, 1, {entry_digest(church.store, "church", entry_numbers(church.store, "church").back())});
    REQUIRE(raw.run_until("member"));
    REQUIRE(raw.first("change") == nullptr);

    // Its new join comes to the church by another computer.
    const auto code = church.members().invite(Role::Viewer, k_expires, founded.admin);
    keep_entry(church.store, raw.join_entry(church.uid, code, machine_of("raw-2")));
    REQUIRE(church.list().find(machine_of("raw-2")) != nullptr);
    church.changed();
    REQUIRE(raw.run_until("offer"));
    REQUIRE(raw.run_until("have"));
    ask(raw, church.uid, 1);
    CHECK(raw.run_until("change"));
    CHECK(raw.connected());
}

TEST_CASE("Member list entries, log entries and admin keys are taken only when asked for", "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    seventhslide::sync::LogBook(church.store, church.me, church.uid).post_message("Service at ten");
    const auto logged = church.store.sequences(Numbered::Log, "church");
    REQUIRE_FALSE(logged.empty());
    const auto log_entry = church.store.read(Numbered::Log, "church", logged.front());
    const auto members = entry_machines(church.store);
    const auto admin_keys = church.store.admin_keys();
    REQUIRE(admin_keys.size() == 1);
    RawPeer raw("raw");
    admit(raw, church, founded, Role::Viewer);

    // An entry of its own and an admin key that are none, and an entry the
    // church has, a thousand times each, unasked.
    for (int i = 0; i < 1000; ++i) {
        raw.send_entry(church.uid, std::string(64, 'a'), "none");
        raw.send({{"type", "log"},
                  {"library", church.uid},
                  {"machine", "church"},
                  {"sequence", logged.front()},
                  {"text", log_entry}});
        raw.send({{"type", "admin_key"}, {"library", church.uid}, {"fingerprint", admin_keys.front()}, {"text", "none"}});
    }
    // What it asks for after them is answered once they are read.
    raw.want_entries(church.uid, {founding_of(church)});
    REQUIRE(raw.run_until("member"));
    CHECK(raw.connected());
    CHECK(church.refused.empty());
    CHECK(entry_machines(church.store) == members);
    CHECK(church.store.admin_keys() == admin_keys);
}

TEST_CASE("Said missing, what was not asked for lets nothing go", "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    int let_go = 0;
    QObject::connect(&church.link, &Link::not_there, [&](const std::string&) { ++let_go; });
    RawPeer raw("raw");
    admit(raw, church, founded);
    for (unsigned n = 1; n <= 100; ++n) {
        raw.send({{"type", "missing"}, {"library", church.uid}, {"kind", "change"}, {"machine", "church"}, {"sequence", n}});
        raw.send(
            {{"type", "missing"}, {"library", church.uid}, {"kind", "member"}, {"digest", made_up_fingerprint(n)}});
    }
    raw.want_entries(church.uid, {founding_of(church)});
    REQUIRE(raw.run_until("member"));
    CHECK(raw.connected());
    CHECK(let_go == 0);
}

TEST_CASE("However much a computer says it has, little is asked for at once, and what it says of computers no list "
          "here knows goes nowhere",
          "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    RawPeer raw("raw");
    join_raw(raw, church, founded);

    SECTION("what it applied")
    {
        std::optional<std::map<std::string, std::int64_t>> said;
        QObject::connect(&church.link, &Link::progress,
                         [&](const std::string&, const std::string& machine,
                             const std::map<std::string, std::int64_t>& applied) {
                             if (machine == machine_of("raw")) {
                                 said = applied;
                             }
                         });
        raw.send({{"type", "have"},
                  {"library", church.uid},
                  {"applied", {{"church", 1}, {made_up_machine(7), 5}, {machine_of("raw"), 0}}}});
        REQUIRE(seventhslide::test::wait_until([&] { return said.has_value(); }, 5000));
        CHECK(*said == std::map<std::string, std::int64_t>{{"church", 1}, {machine_of("raw"), 0}});
    }
    SECTION("more computers than are asked for at once")
    {
        nlohmann::json last = nlohmann::json::object();
        std::vector<std::string> entries;
        for (unsigned n = 0; n < 5000; ++n) {
            last[made_up_machine(n)] = 1;
            entries.push_back(made_up_fingerprint(n));
        }
        raw.got.clear();
        raw.entries = entries;
        raw.send({{"type", "have"}, {"library", church.uid}, {"ends", {entries.back()}}, {"changes", last}});
        REQUIRE(raw.run_until("want"));
        CHECK(raw.first("want")->at("members").size() == 200);
        CHECK(raw.first("want")->at("changes").empty());
        CHECK(raw.connected());
    }
    SECTION("more admin keys than are asked for at once")
    {
        // A library's every admin key, since it was founded: each password
        // change makes one.
        nlohmann::json keys = nlohmann::json::array();
        for (unsigned n = 0; n < 300; ++n) {
            keys.push_back(made_up_fingerprint(n));
        }
        raw.got.clear();
        raw.send({{"type", "have"}, {"library", church.uid}, {"admin_keys", keys}});
        REQUIRE(raw.run_until("want"));
        CHECK(raw.first("want")->at("admin_keys").size() == 200);
        CHECK(raw.connected());
    }
    SECTION("a number past any file's")
    {
        raw.send({{"type", "have"},
                  {"library", church.uid},
                  {"changes", {{"church", std::numeric_limits<std::int64_t>::max()}}}});
        REQUIRE(seventhslide::test::wait_until([&] { return !raw.connected(); }, seventhslide::test::scaled(5000)));
    }
}

TEST_CASE("Of a computer that has not got the member list entries it named, no more are asked until it next says what "
          "it has",
          "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    RawPeer raw("raw");
    admit(raw, church, founded);
    // Two of the member list's entries, which it has not got when asked for them.
    const std::vector<std::string> named{made_up_fingerprint(1), made_up_fingerprint(2)};
    raw.has_entries(church.uid, named);
    REQUIRE(raw.run_until("want"));
    REQUIRE(raw.first("want")->at("members") == nlohmann::json(named));
    for (const auto& digest : named) {
        raw.send({{"type", "missing"}, {"library", church.uid}, {"kind", "member"}, {"digest", digest}});
    }
    // Answered once all of those are read; a want sent for them would come first.
    raw.want_entries(church.uid, {founding_of(church)});
    REQUIRE(raw.run_until("member"));
    const auto wants = std::ranges::count_if(raw.got, [&](const nlohmann::json& m) {
        return m.value("type", "") == "want" || m.value("type", "") == "want_entries";
    });
    CHECK(wants == 2);
    CHECK(raw.connected());

    // One it could not read just then, and can by now.
    const auto join = raw.join_entry(church.uid, church.members().invite(Role::Viewer, k_expires, founded.admin));
    raw.got.clear();
    raw.has_entries(church.uid, {seventhslide::sync::entry_name(join).digest});
    REQUIRE(raw.run_until("want"));
    raw.send_entry(church.uid, join);
    REQUIRE(wait_until([&] { return !entry_numbers(church.store, raw.me.machine).empty(); }));
    CHECK(church.refused.empty());
}

TEST_CASE("A member list entry that came damaged once is asked for again, though its sender says nothing more",
          "[link][hardening]")
{
    FakeClock clock;
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    clock.use_for(church.link);
    church.link.set_keep_alive(300, 120000);
    RawPeer pew("pew");
    const auto join = pew.join_entry(church.uid, church.members().invite(Role::Viewer, k_expires, founded.admin));
    const auto digest_of = [](const std::string& text) { return seventhslide::sync::entry_name(text).digest; };
    const auto name = name_after(pew, church.uid, join, "Pew");
    RawPeer raw("raw");
    admit(raw, church, founded);

    raw.has_entries(church.uid, {digest_of(join), digest_of(name)});
    REQUIRE(raw.run_until("want"));
    raw.got.clear();
    raw.send_entry(church.uid, with_a_signature_misread(join));
    raw.send_entry(church.uid, name);
    REQUIRE(wait_until([&] { return !church.refused.empty(); }));
    REQUIRE(clock.looked());
    CHECK(raw.first("want") == nullptr);

    clock.advance(church.link.shared().try_again_ms);
    REQUIRE(raw.run_until("want"));
    CHECK(raw.first("want")->at("members") == nlohmann::json{digest_of(join), digest_of(name)});
    raw.send_entry(church.uid, join);
    raw.send_entry(church.uid, name);
    CHECK(wait_until([&] {
        return entry_numbers(church.store, machine_of("pew")) == std::vector<std::int64_t>{1, 2};
    }));
    CHECK(raw.connected());
    CHECK(church.refused.size() == 1);
}

TEST_CASE("What comes damaged every time is asked for now and then, and the rest goes on", "[link][hardening]")
{
    FakeClock clock;
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    clock.use_for(church.link);
    church.link.set_keep_alive(300, 120000);
    RawPeer raw("raw");
    const auto join = raw.join_entry(church.uid, church.members().invite(Role::Viewer, k_expires, founded.admin));
    const auto digest = seventhslide::sync::entry_name(join).digest;
    admit(raw, church, founded);
    const auto next = church.store.sequences(Numbered::Changes, "church").back() + 1;
    const auto field = GENERATE(std::string("members"), std::string("changes"));
    INFO(field);
    const auto send_damaged = [&] {
        if (field == "members") {
            raw.send_entry(church.uid, with_a_signature_misread(join));
        } else {
            raw.send({{"type", "change"},
                      {"library", church.uid},
                      {"machine", "church"},
                      {"sequence", next},
                      {"text", "not a change file"}});
        }
    };
    const auto wants = [&] {
        return std::ranges::count_if(raw.got, [&](const nlohmann::json& m) {
            return m.value("type", "") == "want" && !m.value(field, nlohmann::json::array()).empty();
        });
    };
    if (field == "members") {
        raw.has_entries(church.uid, {digest});
    } else {
        raw.send({{"type", "have"}, {"library", church.uid}, {"changes", {{"church", next}}}});
    }
    REQUIRE(run_until(raw, [&] { return wants() == 1; }));
    // 3 s, two minutes, then twice as long each time, an hour at most.
    constexpr int k_minute = 60 * 1000;
    std::size_t time = 0;
    for (const int wait : {3000, 2 * k_minute, 4 * k_minute, 8 * k_minute, 16 * k_minute, 32 * k_minute, 60 * k_minute,
                           60 * k_minute}) {
        ++time;
        CAPTURE(time);
        send_damaged();
        REQUIRE(wait_until([&] { return church.refused.size() == time; }));
        clock.advance(wait - 1);
        REQUIRE(clock.looked());
        raw.read();
        CHECK(wants() == static_cast<std::ptrdiff_t>(time));
        clock.advance(1);
        REQUIRE(run_until(raw, [&] { return wants() > static_cast<std::ptrdiff_t>(time); }));
    }
    CHECK(wants() == 9);
    // Another's entries come in meanwhile.
    RawPeer pew("pew");
    const auto pews = pew.join_entry(church.uid, church.members().invite(Role::Viewer, k_expires, founded.admin));
    RawPeer other("other");
    admit(other, church, founded);
    other.has_entries(church.uid, {seventhslide::sync::entry_name(pews).digest});
    REQUIRE(other.run_until("want"));
    other.send_entry(church.uid, pews);
    CHECK(wait_until([&] { return !entry_numbers(church.store, machine_of("pew")).empty(); }));
    CHECK(raw.connected());
}

TEST_CASE("A file that came damaged is not asked for again whenever its sender says what it has, but of another at once",
          "[link][hardening]")
{
    FakeClock clock;
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    clock.use_for(church.link);
    church.link.set_keep_alive(300, 120000);
    RawPeer raw("raw");
    admit(raw, church, founded);
    const auto next = church.store.sequences(Numbered::Changes, "church").back() + 1;
    const nlohmann::json have{{"type", "have"}, {"library", church.uid}, {"changes", {{"church", next}}}};
    const auto wants = [](const RawPeer& of) {
        return std::ranges::count_if(of.got, [](const nlohmann::json& m) {
            return m.value("type", "") == "want" && !m.value("changes", nlohmann::json::array()).empty();
        });
    };
    std::size_t times = 0;
    const auto send_damaged = [&] {
        raw.send({{"type", "change"},
                  {"library", church.uid},
                  {"machine", "church"},
                  {"sequence", next},
                  {"text", "not a change file"}});
        ++times;
        REQUIRE(wait_until([&] { return church.refused.size() == times; }));
    };
    // It says what it has, and hears the church's first entry after any ask that makes.
    const auto says = [&] {
        std::erase_if(raw.got, [](const nlohmann::json& m) { return m.value("type", "") == "member"; });
        raw.send(have);
        raw.want_entries(church.uid, {founding_of(church)});
        REQUIRE(raw.run_until("member"));
    };
    says();
    REQUIRE(wants(raw) == 1);
    send_damaged();
    // Every tenth of a second for the three it waits the first time.
    for (int tenth = 1; tenth < 30; ++tenth) {
        clock.advance(100);
        says();
    }
    CHECK(wants(raw) == 1);
    clock.advance(100);
    REQUIRE(run_until(raw, [&] { return wants(raw) == 2; }));
    // Two minutes from then on, and no longer once it says what it has.
    for (int time = 2; time < 5; ++time) {
        CAPTURE(time);
        send_damaged();
        for (int part = 0; part < 9; ++part) {
            clock.advance(church.link.shared().unanswered_ms / 10);
            says();
        }
        clock.advance(church.link.shared().unanswered_ms / 10 - 1);
        REQUIRE(clock.looked());
        says();
        CHECK(wants(raw) == time);
        clock.advance(1);
        says();
        CHECK(wants(raw) == time + 1);
        // It has looked by the time what it asked for comes.
        REQUIRE(clock.looked());
    }
    send_damaged();
    // Only now: one that says nothing for two minutes is let go of.
    RawPeer other("other");
    admit(other, church, founded);
    CHECK(wants(other) == 0);
    other.send(have);
    CHECK(run_until(other, [&] { return wants(other) == 1; }));
    CHECK(raw.connected());
}

TEST_CASE("Of a computer that has not got all that its entries rest on, none is taken, and another's are",
          "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    // A computer joining by an invite, and its name, which rests on the join.
    RawPeer pew("pew");
    const auto join = pew.join_entry(church.uid, church.members().invite(Role::Viewer, k_expires, founded.admin));
    const auto digest_of = [](const std::string& text) { return seventhslide::sync::entry_name(text).digest; };
    const auto name = name_after(pew, church.uid, join, "Pew");
    RawPeer a("a");
    admit(a, church, founded);
    RawPeer b("b");
    admit(b, church, founded);

    // The first names the name alone: it is asked for, and not kept.
    a.has_entries(church.uid, {digest_of(name)});
    REQUIRE(a.run_until("want"));
    a.send_entry(church.uid, name);
    a.want_entries(church.uid, {founding_of(church)});
    REQUIRE(a.run_until("member"));
    REQUIRE(settle({&church}));
    CHECK(entry_numbers(church.store, machine_of("pew")).empty());
    // Both come through the other.
    b.has_entries(church.uid, {digest_of(join), digest_of(name)});
    REQUIRE(b.run_until("want"));
    CHECK(b.first("want")->at("members") == nlohmann::json{digest_of(join), digest_of(name)});
    b.send_entry(church.uid, join);
    b.send_entry(church.uid, name);
    REQUIRE(wait_until([&] {
        return entry_numbers(church.store, machine_of("pew")) == std::vector<std::int64_t>{1, 2};
    }));

    // The first is asked for no more, whatever it says it has.
    a.got.clear();
    a.has_entries(church.uid, {made_up_fingerprint(1)});
    a.want_entries(church.uid, {founding_of(church)});
    REQUIRE(a.run_until("member"));
    CHECK(a.first("want_entries") == nullptr);
    CHECK(a.connected());
    CHECK(church.refused.empty());
}

TEST_CASE("A list that lacks an entry of a computer whose join does not count is whole once it has it",
          "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    const auto founded = put_online(church);
    const auto stage = named("stage", "Stage PC");
    const auto server = named("server", "Server");
    MemberLog(church.store, stage, church.uid)
        .join(seventhslide::sync::read_invite(church.members().invite(Role::Editor, k_expires, founded.admin)));
    const auto code = seventhslide::sync::read_invite(church.members().invite(Role::Editor, k_expires, founded.admin));
    const auto same_list = [&] { return church.list().members == laptop.list().members; };
    join_library(laptop, church, founded);
    REQUIRE(wait_until([&] { return church.list().find(laptop.me.machine) != nullptr && same_list(); }));
    REQUIRE(laptop.list().find(stage.machine) != nullptr);
    laptop.link.peers().front()->close("the day ends");
    REQUIRE(wait_until([&] { return church.link.peers().empty() && laptop.link.peers().empty(); }));

    // The server joins at the laptop, which then removes the stage computer;
    // the church, apart, withdraws the server's invite.
    MemberLog(laptop.store, server, church.uid).join(code);
    MemberLog(laptop.store, server, church.uid).set_addresses({"192.168.1.20:8766"});
    laptop.members().remove(stage.machine, founded.admin);
    church.members().withdraw_invite(code.invite.id, founded.admin);
    // The church has all but where the server takes connections.
    keep_entry(church.store, entry_text(laptop.store, server.machine, 1));
    for (const auto n : entry_numbers(laptop.store, laptop.me.machine)) {
        if (n > entry_numbers(church.store, laptop.me.machine).back()) {
            keep_entry(church.store, entry_text(laptop.store, laptop.me.machine, n));
        }
    }
    const auto list_here = [&] { return seventhslide::sync::member_list(church.store, church.uid); };
    REQUIRE(list_here().lost());
    church.changed();
    laptop.changed();

    laptop.link.connect_to("127.0.0.1", church.port(), church.key());
    REQUIRE(wait_until([&] { return list_here().now() != nullptr && same_list(); }));
    CHECK(church.list().find(stage.machine)->removed);
    CHECK(church.refused.empty());
}

TEST_CASE("Change files another computer let go of are not asked of it", "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    RawPeer raw("raw");
    admit(raw, church, founded);
    // It holds the church's from 901 on: more than one want's worth were let go.
    raw.send({{"type", "have"},
              {"library", church.uid},
              {"changes", {{"church", 1000}}},
              {"dropped", {{"church", 900}}}});
    REQUIRE(raw.run_until("want"));
    const auto asked = raw.first("want")->at("changes");
    REQUIRE_FALSE(asked.empty());
    CHECK(asked.front().at(1) == 901);
    CHECK(asked.back().at(1) == 1000);
}

TEST_CASE("A computer is called by its name on the list, whatever its hello says", "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    RawPeer raw("raw");
    join_raw(raw, church, founded);
    raw.socket.abort();
    REQUIRE(settle({&church}));

    // Back, it says it is the church.
    RawPeer again("raw");
    REQUIRE(again.connect_to(church.port()));
    again.hello(church.uid, {}, "Church PC");
    REQUIRE(again.run_until("have"));
    auto* peer = church_side(church, again);
    REQUIRE(peer != nullptr);
    CHECK(peer->name() == "raw");
    again.send({{"type", "coming"}, {"library", church.uid}, {"paths", {"images/new.png"}}});
    REQUIRE(seventhslide::test::wait_until(
        [&] { return church.link.coming_through(church.uid, "images/new.png").has_value(); }));
    CHECK(church.link.coming_through(church.uid, "images/new.png") == "raw");

    // One not on the list yet is called what it says, as text can be shown.
    RawPeer stranger("stranger");
    REQUIRE(stranger.connect_to(church.port()));
    stranger.hello(church.uid, church.members().invite(Role::Viewer, k_expires, founded.admin),
                   "Pew\n\x1b[2J" + std::string(100, 'x'));
    REQUIRE(stranger.run_until("have"));
    auto* newcomer = church_side(church, stranger);
    REQUIRE(newcomer != nullptr);
    CHECK(newcomer->name() == "Pew[2J" + std::string(58, 'x'));
}

TEST_CASE("A computer that reads nothing and asks for much is read no more until it reads", "[link][hardening]")
{
    using seventhslide::link::k_most_queued;
    using seventhslide::link::k_queued_job;
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    seventhslide::sync::LogBook(church.store, church.me, church.uid).post_message("Service at ten");
    const auto logged = church.store.sequences(Numbered::Log, "church");
    REQUIRE_FALSE(logged.empty());
    RawPeer raw("raw");
    admit(raw, church, founded, Role::Viewer);
    auto* peer = church_side(church, raw);
    REQUIRE(peer != nullptr);

    // It reads no more, and asks for one of the church's log entries two
    // hundred times a want: more than may wait to go. None is read from the
    // store meanwhile, so none goes.
    HeldThread entries(church.link.shared().entries);
    raw.socket.setReadBufferSize(64 * 1024);
    const nlohmann::json want{
        {"type", "want"},
        {"library", church.uid},
        {"log", nlohmann::json(std::vector<nlohmann::json>(200, nlohmann::json::array({"church", logged.front()})))}};
    const auto wants = static_cast<int>(k_most_queued / (200 * k_queued_job)) + 20;
    for (int i = 0; i < wants; ++i) {
        raw.send(want);
    }
    REQUIRE(seventhslide::test::wait_until([&] { return peer->queued() > k_most_queued; }));
    // The want read last is all there is beyond it.
    CHECK(peer->queued() <= k_most_queued + 200 * k_queued_job + 64 * 1024);
    CHECK(raw.connected());

    // Read again, it gets all it asked for, the last want's answers too.
    entries.release();
    raw.want_entries(church.uid, {founding_of(church)});
    raw.socket.setReadBufferSize(0);
    REQUIRE(run_until(
        raw, [&] { return raw.first("member") != nullptr && peer->queued() == 0; }, seventhslide::test::scaled(30000)));
    const auto answered = std::ranges::count_if(raw.got, [](const nlohmann::json& m) { return m.value("type", "") == "log"; });
    CHECK(answered == static_cast<std::ptrdiff_t>(wants) * 200);
    CHECK(raw.connected());
}

TEST_CASE("What throws as a connection's work comes back closes that connection alone", "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    const auto founded = put_online(church);
    laptop.share(church.uid);
    // The room for media is asked as a change file comes back from being
    // checked, off the link's thread: once, it throws.
    std::atomic<bool> fail = true;
    laptop.link.add_library({church.uid, laptop.me.machine, laptop.shared_store, laptop.media, laptop.pieces, {},
                             [&]() -> std::int64_t {
                                 if (fail.exchange(false)) {
                                     throw std::runtime_error("the library could not say");
                                 }
                                 return -1;
                             },
                             {}, {}});
    laptop.members().join(
        seventhslide::sync::read_invite(church.members().invite(Role::Editor, k_expires, founded.admin)));
    const auto connect = [&] {
        laptop.link.connect_to("127.0.0.1", church.port(), church.key(), {{church.uid, laptop.join_entry()}});
    };
    connect();
    REQUIRE(seventhslide::test::wait_until([&] { return !laptop.closed.empty(); }));
    CHECK_THAT(laptop.closed.back().toStdString(), ContainsSubstring("could not say"));
    CHECK_FALSE(fail);

    // The laptop goes on over another.
    connect();
    REQUIRE(seventhslide::test::wait_until([&] {
        return laptop.store.sequences(Numbered::Changes, "church") == church.store.sequences(Numbered::Changes, "church");
    }));
    CHECK(laptop.closed.size() == 1);
}

TEST_CASE("A damaged file in the store is sent all the same when asked for, and the connection goes on",
          "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    seventhslide::sync::LogBook(church.store, church.me, church.uid).post_message("Service at ten");
    const auto logged = church.store.sequences(Numbered::Log, "church").back();
    // A byte no text has, in a change file and in a log entry.
    for (const auto* kind : {"changes", "log"}) {
        for (const auto& file : std::filesystem::recursive_directory_iterator(church.root.path / "sync" / kind)) {
            if (file.is_regular_file()) {
                auto text = seventhslide::test::file_bytes(file.path());
                text[text.size() / 2] = '\xff';
                seventhslide::test::write_file_bytes(file.path(), text);
            }
        }
    }
    RawPeer raw("raw");
    admit(raw, church, founded);
    raw.got.clear();
    raw.send({{"type", "want"},
              {"library", church.uid},
              {"changes", nlohmann::json::array({nlohmann::json::array({"church", 1})})},
              {"log", nlohmann::json::array({nlohmann::json::array({"church", logged})})}});
    REQUIRE(raw.run_until("log"));
    REQUIRE(raw.run_until("change"));
    for (const auto* type : {"log", "change"}) {
        CHECK_THAT(raw.first(type)->at("text").get<std::string>(), ContainsSubstring("\xEF\xBF\xBD"));
    }
    raw.want_entries(church.uid, {founding_of(church)});
    REQUIRE(raw.run_until("member"));
    CHECK(raw.connected());
    CHECK(church.closed.empty());
}

TEST_CASE("A computer that keeps sending what is refused is closed", "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    RawPeer raw("raw");
    admit(raw, church, founded);
    // Admin keys by the ten thousand, two hundred a time, each sent when
    // asked for and none one.
    unsigned said = 0;
    const auto say_more = [&] {
        nlohmann::json keys = nlohmann::json::array();
        for (int i = 0; i < 200; ++i, ++said) {
            keys.push_back(made_up_fingerprint(said));
        }
        raw.send({{"type", "have"}, {"library", church.uid}, {"admin_keys", keys}});
    };
    say_more();
    std::size_t answered = 0;
    REQUIRE(run_until(
        raw,
        [&] {
            for (; answered < raw.got.size(); ++answered) {
                const auto& m = raw.got[answered];
                if (m.value("type", "") != "want" || m.value("admin_keys", nlohmann::json::array()).empty()) {
                    continue;
                }
                for (const auto& fingerprint : m.at("admin_keys")) {
                    raw.send({{"type", "admin_key"},
                              {"library", church.uid},
                              {"fingerprint", fingerprint},
                              {"text", "not a key"}});
                }
                say_more();
            }
            return !raw.connected();
        },
        seventhslide::test::scaled(30000)));
    // As many as any library holds.
    CHECK(church.refused.size() > 10000);
    CHECK_THAT(church.closed.back().toStdString(), ContainsSubstring("more refused"));
}

TEST_CASE("Two computers sending each other much at once both go on reading", "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    const auto founded = put_online(church);
    join_library(laptop, church, founded);
    REQUIRE(settle({&church, &laptop}));
    laptop.joins();
    laptop.sync();
    // Some 6 MB of songs each, in several change files each way.
    for (auto* c : {&church, &laptop}) {
        const auto first = std::to_string(c == &church ? 10000 : 20000);
        c->db.exec("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 3000) "
                   "INSERT INTO songs (id, uid, title, lyrics) SELECT "
                   + first + " + i, printf('%032x', " + first + " + i), '" + c->me.computer
                   + " hymn ' || i, '[V1]\n' || substr(replace(hex(randomblob(1000)), '0', ' '), 1, 2000) FROM n");
        REQUIRE(c->sync().sent.size() > 1);
    }
    REQUIRE(settle({&church, &laptop}, seventhslide::test::scaled(60000)));
    church.sync();
    laptop.sync();
    INFO("church closed: " << why(church) << "; laptop closed: " << why(laptop));
    CHECK(church.text("SELECT count(*) FROM songs") == laptop.text("SELECT count(*) FROM songs"));
    CHECK(church.text("SELECT count(*) FROM songs WHERE title LIKE 'Laptop hymn %'") == "3000");
    CHECK(laptop.text("SELECT count(*) FROM songs WHERE title LIKE 'Church PC hymn %'") == "3000");
}

TEST_CASE("A viewer is not sent the locked admin key, even when it asks", "[link]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    const auto fingerprint = founded.admin.public_key().fingerprint();

    SECTION("joining as a viewer")
    {
        RawPeer raw("pew");
        REQUIRE(raw.connect_to(church.port()));
        raw.hello(church.uid, church.members().invite(Role::Viewer, k_expires, founded.admin));
        raw.send({{"type", "want"}, {"library", church.uid}, {"admin_keys", {fingerprint}}});
        // Said missing, in its place.
        REQUIRE(raw.run_until("missing"));
        CHECK(raw.first("admin_key") == nullptr);
        const auto* missing = raw.first("missing");
        CHECK(missing->value("kind", "") == "admin_key");
    }
    SECTION("joining as an editor")
    {
        RawPeer raw("office");
        REQUIRE(raw.connect_to(church.port()));
        raw.hello(church.uid, church.members().invite(Role::Editor, k_expires, founded.admin));
        raw.send({{"type", "want"}, {"library", church.uid}, {"admin_keys", {fingerprint}}});
        CHECK(raw.run_until("admin_key"));
    }
}

TEST_CASE("A viewer given the admin key gets it, and one told to stop is sent no more", "[link]")
{
    Computer church{"church", "Church PC"};
    Computer bridge{"bridge", "Bridge"};
    Computer stage{"stage", "Stage display"};
    const auto founded = put_online(church);
    join_library(bridge, church, founded, Role::Viewer);
    join_library(stage, church, founded, Role::Viewer);
    REQUIRE(settle({&church, &bridge, &stage}));
    CHECK(bridge.store.admin_keys().empty());

    church.members().set_key_holder(machine_of("bridge"), true, founded.admin);
    church.changed();
    REQUIRE(settle({&church, &bridge, &stage}));
    CHECK(bridge.store.admin_keys().size() == 1);
    CHECK(stage.store.admin_keys().empty());  // off for every other viewer
    CHECK(bridge.members().unlock_admin(k_passphrase).has_value());

    // Told to stop: a new key does not go to it, and the copy it has stays.
    church.members().set_key_holder(machine_of("bridge"), false, founded.admin);
    church.changed();
    REQUIRE(settle({&church, &bridge, &stage}));
    (void)church.members().replace_admin("consider the ravens now", founded.admin, k_quick);
    church.changed();
    REQUIRE(settle({&church, &bridge, &stage}));
    CHECK(bridge.store.admin_keys().size() == 1);
    CHECK(church.store.admin_keys().size() == 2);
}

TEST_CASE("A signage machine gets every member list entry, from any member, and nothing else",
          "[link][signage]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    Computer sign{"sign", "Lobby screen"};
    const auto founded = put_online(church);
    join_library(laptop, church, founded);
    REQUIRE(settle({&church, &laptop}));
    // What the others hold beside the list: a message, a snapshot.
    (void)seventhslide::sync::LogBook(church.store, church.me, church.uid).post_message("Welcome");
    church.snapshot();
    church.changed();
    REQUIRE(settle({&church, &laptop}));

    join_library(sign, church, founded, Role::Signage);
    REQUIRE(settle({&church, &laptop, &sign}));
    INFO(why(sign) << " / " << why(church));
    REQUIRE(church.list().find(machine_of("sign")) != nullptr);
    CHECK(church.list().find(machine_of("sign"))->role == Role::Signage);

    // Every entry of the list, its own and the others'.
    for (const auto& machine : entry_machines(church.store)) {
        INFO(machine);
        CHECK(entry_numbers(sign.store, machine)
              == entry_numbers(church.store, machine));
    }
    // Nothing else.
    CHECK(sign.store.machines(Numbered::Changes).empty());
    CHECK(sign.store.machines(Numbered::Log).empty());
    CHECK(sign.store.snapshots().empty());
    CHECK(sign.store.admin_keys().empty());
    CHECK_FALSE(sign.has_file("images/ab12.png"));
    CHECK(church.store.machines(Numbered::Log) == std::vector<std::string>{"church"});

    // Kept current from then on: a member's new entry reaches it.
    laptop.members().rename("Office laptop");
    laptop.changed(church.uid);
    REQUIRE(settle({&church, &laptop, &sign}));
    CHECK(sign.list().find(machine_of("laptop"))->name == "Office laptop");
    // An editor waits on nothing of it to call its own edits sent.
    for (auto* peer : church.link.peers()) {
        CHECK_FALSE(peer->lacks_own(church.uid));
    }
}

TEST_CASE("A signage machine is told its name and of its updates by an editor of its library alone", "[link][signage]")
{
    using seventhslide::update::UpdateHours;
    using seventhslide::update::UpdateSettings;
    Computer church{"church", "Church PC"};
    Computer lounge{"lounge", "Lounge"};
    Computer sign{"sign", "Lobby screen"};
    const auto founded = put_online(church);
    join_library(lounge, church, founded, Role::Viewer);
    join_library(sign, church, founded, Role::Signage);
    REQUIRE(settle({&church, &lounge, &sign}));
    lounge.link.connect_to("127.0.0.1", sign.port(), sign.key());
    REQUIRE(settle({&church, &lounge, &sign}));
    std::vector<UpdateSettings> taken;
    std::vector<std::string> names;
    int checks = 0;
    QObject::connect(&sign.link, &Link::name_set, &sign.link, [&](const std::string& library, const std::string& name) {
        CHECK(library == church.uid);
        names.push_back(name);
    });
    QObject::connect(&sign.link, &Link::update_settings_set, &sign.link,
                     [&](const std::string& library, const UpdateSettings& settings) {
                         CHECK(library == church.uid);
                         taken.push_back(settings);
                     });
    QObject::connect(&sign.link, &Link::update_check_asked, &sign.link, [&](const std::string& library) {
        CHECK(library == church.uid);
        ++checks;
    });
    int elsewhere = 0;
    QObject::connect(&church.link, &Link::name_set, &church.link, [&] { ++elsewhere; });
    QObject::connect(&church.link, &Link::update_settings_set, &church.link, [&] { ++elsewhere; });
    QObject::connect(&church.link, &Link::update_check_asked, &church.link, [&] { ++elsewhere; });
    const auto say = [&](Computer& from, const Computer& to, const UpdateSettings& settings) {
        for (auto* peer : from.link.peers()) {
            if (peer->ready() && peer->machine_in(church.uid) == to.me.machine) {
                peer->send_machine_name(church.uid, "Named by " + from.me.computer);
                peer->send_update_settings(church.uid, settings);
                peer->send_check_updates(church.uid);
                return true;
            }
        }
        return false;
    };
    // A viewer's, and what is said to a computer that is no machine: dropped.
    REQUIRE(say(lounge, sign, {false, UpdateHours{60, 120}}));
    REQUIRE(say(sign, church, {false, UpdateHours{60, 120}}));
    REQUIRE(settle({&church, &lounge, &sign}));
    REQUIRE(say(church, sign, {true, UpdateHours{120, 180}}));
    REQUIRE(say(church, sign, {false, std::nullopt}));
    REQUIRE(seventhslide::test::wait_until([&] { return checks == 2; }, 5000));
    REQUIRE(taken.size() == 2);
    CHECK(taken[0] == UpdateSettings{true, UpdateHours{120, 180}});
    CHECK(taken[1] == UpdateSettings{false, std::nullopt});
    CHECK(names == std::vector<std::string>(2, "Named by Church PC"));
    CHECK(elsewhere == 0);
}

TEST_CASE("A signage machine is not sent the library, even when it asks, nor asked for its files",
          "[link][signage]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    (void)seventhslide::sync::LogBook(church.store, church.me, church.uid).post_message("Welcome");
    church.snapshot();
    church.changed();
    const auto snapshot = church.store.snapshots().back();
    const auto fingerprint = founded.admin.public_key().fingerprint();

    RawPeer raw("sign");
    admit(raw, church, founded, Role::Signage);
    // What the church says it has: its list alone.
    const auto* have = raw.first("have");
    CHECK_FALSE(have->at("ends").empty());
    CHECK(have->at("changes").empty());
    CHECK(have->at("log").empty());
    CHECK(have->at("snapshots").empty());
    CHECK(have->at("admin_keys").empty());

    // It says it has files of its own; the church asks for none of them.
    raw.send({{"type", "have"},
              {"library", church.uid},
              {"ends", {made_up_fingerprint(1)}},
              {"log", {{machine_of("sign"), 1}}},
              {"admin_keys", nlohmann::json::array()},
              {"changes", {{machine_of("sign"), 3}}},
              {"snapshots", nlohmann::json::array({one_holding(machine_of("sign"), 9)})}});
    // And asks for the rest all the same.
    const auto one = [](const std::string& machine, std::int64_t n) {
        return nlohmann::json::array({nlohmann::json::array({machine, n})});
    };
    raw.send({{"type", "want"},
              {"library", church.uid},
              {"members", {founding_of(church)}},
              {"log", one("church", 1)},
              {"admin_keys", nlohmann::json::array({fingerprint})},
              {"changes", one("church", 1)},
              {"snapshots", one(snapshot.machine, snapshot.files)},
              {"media", nlohmann::json::array({{{"path", "images/ab12.png"}, {"offset", 0}}})}});
    REQUIRE(raw.run_until("member"));
    raw.run({&church}, 600);
    for (const auto* type : {"log", "admin_key", "change", "snapshot", "media", "piece"}) {
        INFO(type);
        CHECK(raw.first(type) == nullptr);
    }
    for (const auto& m : raw.got) {
        if (m.value("type", "") != "want") {
            continue;
        }
        INFO(m.dump());
        for (const auto* field : {"log", "admin_keys", "changes", "snapshots", "parts", "media"}) {
            CHECK((!m.contains(field) || m.at(field).empty()));
        }
    }
    CHECK(church.store.machines(Numbered::Changes) == std::vector<std::string>{"church"});
}

TEST_CASE("A have whose counts of files are none closes its connection", "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    const nlohmann::json none = GENERATE(
        // A snapshot said by how many files it holds alone, as before protocol 16.
        nlohmann::json{{"snapshots", nlohmann::json::array({nlohmann::json::array({"church", 9})})}},
        nlohmann::json{{"snapshots", nlohmann::json::array({nlohmann::json::array({"church", nlohmann::json::object()})})}},
        nlohmann::json{{"snapshots", nlohmann::json::array({nlohmann::json::array({"church", {{"church", 0}}})})}},
        nlohmann::json{{"snapshots", nlohmann::json::array({nlohmann::json::array({"no machine", {{"church", 1}}})})}},
        nlohmann::json{{"waits", 3}}, nlohmann::json{{"waits", {{"church", 0}}}},
        nlohmann::json{{"waits", {{"church", -1}}}}, nlohmann::json{{"waits", {{"no machine", 1}}}},
        nlohmann::json{{"applied", {{"church", "all"}}}});
    INFO(none.dump());
    RawPeer raw("raw");
    admit(raw, church, founded);
    nlohmann::json have{{"type", "have"}, {"library", church.uid}};
    have.update(none);
    raw.send(have);
    CHECK(raw.run_until_closed());
    CHECK(church.link.heard(church.uid).heard.waits.empty());
}

TEST_CASE("Only its own signature tells a computer that it gave a number twice", "[link][hardening]")
{
    namespace sync = seventhslide::sync;
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    RawPeer raw("raw");
    admit(raw, church, founded);
    const auto number = church.store.sequences(Numbered::Changes, "church").back();
    const auto name = sync::change_file_name(church.uid, {"church", number});
    const auto say = [&](const sync::Stamp& stamp, std::int64_t of) {
        raw.send({{"type", "wrote"},
                  {"library", church.uid},
                  {"files", nlohmann::json::array({nlohmann::json::array({"church", of, stamp.digest, stamp.signature})})}});
    };
    const auto other = [&](const SigningKey& key) {
        return sync::read_signed(name, sync::sign_file(name, R"({"another":1})", key)).stamp;
    };
    const auto twice = [&] { return church.link.heard(church.uid).heard.given_twice; };

    // The same as here, and one of a number that is not here.
    say(sync::read_signed(name, church.store.read(Numbered::Changes, "church", number)).stamp, number);
    say(other(church.me.key), number + 1);
    raw.send({{"type", "want"},
              {"library", church.uid},
              {"changes", nlohmann::json::array({nlohmann::json::array({"church", number})})}});
    REQUIRE(raw.run_until("change"));
    CHECK(twice().empty());

    SECTION("by another key")
    {
        say(other(raw.me.key), number);
        CHECK(raw.run_until_closed());
        CHECK(twice().empty());
    }
    SECTION("by its own")
    {
        say(other(church.me.key), number);
        CHECK(wait_until([&] { return twice() == std::set<std::string>{"church"}; }));
        CHECK(raw.connected());
    }
}

TEST_CASE("A computer is told what it wrote, about the last it has of its own, in a message any connection may read",
          "[link]")
{
    namespace sync = seventhslide::sync;
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    RawPeer raw("raw");
    join_raw(raw, church, founded);
    // Said before its files are here, as it is before they are read.
    raw.send({{"type", "have"}, {"library", church.uid}, {"changes", {{raw.me.machine, 150}}}});
    raw.run({&church});
    CHECK(raw.first("wrote") == nullptr);
    std::map<std::int64_t, sync::Stamp> stamps;
    for (std::int64_t n = 1; n <= 400; ++n) {
        sync::FileChanges file;
        file.file = {raw.me.machine, n};
        file.last = n;
        file.counter = n;
        file.records[{"songs", std::string(32, 'a')}].fields["title"].value = "Joy " + std::to_string(n);
        const auto written = sync::write_change_file({church.uid, "Raw", "2026-12-25T10:00:00Z"}, file, raw.me.key);
        church.store.write(Numbered::Changes, raw.me.machine, n, written.text);
        stamps.emplace(n, written.stamp);
    }
    church.changed();
    REQUIRE(raw.run_until("wrote"));
    const auto& wrote = *raw.first("wrote");
    CHECK(wrote.dump().size() < seventhslide::link::k_max_json_frame_unadmitted);
    std::set<std::int64_t> numbers;
    for (const auto& file : wrote.at("files")) {
        REQUIRE(file.at(0) == raw.me.machine);
        const auto n = file.at(1).get<std::int64_t>();
        numbers.insert(n);
        CHECK(file.at(2) == stamps.at(n).digest);
        CHECK(file.at(3) == stamps.at(n).signature);
    }
    CHECK(numbers.size() == seventhslide::link::k_most_wrote);
    CHECK(numbers.contains(150));
    // Once a connection.
    church.changed();
    raw.run({&church});
    CHECK(std::ranges::count(raw.got, "wrote", [](const auto& m) { return m.value("type", ""); }) == 1);
}

TEST_CASE("What a computer waits for reaches one it is not connected to, and is said no more once it has come",
          "[link]")
{
    Computer church{"church", "Church PC"};
    Computer server{"server", "Church server"};
    Computer laptop{"laptop", "Laptop"};
    const auto founded = put_online(church);
    pair_server(church, server, founded);
    join_through(laptop, church.uid, church.members().invite(Role::Editor, k_expires, founded.admin), server.key(),
                 server.port());
    REQUIRE(settle({&church, &server, &laptop}));
    const auto heard = [&](Computer& c) { return c.link.heard(church.uid).heard.waits; };
    CHECK(heard(church).empty());

    laptop.last.waits = {{"church", 9}};
    laptop.changed(church.uid);
    REQUIRE(settle({&church, &server, &laptop}));
    CHECK(heard(server) == seventhslide::sync::FileCounts{{"church", 9}});
    CHECK(heard(church) == seventhslide::sync::FileCounts{{"church", 9}});
    // Not its own word back to it.
    CHECK(heard(laptop).empty());

    // Gone home, it waits still.
    laptop.link.peers().front()->close("the laptop went home");
    REQUIRE(settle({&church, &server, &laptop}));
    CHECK(heard(church) == seventhslide::sync::FileCounts{{"church", 9}});

    laptop.last.waits = {};
    laptop.link.connect_to("127.0.0.1", server.port(), server.key(), {{church.uid, laptop.join_entry()}});
    REQUIRE(settle({&church, &server, &laptop}));
    CHECK(heard(server).empty());
    // Passed on once a second at most.
    CHECK(wait_until([&] { return heard(church).empty(); }));
}

TEST_CASE("What is waited for goes round among three computers connected to each other once a second at most", "[link]")
{
    std::array<FakeClock, 3> clocks;
    Computer church{"church", "Church PC"};
    Computer server{"server", "Church server"};
    Computer laptop{"laptop", "Laptop"};
    const std::array all{&church, &server, &laptop};
    for (auto* computer : all) {
        computer->link.set_keep_alive(300, 120000);
    }
    const auto founded = put_online(church);
    pair_server(church, server, founded);
    join_library(laptop, church, founded);
    REQUIRE(settle({&church, &server, &laptop}));
    laptop.link.connect_to("127.0.0.1", server.port(), server.key(), {{church.uid, laptop.join_entry()}});
    REQUIRE(wait_until([&] { return laptop.link.peers().size() == 2 && server.link.peers().size() == 2; }));
    REQUIRE(settle({&church, &server, &laptop}));
    // How often one hears that what another waits for changed.
    int changes = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        auto& link = all.at(i)->link;
        clocks.at(i).use_for(link);
        link.shared().waits_heard = [&changes, passes_on = link.shared().waits_heard](const std::string& library) {
            ++changes;
            passes_on(library);
        };
    }
    const auto heard = [&](Computer& c) { return c.link.heard(church.uid).heard.waits; };

    // It takes back what it waits for before the others have passed that on, and waits
    // for something else: each word is one of its own to both.
    using seventhslide::sync::FileCounts;
    for (const auto& waits : {FileCounts{{"church", 9}}, FileCounts(), FileCounts{{"church", 5}}}) {
        laptop.last.waits = waits;
        laptop.changed();
    }
    // No time passes: each hears its three words, and passes one on, though they do not
    // agree yet.
    REQUIRE(settle({&church, &server, &laptop}));
    CHECK(changes <= 3 * 2 + 6);
    CHECK(seventhslide::sync::count_of(heard(church), "church") >= 5);
    CHECK(seventhslide::sync::count_of(heard(server), "church") >= 5);
    for (int second = 0; second < 5; ++second) {
        CAPTURE(second);
        const int before = changes;
        for (auto& clock : clocks) {
            clock.advance(1000);
        }
        for (auto& clock : clocks) {
            REQUIRE(clock.looked());
        }
        REQUIRE(settle({&church, &server, &laptop}));
        // Each to the two others.
        CHECK(changes - before <= 6);
    }
}

TEST_CASE("A have says how many files of each computer a snapshot holds, and how far no change file is to be asked for",
          "[link]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    church.db.exec("UPDATE songs SET key = 'A' WHERE title = 'Amazing Grace'");
    church.sync();
    church.db.exec("UPDATE songs SET key = 'D' WHERE title = 'Amazing Grace'");
    church.snapshot();
    // No other computer is on the list, so it let go of all three as it wrote it.
    church.db.exec("UPDATE songs SET key = 'E' WHERE title = 'Amazing Grace'");
    church.sync();
    church.reread();
    RawPeer raw("raw");
    join_raw(raw, church, founded);
    const auto* have = raw.first("have");
    CHECK(have->at("changes") == nlohmann::json{{"church", 4}});
    CHECK(have->at("dropped") == nlohmann::json{{"church", 3}});
    CHECK(have->at("snapshots") == nlohmann::json::array({nlohmann::json::array({"church", {{"church", 3}}})}));
    // What it says it has is what a sync hears of.
    raw.send({{"type", "have"},
              {"library", church.uid},
              {"changes", {{"church", 3}}},
              {"dropped", {{"church", 2}}},
              {"applied", {{"church", 3}, {machine_of("pew"), 4}}},
              {"snapshots", nlohmann::json::array({one_holding(machine_of("office"), 7)})}});
    REQUIRE(run_until(raw, [&] { return church.link.heard(church.uid).heard.let_go.contains("church"); }));
    const auto heard = church.link.heard(church.uid);
    CHECK(heard.connected);
    CHECK_FALSE(heard.yet_to_say);
    CHECK_FALSE(heard.heard.settled);  // it has a snapshot of use here
    CHECK(heard.heard.let_go == seventhslide::sync::FileCounts{{"church", 2}});
    CHECK(heard.heard.has.at(machine_of("raw"))
          == seventhslide::sync::FileCounts{{"church", 3}, {machine_of("office"), 7}, {machine_of("pew"), 4}});
}

TEST_CASE("A computer that answers and never says what it has is waited for a while, not for good", "[link][hardening]")
{
    FakeClock clock;
    Computer church{"church", "Church PC"};
    clock.use_for(church.link);
    church.link.set_keep_alive(300, 3600 * 1000);
    const auto founded = put_online(church);
    RawPeer raw("raw");
    admit(raw, church, founded);
    // A sync waits to hear it, whatever else it says.
    CHECK(church.link.heard(church.uid).yet_to_say);
    CHECK_FALSE(church.link.settled(church.uid));
    raw.send({{"type", "ping"}});
    REQUIRE(clock.looked());
    CHECK(raw.connected());
    CHECK(church.link.heard(church.uid).yet_to_say);

    int told = 0;
    QObject::connect(&church.link, &Link::heard_from, [&](const std::string&) { ++told; });
    clock.advance(church.link.shared().unanswered_ms);
    REQUIRE(raw.run_until_closed(seventhslide::test::scaled(20000)));
    CHECK_THAT(why(church), ContainsSubstring("did not say what it has"));
    CHECK_FALSE(church.link.heard(church.uid).yet_to_say);
    CHECK(told > 0);  // and the sync goes on
}

TEST_CASE("A sync waits for a computer that connects while this one still reads its own files", "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    const auto founded = put_online(church);
    join_library(laptop, church, founded);
    REQUIRE(settle({&church, &laptop}));
    church.link.peers().front()->close(QStringLiteral("a restart"));
    REQUIRE(wait_until([&] { return church.link.peers().empty() && laptop.link.peers().empty(); }));

    // The church starts again, and is slow to read its folder.
    church.faults->add({.ops = {StoreOp::Read}, .under = "changes/", .times = 1, .fault = Fault::Held});
    church.link.remove_library(church.uid);
    church.share(church.uid);
    REQUIRE(wait_until([&] { return church.faults->held() > 0; }));
    CHECK_FALSE(church.link.heard(church.uid).yet_to_say);
    laptop.link.connect_to("127.0.0.1", church.port(), church.key());
    REQUIRE(wait_until([&] {
        return std::ranges::any_of(church.link.peers(), [&](const auto* p) {
            return p->ready() && p->libraries().contains(church.uid);
        });
    }));
    CHECK(church.link.heard(church.uid).yet_to_say);
    run_events_for(300);
    CHECK(church.link.heard(church.uid).yet_to_say);

    church.faults->let_all();
    REQUIRE(settle({&church, &laptop}));
    const auto heard = church.link.heard(church.uid);
    CHECK_FALSE(heard.yet_to_say);
    CHECK(heard.heard.settled);
    CHECK(count_of(heard.heard.has.at(machine_of("laptop")), "church") == 1);
}

TEST_CASE("A video that cannot be written here holds back no sync, nor the opening of the library", "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    const auto founded = put_online(church);
    // Something stands where the part would go.
    std::filesystem::create_directories(laptop.media / "videos/cd34.mp4.part");
    laptop.link.set_hold_for_media(200);
    join_library(laptop, church, founded);
    REQUIRE(wait_until([&] { return !laptop.link.trouble(church.uid).empty(); }));
    REQUIRE(settle({&church, &laptop}));
    laptop.joins();
    REQUIRE(settle({&church, &laptop}));
    REQUIRE(laptop.missing().size() == 1);
    REQUIRE(wait_until([&] { return !laptop.link.failing(church.uid).empty(); }));
    CHECK(laptop.link.settled(church.uid));
    CHECK(laptop.link.has_all_of(church.uid));
}

TEST_CASE("Two signage machines never connect", "[link][signage]")
{
    Computer church{"church", "Church PC"};
    Computer lobby{"lobby", "Lobby screen"};
    Computer hall{"hall", "Hall screen"};
    const auto founded = put_online(church);
    for (auto* sign : {&lobby, &hall}) {
        join_library(*sign, church, founded, Role::Signage);
        REQUIRE(settle({&church, &lobby, &hall}));
    }
    REQUIRE(lobby.list().find(machine_of("hall")) != nullptr);
    // Nor has one anything of the library to give.
    CHECK_FALSE(church.link.heard(church.uid).connected);
    lobby.closed.clear();
    hall.closed.clear();

    lobby.link.connect_to("127.0.0.1", hall.port(), hall.key());
    REQUIRE(settle({&church, &lobby, &hall}));
    CHECK(std::ranges::none_of(lobby.link.peers(), [&](const auto* p) { return p->key() == hall.key(); }));
    CHECK(std::ranges::none_of(hall.link.peers(), [&](const auto* p) { return p->key() == lobby.key(); }));
    REQUIRE_FALSE(hall.closed.empty());
    CHECK_THAT(hall.closed.back().toStdString(), ContainsSubstring("shares no library"));
}

TEST_CASE("A join entry gets in only the computer it adds, and a stranger hears no name", "[link]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);

    SECTION("someone else's entry, however it was come by")
    {
        RawPeer laptop("laptop");
        const auto entry = laptop.join_entry(church.uid, church.members().invite(Role::Editor, k_expires, founded.admin));
        RawPeer thief("thief");
        REQUIRE(thief.connect_to(church.port()));
        nlohmann::json offered{{"library", church.uid}, {"join", entry}};
        thief.send({{"type", "hello"},
                    {"version", seventhslide::link::k_protocol_version},
                    {"machine", machine_of("thief")},
                    {"libraries", nlohmann::json::array({offered})}});
        REQUIRE(thief.run_until_closed());
        CHECK_THAT(church.closed.back().toStdString(), ContainsSubstring("shares no library"));
    }
    SECTION("its own entry, on its own key")
    {
        RawPeer laptop("laptop");
        REQUIRE(laptop.connect_to(church.port()));
        laptop.hello(church.uid, church.members().invite(Role::Editor, k_expires, founded.admin));
        CHECK(laptop.run_until("have"));
        CHECK(laptop.connected());
    }
    SECTION("a code already used, however it was come by")
    {
        Computer laptop{"laptop", "Laptop"};
        const auto code = church.members().invite(Role::Editor, k_expires, founded.admin);
        join_through(laptop, church.uid, code, church.key(), church.port());
        REQUIRE(settle({&church, &laptop}));
        REQUIRE(church.list().find(machine_of("laptop")) != nullptr);
        church.closed.clear();

        RawPeer late("late");
        REQUIRE(late.connect_to(church.port()));
        late.hello(church.uid, code);
        CHECK(late.run_until_closed());
        REQUIRE_FALSE(church.closed.empty());
        CHECK_THAT(church.closed.back().toStdString(), ContainsSubstring("shares no library"));
        CHECK(late.first("member") == nullptr);
        CHECK(late.first("have") == nullptr);

        // The computer that used it comes back as the member it is.
        CHECK(laptop.link.peer_with(church.key()) != nullptr);
    }
    SECTION("a stranger is told no name, and an invited computer is")
    {
        RawPeer stranger("stranger");
        REQUIRE(stranger.connect_to(church.port()));
        // The church says hello first, once the handshake is done: on a busy
        // computer that can take longer than a moment.
        REQUIRE(stranger.run_until("hello"));
        const auto* hello = stranger.first("hello");
        REQUIRE(hello != nullptr);
        CHECK_FALSE(hello->contains("name"));
        CHECK(hello->at("libraries").empty());

        RawPeer laptop("laptop");
        REQUIRE(laptop.connect_to(church.port()));
        laptop.hello(church.uid, church.members().invite(Role::Editor, k_expires, founded.admin));
        REQUIRE(laptop.run_until("offer"));
        const auto* offer = laptop.first("offer");
        CHECK(offer->value("name", "") == "Church PC");
    }
}

TEST_CASE("Media nobody asked for is let go by, and an expired invite gets no connection",
          "[link]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);

    SECTION("media nobody asked for")
    {
        RawPeer raw("office");
        REQUIRE(raw.connect_to(church.port()));
        raw.hello(church.uid, church.members().invite(Role::Editor, k_expires, founded.admin));
        for (int i = 0; i < 4; ++i) {
            raw.send({{"type", "media"},
                      {"library", church.uid},
                      {"path", "images/filler.png"},
                      {"offset", i * 1024},
                      {"size", 1 << 30},
                      {"last", false}});
            raw.send_bytes(QByteArray(1024, 'x'));
        }
        raw.run({&church});
        CHECK(raw.connected());
        CHECK_FALSE(std::filesystem::exists(church.media / "images/filler.png.part"));
        CHECK_FALSE(church.has_file("images/filler.png"));
    }
    SECTION("an expired invite")
    {
        RawPeer raw("late");
        REQUIRE(raw.connect_to(church.port()));
        raw.hello(church.uid, church.members().invite(Role::Editor, "2000-01-01T00:00:00Z", founded.admin));
        REQUIRE(raw.run_until_closed());
        CHECK_THAT(church.closed.back().toStdString(), ContainsSubstring("shares no library"));
    }
    SECTION("a withdrawn invite")
    {
        auto log = church.members();
        const auto code = log.invite(Role::Editor, k_expires, founded.admin);
        log.withdraw_invite(seventhslide::sync::read_invite(code).invite.id, founded.admin);
        church.reread();
        RawPeer raw("late");
        REQUIRE(raw.connect_to(church.port()));
        raw.hello(church.uid, code);
        REQUIRE(raw.run_until_closed());
        CHECK_THAT(church.closed.back().toStdString(), ContainsSubstring("shares no library"));
    }
}

TEST_CASE("A file stored out of turn leaves no gap behind", "[link]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    const auto founded = put_online(church);
    church.db.exec("UPDATE songs SET key = 'A' WHERE title = 'Amazing Grace'");
    REQUIRE(church.sync().sent.size() == 1);
    church.db.exec("UPDATE songs SET key = 'B' WHERE title = 'Amazing Grace'");
    REQUIRE(church.sync().sent.size() == 1);

    // The laptop has the church's first and third files, not its second.
    for (const auto n : {1, 3}) {
        laptop.store.write(Numbered::Changes, "church", n, church.store.read(Numbered::Changes, "church", n));
    }
    for (const auto& path : {"images/ab12.png", "videos/cd34.mp4", "audio/ef56.mp3"}) {
        laptop.put_file(path, church.file(path));
    }
    join_library(laptop, church, founded);
    REQUIRE(settle({&church, &laptop}));
    CHECK(laptop.store.sequences(Numbered::Changes, "church") == std::vector<std::int64_t>{1, 2, 3});
    CHECK(laptop.joins().files_applied == 3);
    CHECK(laptop.text("SELECT key FROM songs WHERE title = 'Amazing Grace'") == "B");
}

TEST_CASE("A library taken offline while a computer is connected", "[link]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    const auto founded = put_online(church);
    join_library(laptop, church, founded);
    REQUIRE(settle({&church, &laptop}));
    laptop.joins();
    laptop.sync();

    church.link.remove_library(church.uid);
    laptop.db.exec("UPDATE songs SET key = 'D' WHERE title = 'Amazing Grace'");
    REQUIRE(laptop.sync().sent.size() == 1);
    REQUIRE(settle({&church, &laptop}));
    CHECK(church.store.sequences(Numbered::Changes, machine_of("laptop")).empty());
    CHECK(fetches_nothing(church));

    // Put back online, it is offered to the laptop still connected, and
    // catches up.
    church.share(church.uid);
    REQUIRE(settle({&church, &laptop}));
    REQUIRE(church.link.peers().size() == 1);
    CHECK(church.store.sequences(Numbered::Changes, machine_of("laptop")) == std::vector<std::int64_t>{1});
}


namespace {

/// ``n`` songs of 2,000 characters each, about 2 MB a thousand.
void add_songs(Computer& c, int n)
{
    // Uids of their own, not random: where a snapshot's parts are cut hangs
    // on them, so the same songs are cut the same way each run.
    c.db.exec("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < " + std::to_string(n)
              + ") INSERT INTO songs (id, uid, title, lyrics) SELECT 1000 + i, printf('%032x', 1000 + i), "
                "'Hymn ' || i, '[V1]\n' || substr(replace(hex(randomblob(1000)), '0', ' '), 1, 2000) FROM n");
}

}  // namespace

TEST_CASE("A large library's change files and snapshot parts pass in pieces", "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    add_songs(church, 3000);
    const auto founded = put_online(church);
    const auto files = church.store.sequences(Numbered::Changes, "church");
    REQUIRE(files.size() >= 2);
    REQUIRE(church.store.read(Numbered::Changes, "church", 1).size() > seventhslide::link::k_inline_file);
    church.snapshot();
    REQUIRE(std::ranges::any_of(church.store.parts(), [](const seventhslide::sync::PartFile& part) {
        return part.size > seventhslide::link::k_inline_file;
    }));

    // Each part and piece that comes is said, for a join to wait on.
    int coming = 0;
    QObject::connect(&laptop.link, &Link::files_coming, [&](const std::string& uid) {
        CHECK(uid == church.uid);
        ++coming;
    });
    join_library(laptop, church, founded);
    REQUIRE(settle({&church, &laptop}));
    INFO("church: " << why(church) << "; laptop: " << why(laptop));
    CHECK(laptop.refused.empty());
    CHECK(church.refused.empty());
    CHECK(laptop.store.snapshots() == church.store.snapshots());
    CHECK(laptop.store.parts().size() == church.store.parts().size());
    CHECK(coming > static_cast<int>(church.store.parts().size()));
    laptop.joins();
    laptop.sync();
    seventhslide::test::check_same_records(laptop.db, church.db);
}

TEST_CASE("The largest record passes, in a change file and a snapshot part of its own", "[link][hardening]")
{
    using seventhslide::sync::k_largest_store_file;
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    // Lyrics just within the largest record.
    const auto lyrics = static_cast<std::int64_t>(seventhslide::db::k_largest_record) - 400;
    church.db.exec("INSERT INTO songs (id, title, lyrics) VALUES (999, 'Psalm 119', '[V1]\n' || substr(hex(randomblob("
                   + std::to_string(lyrics / 2 + 1) + ")), 1, " + std::to_string(lyrics) + "))");
    const auto founded = put_online(church);
    REQUIRE_FALSE(church.sync().too_large);
    const auto largest = [](const std::vector<std::int64_t>& sizes) { return std::ranges::max(sizes); };
    std::vector<std::int64_t> files{0};
    for (const auto n : church.store.sequences(Numbered::Changes, "church")) {
        files.push_back(static_cast<std::int64_t>(church.store.read(Numbered::Changes, "church", n).size()));
    }
    church.snapshot();
    std::vector<std::int64_t> parts;
    for (const auto& part : church.store.parts()) {
        parts.push_back(part.size);
    }
    REQUIRE(largest(files) > lyrics);
    REQUIRE(largest(parts) > lyrics);
    CHECK(largest(files) <= k_largest_store_file);
    CHECK(largest(parts) <= k_largest_store_file);

    join_library(laptop, church, founded);
    REQUIRE(settle({&church, &laptop}, seventhslide::test::scaled(20000)));
    INFO("church: " << why(church) << "; laptop: " << why(laptop));
    CHECK(laptop.refused.empty());
    CHECK(church.closed.empty());
    CHECK(laptop.store.sequences(Numbered::Changes, "church") == church.store.sequences(Numbered::Changes, "church"));
    CHECK(laptop.store.snapshots() == church.store.snapshots());
    CHECK(laptop.store.parts().size() == church.store.parts().size());
    laptop.joins();
    laptop.sync();
    seventhslide::test::check_same_records(laptop.db, church.db);
}

TEST_CASE("A file too large to pass between computers is not sent, and is said once", "[link][hardening]")
{
    using seventhslide::sync::k_largest_store_file;
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    // One that could only be made by hand, or by a build with another cap.
    const auto n = church.store.sequences(Numbered::Changes, "church").back() + 1;
    church.store.write(Numbered::Changes, "church", n, std::string(static_cast<std::size_t>(k_largest_store_file) + 1, ' '));
    RawPeer raw("raw");
    admit(raw, church, founded);

    const LoggedWarnings logged;
    // Asked for again, as at every sync.
    for (int round = 0; round < 2; ++round) {
        raw.got.clear();
        raw.send({{"type", "want"},
                  {"library", church.uid},
                  {"changes", nlohmann::json::array({nlohmann::json::array({"church", n})})}});
        REQUIRE(raw.run_until("missing", seventhslide::test::scaled(5000)));
        const auto* missing = raw.first("missing");
        CHECK(missing->value("kind", "") == "change");
        CHECK(missing->value("sequence", std::int64_t{0}) == n);
        CHECK(raw.first("change") == nullptr);
        CHECK(raw.first("piece") == nullptr);
    }
    CHECK(raw.connected());
    INFO(logged.all());
    CHECK(logged.count({"change/church/" + std::to_string(n), "is not sent",
                        std::to_string(k_largest_store_file + 1)})
          == 1);
}

namespace {

/// The parts in ``store``, by name.
std::vector<std::string> parts_in(seventhslide::sync::SyncStore& store)
{
    std::vector<std::string> out;
    for (const auto& part : store.parts()) {
        out.push_back(part.sha256);
    }
    return out;
}

/// Send the piece at ``offset`` of ``text``, part ``sha256`` of ``uid``.
void send_piece(RawPeer& raw, const std::string& uid, const std::string& sha256, const std::string& text,
                std::int64_t offset)
{
    const auto size = static_cast<std::int64_t>(text.size());
    const auto n = std::min<std::int64_t>(seventhslide::link::k_max_bytes_frame, size - offset);
    raw.send({{"type", "piece"},
              {"library", uid},
              {"kind", "part"},
              {"sha256", sha256},
              {"offset", offset},
              {"size", size}});
    raw.send_bytes(QByteArray(text.data() + offset, static_cast<qsizetype>(n)));
}

/// Send ``text`` as part ``sha256`` of ``uid``, in pieces as a computer sends one.
void send_part(RawPeer& raw, const std::string& uid, const std::string& sha256, const std::string& text)
{
    const auto size = static_cast<std::int64_t>(text.size());
    for (std::int64_t offset = 0; offset < size; offset += seventhslide::link::k_max_bytes_frame) {
        send_piece(raw, uid, sha256, text, offset);
    }
}

/// The parts every ``want`` ``raw`` got asked for, in turn.
std::vector<std::string> parts_wanted(const RawPeer& raw)
{
    std::vector<std::string> out;
    for (const auto& m : raw.got) {
        if (m.value("type", "") == "want" && m.contains("parts")) {
            for (const auto& sha256 : m.at("parts")) {
                out.push_back(sha256.get<std::string>());
            }
        }
    }
    return out;
}

/// Every media file ``raw`` was asked for, in turn.
std::vector<std::string> media_wanted(const RawPeer& raw)
{
    std::vector<std::string> out;
    for (const auto& m : raw.got) {
        if (m.value("type", "") == "want" && m.contains("media")) {
            for (const auto& file : m.at("media")) {
                out.push_back(file.at("path").get<std::string>());
            }
        }
    }
    return out;
}

/// What the snapshot index ``text`` says, before anything checks it.
nlohmann::json body_of(const std::string& text)
{
    return nlohmann::json::parse(text.substr(text.find('\n') + 1));
}

/// The snapshot whose index says ``body``, as a ``have`` names it: who wrote it, and
/// how many files of each computer it holds.
nlohmann::json as_said(const nlohmann::json& body)
{
    nlohmann::json files = nlohmann::json::object();
    for (const auto& [machine, held] : body.at("files").items()) {
        files[machine] = held.at("count");
    }
    return nlohmann::json::array({body.at("machine"), std::move(files)});
}

/// Its name in a store.
seventhslide::sync::SnapshotName name_in(const nlohmann::json& body)
{
    std::int64_t files = 0;
    for (const auto& held : body.at("files")) {
        files += held.at("count").get<std::int64_t>();
    }
    return {body.at("machine").get<std::string>(), files};
}

/// A library of several snapshot parts on ``church``, with ``laptop`` joined
/// and the two no longer connected, then the church's snapshot: what a
/// computer standing in for another passes on to the laptop (``RawPeer``).
struct SnapshotToPass {
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    MemberLog::Founded founded{songs_online(church)};
    seventhslide::sync::SnapshotName name;
    std::string index;
    std::vector<seventhslide::sync::SnapshotPartRef> parts;

    /// Some 12 MB of songs put online on ``c``.
    static MemberLog::Founded songs_online(Computer& c)
    {
        add_songs(c, 6000);
        return put_online(c);
    }

    SnapshotToPass()
    {
        join_library(laptop, church, founded);
        // 12 MB passed and stored: as long as a slow computer takes, but
        // never so long that ctest stops the test before it can say so.
        const seventhslide::test::Deadline deadline(120000);
        REQUIRE(settle({&church, &laptop}, deadline.left()));
        for (auto* peer : church.link.peers()) {
            peer->close("the laptop went home");
        }
        REQUIRE(settle({&church, &laptop}, deadline.left()));
        church.snapshot();
        name = church.store.snapshots().front();
        index = church.store.read_snapshot(name);
        parts = label_of(church, name).parts;
        REQUIRE(parts.size() >= 2);
        REQUIRE(laptop.store.snapshots().empty());
    }

    /// ``raw``, let in by an invite, says it has the snapshot (or the one whose
    /// index is ``text``), and sends its index when asked. It does not wait for
    /// what the laptop makes of the index: ``parts_asked`` does.
    void offer(RawPeer& raw) { offer(raw, index); }
    void offer(RawPeer& raw, const std::string& text)
    {
        let_in(raw);
        raw.send(have_of(text));
        REQUIRE(raw.run_until("want", seventhslide::test::scaled(20000)));
        const auto* want = raw.first("want");
        REQUIRE(want->at("snapshots").size() == 1);
        send_index(raw, text);
    }
    /// ``raw`` connects to the laptop, let in by an invite.
    void let_in(RawPeer& raw)
    {
        REQUIRE(raw.connect_to(laptop.port()));
        raw.hello(church.uid, church.members().invite(Role::Editor, k_expires, founded.admin));
    }
    /// A ``have`` that says it has the snapshot, or the one whose index is ``text``.
    [[nodiscard]] nlohmann::json have_of(const std::string& text) const
    {
        return {{"type", "have"}, {"library", church.uid}, {"snapshots", nlohmann::json::array({as_said(body_of(text))})}};
    }
    [[nodiscard]] nlohmann::json have_of() const { return have_of(index); }
    void send_index(RawPeer& raw, const std::string& text)
    {
        const auto which = name_in(body_of(text));
        raw.send({{"type", "snapshot"},
                  {"library", church.uid},
                  {"machine", which.machine},
                  {"files", which.files},
                  {"text", text}});
    }
    /// Run until ``raw`` has been asked for ``at_least`` parts, all told,
    /// as long as a slow computer takes to check the index and look for each
    /// part it names: the parts asked for.
    std::vector<std::string> parts_asked(RawPeer& raw, std::size_t at_least = 1)
    {
        REQUIRE(run_until(raw, [&] { return parts_wanted(raw).size() >= at_least; }));
        return parts_wanted(raw);
    }
    /// Send each part ``raw`` is asked for, not ``sent`` already, from the
    /// church's store, until ``done``: whether it came to be (``run_until``).
    bool send_parts_asked(RawPeer& raw, std::set<std::string>& sent, const std::function<bool()>& done)
    {
        return run_until(raw, [&] {
            for (const auto& sha256 : parts_wanted(raw)) {
                if (sent.insert(sha256).second) {
                    send_part(raw, church.uid, sha256, church.store.read_part(sha256));
                }
            }
            return done();
        });
    }
    /// Whether the laptop holds snapshot ``which``, or the snapshot.
    [[nodiscard]] bool stored(const seventhslide::sync::SnapshotName& which)
    {
        const auto here = laptop.store.snapshots();
        return std::ranges::find(here, which) != here.end();
    }
    [[nodiscard]] bool stored() { return stored(name); }
    /// A second snapshot on the church, after an edit: most of its parts are
    /// the first's.
    seventhslide::sync::SnapshotName second_snapshot()
    {
        church.db.exec("UPDATE songs SET key = 'E' WHERE id = 3000");
        REQUIRE(church.sync().sent.size() == 1);
        church.snapshot();
        const auto second = church.store.snapshots().back();
        REQUIRE(second.files > name.files);
        return second;
    }
    /// The snapshot's index with ``change`` made to it, signed by the church.
    std::string forged(const std::function<void(nlohmann::json&)>& change)
    {
        auto body = body_of(index);
        change(body);
        return seventhslide::sync::sign_file(seventhslide::sync::snapshot_file_name(church.uid, name_in(body)),
                                             body.dump(), church.me.key);
    }
    std::string part_text(std::size_t n) { return church.store.read_part(parts.at(n).sha256); }
    /// How many times ``raw`` was asked for a snapshot, once the laptop has
    /// answered a want ``raw`` sends now: all it sent before that answer has
    /// come by then, on the same connection.
    int snapshots_asked(RawPeer& raw)
    {
        const auto before = raw.got.size();
        raw.want_entries(church.uid, {founding_of(church)});
        REQUIRE(run_until(raw, [&] {
            return std::ranges::any_of(raw.got | std::views::drop(before),
                                       [](const nlohmann::json& m) { return m.value("type", "") == "member"; });
        }));
        return static_cast<int>(std::ranges::count_if(raw.got, [](const nlohmann::json& m) {
            return m.value("type", "") == "want" && m.contains("snapshots") && !m.at("snapshots").empty();
        }));
    }
};

}  // namespace

TEST_CASE("A snapshot is stored once its parts are; a bad part is blamed on its sender, the rest comes from another",
          "[link]")
{
    SnapshotToPass s;
    RawPeer bad("office");
    s.offer(bad);
    // It asks for the parts it has not got, a few at a time.
    const auto at_once = std::min<std::size_t>(s.parts.size(), seventhslide::link::k_parts_at_once);
    const auto asked = s.parts_asked(bad, at_once);
    REQUIRE(asked.size() == at_once);
    const auto first = std::ranges::find(s.parts, asked[0], &seventhslide::sync::SnapshotPartRef::sha256)
                       - s.parts.begin();
    const auto second = std::ranges::find(s.parts, asked[1], &seventhslide::sync::SnapshotPartRef::sha256)
                        - s.parts.begin();
    send_part(bad, s.church.uid, asked[0], s.part_text(static_cast<std::size_t>(first)));
    REQUIRE(run_until(bad, [&] { return !s.laptop.store.parts().empty(); }));
    bad.run({&s.laptop});
    // A part is kept as it comes; the snapshot is not, while one is missing.
    CHECK(parts_in(s.laptop.store) == std::vector<std::string>{asked[0]});
    CHECK(s.laptop.store.snapshots().empty());
    CHECK(s.laptop.link.busy());
    CHECK(s.laptop.refused.empty());

    // The next is not what it names: the sender is blamed, and the snapshot
    // let go of there.
    auto damaged = s.part_text(static_cast<std::size_t>(second));
    damaged[damaged.size() / 2] ^= 1;
    send_part(bad, s.church.uid, asked[1], damaged);
    REQUIRE(run_until(bad, [&] { return !s.laptop.refused.empty(); }));
    bad.run({&s.laptop});
    REQUIRE(s.laptop.refused.size() == 1);
    CHECK_THAT(s.laptop.refused.front().toStdString(), ContainsSubstring("not the one its name says"));
    CHECK(s.laptop.store.snapshots().empty());
    CHECK(parts_in(s.laptop.store) == std::vector<std::string>{asked[0]});

    // Another has it: only the parts still missing are asked of it.
    RawPeer good("pew");
    s.offer(good);
    std::set<std::string> sent;
    CHECK(s.send_parts_asked(good, sent, [&] { return s.stored(); }));
    CHECK_FALSE(sent.contains(asked[0]));
    CHECK(s.laptop.store.snapshots() == std::vector<seventhslide::sync::SnapshotName>{s.name});
    CHECK(parts_in(s.laptop.store).size() == s.parts.size());
    CHECK(s.laptop.refused.size() == 1);
    CHECK_NOTHROW(read_whole(s.laptop, s.name));
}

TEST_CASE("What came of a part let go of part way is let go of too, and the part comes whole later",
          "[link][hardening]")
{
    SnapshotToPass s;
    RawPeer raw("office");
    s.offer(raw);
    const auto asked = s.parts_asked(raw, 2);
    const auto text = [&](const std::string& sha256) { return s.church.store.read_part(sha256); };
    const auto big = std::ranges::find_if(asked, [&](const std::string& sha256) {
        return static_cast<std::int64_t>(text(sha256).size()) > seventhslide::link::k_max_bytes_frame;
    });
    REQUIRE(big != asked.end());
    const auto other = *big == asked[0] ? asked[1] : asked[0];
    const auto whole = text(*big);
    const auto size = static_cast<std::int64_t>(whole.size());
    const auto piece = [&](std::int64_t offset) { send_piece(raw, s.church.uid, *big, whole, offset); };

    // The first piece of one; then another, damaged: the snapshot is let go
    // of there, and with it the rest of the first as it comes.
    piece(0);
    auto damaged = text(other);
    damaged[damaged.size() / 2] ^= 1;
    send_part(raw, s.church.uid, other, damaged);
    REQUIRE(run_until(raw, [&] { return !s.laptop.refused.empty(); }));
    for (auto offset = seventhslide::link::k_max_bytes_frame; offset < size; offset += seventhslide::link::k_max_bytes_frame) {
        piece(offset);
    }
    raw.run({&s.laptop});
    REQUIRE(s.laptop.refused.size() == 1);
    CHECK(s.laptop.store.parts().empty());

    // Said again, and fetched again: the first comes whole from its start.
    raw.got.clear();
    raw.send(s.have_of());
    REQUIRE(raw.run_until("want"));
    s.send_index(raw, s.index);
    std::set<std::string> sent;
    CHECK(s.send_parts_asked(raw, sent, [&] { return s.stored(); }));
    CHECK(sent.contains(*big));
    INFO(s.laptop.refused.back().toStdString());
    CHECK(s.laptop.refused.size() == 1);
    CHECK(s.laptop.store.snapshots() == std::vector<seventhslide::sync::SnapshotName>{s.name});
}

TEST_CASE("A snapshot is not taken while the disk has no room for its parts", "[link]")
{
    FakeClock clock;
    SnapshotToPass s;
    clock.use_for(s.laptop.link);
    s.laptop.link.set_keep_alive(300, 120000);
    std::atomic<std::int64_t> free{1000 * 1000};
    s.laptop.link.shared().free_space = [&free](const std::filesystem::path&) { return free.load(); };
    RawPeer raw("office");
    s.offer(raw);
    // Not taken, and said why: this computer's trouble, not the sender's.
    REQUIRE(seventhslide::test::wait_until([&] { return !s.laptop.troubles.empty(); },
                                           seventhslide::test::scaled(20000)));
    REQUIRE(s.laptop.troubles.size() == 1);
    CHECK_THAT(s.laptop.troubles.front().toStdString(), ContainsSubstring("not room for it"));
    CHECK(s.laptop.refused.empty());
    // Not asked for again when they next say what they have: that makes no
    // room. Nor is any part asked for, then or since.
    free = std::int64_t{1} << 40;
    const auto before = raw.got.size();
    raw.send(s.have_of());
    raw.run({&s.laptop});
    CHECK(std::ranges::none_of(raw.got | std::views::drop(before),
                               [](const nlohmann::json& m) { return m.value("type", "") == "want"; }));
    CHECK(parts_wanted(raw).empty());
    CHECK(s.laptop.store.parts().empty());
    // A while after, it is.
    raw.got.clear();
    clock.advance(s.laptop.link.shared().unanswered_ms);
    REQUIRE(raw.run_until("want"));
    CHECK(raw.first("want")->at("snapshots").size() == 1);
    CHECK(s.laptop.link.trouble(s.church.uid).empty());
}

TEST_CASE("A second snapshot sends only the parts that changed", "[link]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    add_songs(church, 6000);
    const auto founded = put_online(church);
    join_library(laptop, church, founded);
    REQUIRE(settle({&church, &laptop}));
    church.snapshot();
    church.changed();
    REQUIRE(settle({&church, &laptop}));
    const auto first = church.store.snapshots().front();
    REQUIRE(laptop.store.snapshots() == std::vector<seventhslide::sync::SnapshotName>{first});
    const auto before = label_of(church, first).parts;

    church.db.exec("UPDATE songs SET key = 'E' WHERE id = 3000");
    REQUIRE(church.sync().sent.size() == 1);
    church.snapshot();
    const auto second = church.store.snapshots().back();
    const auto after = label_of(church, second).parts;
    // The parts both name go from the church: one asked for would not come,
    // and the snapshot would not be taken.
    std::size_t shared = 0;
    for (const auto& part : after) {
        if (std::ranges::find(before, part) != before.end()) {
            REQUIRE(church.store.remove_part(part.sha256, std::filesystem::file_time_type::max()));
            ++shared;
        }
    }
    REQUIRE(shared >= 1);
    church.changed();
    REQUIRE(settle({&church, &laptop}));
    INFO("church: " << why(church) << "; laptop: " << why(laptop));
    CHECK(laptop.refused.empty());
    CHECK(church.refused.empty());
    const auto here = laptop.store.snapshots();
    CHECK(std::ranges::find(here, second) != here.end());
}

TEST_CASE("A viewer stores a snapshot and its parts, and passes them on", "[link]")
{
    Computer church{"church", "Church PC"};
    Computer server{"server", "Church server"};
    Computer laptop{"laptop", "Laptop"};
    add_songs(church, 3000);
    const auto founded = put_online(church);
    church.snapshot();
    pair_server(church, server, founded);
    CHECK(server.store.snapshots() == church.store.snapshots());
    CHECK(parts_in(server.store) == parts_in(church.store));

    // The laptop joins through the server alone.
    join_through(laptop, church.uid, church.members().invite(Role::Editor, k_expires, founded.admin),
                 server.key(), server.port());
    REQUIRE(settle({&church, &server, &laptop}));
    INFO("server: " << why(server) << "; laptop: " << why(laptop));
    INFO("laptop refused: " << (laptop.refused.empty() ? std::string() : laptop.refused.front().toStdString()));
    CHECK(laptop.link.peers().size() == 1);
    CHECK(laptop.store.snapshots() == church.store.snapshots());
    CHECK(parts_in(laptop.store) == parts_in(church.store));
    CHECK(laptop.refused.empty());
    laptop.joins();
    CHECK(laptop.sync().files_applied == 0);  // the snapshot held it all
    seventhslide::test::check_same_records(laptop.db, church.db);
}

TEST_CASE("A snapshot's parts are asked for at once, not behind the media asked for", "[link]")
{
    SnapshotToPass s;
    // The laptop misses a long video, asked of the computer that offers the
    // snapshot, which never sends it.
    const seventhslide::db::MediaDigest video{"videos/long.mp4", 500 * 1000 * 1000, std::string(64, 'a'), {}};
    s.laptop.link.add_library({s.church.uid, s.laptop.me.machine, s.laptop.shared_store, s.laptop.media, s.laptop.pieces,
                               [video] { return std::vector<seventhslide::db::MediaDigest>{video}; }, {}, {}});
    RawPeer raw("office");
    s.offer(raw);
    REQUIRE(run_until(raw, [&] { return !media_wanted(raw).empty(); }));
    const auto parts = std::min(s.parts.size(), seventhslide::link::k_parts_at_once);
    CHECK(s.parts_asked(raw, parts).size() == parts);
}

TEST_CASE("Only the newest snapshot another computer has is fetched, one at a time", "[link]")
{
    SnapshotToPass s;
    RawPeer raw("office");
    s.let_in(raw);
    // An older one beside it is not asked for.
    raw.send({{"type", "have"},
              {"library", s.church.uid},
              {"snapshots", nlohmann::json::array({one_holding("church", s.name.files - 1), as_said(body_of(s.index))})}});
    REQUIRE(raw.run_until("want"));
    const auto* want = raw.first("want");
    CHECK(want->at("snapshots") == nlohmann::json::array({nlohmann::json::array({s.name.machine, s.name.files})}));
    s.send_index(raw, s.index);
    s.parts_asked(raw);

    // A newer one is not asked for while that one waits for its parts.
    raw.got.clear();
    raw.send({{"type", "have"},
              {"library", s.church.uid},
              {"snapshots", nlohmann::json::array({one_holding("church", s.name.files + 5)})}});
    raw.run({&s.laptop});
    for (const auto& m : raw.got) {
        if (m.value("type", "") == "want") {
            CHECK(m.value("snapshots", nlohmann::json::array()).empty());
        }
    }
}

TEST_CASE("A snapshot waiting for its parts is let go of once one that holds all it does is stored", "[link]")
{
    SnapshotToPass s;
    // Nothing goes unanswered, or quiet, for long enough to let it go: only
    // the newer snapshot can.
    s.laptop.link.shared().unanswered_ms = 3600 * 1000;
    s.laptop.link.set_keep_alive(s.laptop.link.shared().ping_ms, 3600 * 1000);
    RawPeer raw("office");
    s.offer(raw);
    // Its index checked, its parts are asked for.
    s.parts_asked(raw);
    // A newer one comes another way, whole.
    const auto second = s.second_snapshot();
    for (const auto& part : label_of(s.church, second).parts) {
        s.laptop.store.write_part(part.sha256, s.church.store.read_part(part.sha256));
    }
    s.laptop.store.write_snapshot(second, s.church.store.read_snapshot(second));
    s.laptop.changed(s.church.uid);
    // Nothing more is waited for, however long a busy computer takes to see so.
    CHECK(settle_while([&] { return s.laptop.link.busy(); }, seventhslide::test::scaled(20000)));
    CHECK_FALSE(s.stored());
    CHECK(fetches_nothing(s.laptop));
}

TEST_CASE("A snapshot naming more parts than any library has is refused", "[link][hardening]")
{
    SnapshotToPass s;
    const auto index = s.forged([](nlohmann::json& body) {
        auto& parts = body.at("parts");
        while (parts.size() <= seventhslide::sync::k_most_snapshot_parts) {
            parts.push_back({{"sha256", seventhslide::crypto::sha256_hex(std::to_string(parts.size()))}, {"size", 1}});
        }
    });
    RawPeer raw("office");
    s.offer(raw, index);
    REQUIRE(seventhslide::test::wait_until([&] { return !s.laptop.refused.empty(); },
                                           seventhslide::test::scaled(20000)));
    REQUIRE(s.laptop.refused.size() == 1);
    CHECK_THAT(s.laptop.refused.front().toStdString(), ContainsSubstring("more parts than a snapshot has"));
    CHECK(s.snapshots_asked(raw) == 1);
    // Answered after the refusal, in turn: no part was asked for before it.
    CHECK(parts_wanted(raw).empty());
}

TEST_CASE("A snapshot counting a computer not known here waits, and is not asked for again meanwhile",
          "[link][hardening]")
{
    SnapshotToPass s;
    const auto index = s.forged([](nlohmann::json& body) {
        auto& files = body.at("files");
        auto nobody = files.at("church");
        nobody["count"] = 1;
        nobody.erase("built_on");
        files["nobody"] = std::move(nobody);
    });
    RawPeer raw("office");
    s.offer(raw, index);
    REQUIRE(seventhslide::test::wait_until([&] { return !s.laptop.not_yet.empty(); },
                                           seventhslide::test::scaled(20000)));
    CHECK_THAT(s.laptop.not_yet.back().toStdString(), ContainsSubstring("a computer this one does not know"));
    // Not yet is no one's fault: nothing is refused.
    CHECK(s.laptop.refused.empty());
    CHECK(s.snapshots_asked(raw) == 1);
}

TEST_CASE("A part not of the size its snapshot names is blamed on its sender", "[link][hardening]")
{
    SnapshotToPass s;
    // The index says a large part is of one byte, as if to pass the disk's
    // room; the part itself is what its hash names.
    const auto big = std::ranges::find_if(s.parts, [](const seventhslide::sync::SnapshotPartRef& part) {
        return part.size > seventhslide::link::k_max_bytes_frame;
    });
    REQUIRE(big != s.parts.end());
    const auto lied = big->sha256;
    const auto index = s.forged([&](nlohmann::json& body) {
        for (auto& part : body.at("parts")) {
            if (part.at("sha256") == lied) {
                part["size"] = 1;
            }
        }
    });
    RawPeer raw("office");
    s.offer(raw, index);
    std::set<std::string> sent;
    s.send_parts_asked(raw, sent, [&] { return sent.contains(lied) || s.stored(); });
    REQUIRE(sent.contains(lied));
    // The laptop reads the part through and checks it before it refuses,
    // which on a busy computer can take longer than a moment.
    REQUIRE(run_until(raw, [&] { return !s.laptop.refused.empty(); }));
    CHECK_THAT(s.laptop.refused.back().toStdString(), ContainsSubstring("not of the size its snapshot names"));
    // Nor kept a while after.
    raw.run({&s.laptop}, 1000);
    const auto here = parts_in(s.laptop.store);
    CHECK(std::ranges::find(here, lied) == here.end());
    CHECK_FALSE(s.stored());
}

TEST_CASE("A part gone from the store before its snapshot is stored is fetched again", "[link]")
{
    SnapshotToPass s;
    // One part is here when the index comes; it is let go of before the
    // rest have come.
    const auto kept = s.parts.front().sha256;
    s.laptop.store.write_part(kept, s.church.store.read_part(kept));
    RawPeer raw("office");
    s.offer(raw);
    const auto asked = s.parts_asked(raw);
    REQUIRE(std::ranges::find(asked, kept) == asked.end());
    REQUIRE(s.laptop.store.remove_part(kept, std::filesystem::file_time_type::max()));
    std::set<std::string> sent;
    s.send_parts_asked(raw, sent, [&] { return s.stored(); });
    CHECK(sent.contains(kept));
    REQUIRE(s.stored());
    CHECK(parts_in(s.laptop.store).size() == s.parts.size());
    CHECK_NOTHROW(read_whole(s.laptop, s.name));
}

TEST_CASE("A part two connections' snapshots share comes once, and is not missed where it came", "[link]")
{
    SnapshotToPass s;
    const auto second = s.second_snapshot();
    const auto second_index = s.church.store.read_snapshot(second);
    std::set<std::string> shared;
    for (const auto& part : label_of(s.church, second).parts) {
        if (std::ranges::find(s.parts, part) != s.parts.end()) {
            shared.insert(part.sha256);
        }
    }
    REQUIRE(shared.size() >= 2);
    RawPeer office("office");
    s.offer(office);
    RawPeer pew("pew");
    s.offer(pew, second_index);
    s.parts_asked(pew);

    // The first snapshot comes whole through one.
    std::set<std::string> sent;
    s.send_parts_asked(office, sent, [&] { return s.stored(); });
    REQUIRE(s.stored());

    // The other is asked for none of its parts that came, and says it has
    // not got those asked before: its snapshot still comes.
    pew.run({&s.laptop});
    const auto asked_before = parts_wanted(pew).size();
    std::set<std::string> answered;
    const auto came = run_until(pew, [&] {
        for (const auto& sha256 : parts_wanted(pew)) {
            if (!answered.insert(sha256).second) {
                continue;
            }
            if (shared.contains(sha256)) {
                pew.send({{"type", "missing"}, {"library", s.church.uid}, {"kind", "part"}, {"sha256", sha256}});
            } else {
                send_part(pew, s.church.uid, sha256, s.church.store.read_part(sha256));
            }
        }
        return s.stored(second);
    });
    INFO("laptop: " << why(s.laptop));
    CHECK(s.laptop.refused.empty());
    CHECK(came);
    const auto asked = parts_wanted(pew);
    for (auto i = asked_before; i < asked.size(); ++i) {
        CHECK_FALSE(shared.contains(asked[i]));
    }
}

TEST_CASE("A part the sender has not got lets its snapshot go there, for another to send", "[link]")
{
    SnapshotToPass s;
    // Nothing goes unanswered, or quiet, for long enough to let it go: only
    // the part said missing can.
    s.laptop.link.shared().unanswered_ms = 3600 * 1000;
    s.laptop.link.set_keep_alive(s.laptop.link.shared().ping_ms, 3600 * 1000);
    RawPeer office("office");
    s.offer(office);
    const auto asked = s.parts_asked(office);
    office.send({{"type", "missing"}, {"library", s.church.uid}, {"kind", "part"}, {"sha256", asked[0]}});
    office.run({&s.laptop});
    CHECK(s.laptop.refused.empty());  // nothing bad came
    // Not asked of it again until it next says what it has.
    office.got.clear();
    office.run({&s.laptop}, 1000);
    CHECK(parts_wanted(office).empty());
    CHECK(settle_while([&] { return s.laptop.link.busy(); }, seventhslide::test::scaled(20000)));

    RawPeer pew("pew");
    s.offer(pew);
    std::set<std::string> sent;
    s.send_parts_asked(pew, sent, [&] { return s.stored(); });
    CHECK(sent.contains(asked[0]));
    CHECK(s.stored());
}

TEST_CASE("A part this computer cannot write is not blamed on its sender", "[link]")
{
    FakeClock clock;
    SnapshotToPass s;
    clock.use_for(s.laptop.link);
    s.laptop.link.set_keep_alive(300, 120000);
    // Where parts go is a file in the way.
    const auto parts = s.laptop.root.path / "sync" / "snapshot_parts";
    std::filesystem::remove_all(parts);
    std::ofstream(parts) << "in the way";
    RawPeer raw("office");
    s.offer(raw);
    const auto asked = s.parts_asked(raw);
    const auto n = std::ranges::find(s.parts, asked[0], &seventhslide::sync::SnapshotPartRef::sha256) - s.parts.begin();
    send_part(raw, s.church.uid, asked[0], s.part_text(static_cast<std::size_t>(n)));
    REQUIRE(run_until(raw, [&] { return !s.laptop.troubles.empty(); }));
    CHECK_THAT(s.laptop.troubles.front().toStdString(), ContainsSubstring("could not be written"));
    CHECK(s.laptop.refused.empty());
    CHECK_FALSE(s.stored());
    // Its own trouble: not asked again when the sender next says what it has,
    // as one the sender spoiled would be, but a while after.
    raw.got.clear();
    raw.send(s.have_of());
    raw.run({&s.laptop}, 1000);
    for (const auto& m : raw.got) {
        if (m.value("type", "") == "want") {
            CHECK(m.value("snapshots", nlohmann::json::array()).empty());
        }
    }
    clock.advance(s.laptop.link.shared().unanswered_ms);
    REQUIRE(run_until(raw, [&] {
        return std::ranges::any_of(raw.got, [](const nlohmann::json& m) {
            return m.value("type", "") == "want" && !m.value("snapshots", nlohmann::json::array()).empty();
        });
    }));
}

TEST_CASE("A part that is damaged or cannot be read where it is sent from is set aside there, and said missing",
          "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    add_songs(church, 3000);
    const auto founded = put_online(church);
    church.snapshot();
    const auto sha256 = church.store.parts().front().sha256;
    const auto file = church.root.path / "sync" / "snapshot_parts" / (sha256 + ".json");
    SECTION("damaged")
    {
        auto text = church.store.read_part(sha256);
        text[text.size() / 2] ^= 1;
        std::ofstream(file, std::ios::binary) << text;
    }
    SECTION("cannot be read")
    {
        std::filesystem::remove(file);
        std::filesystem::create_directory(file);
    }
    RawPeer raw("office");
    admit(raw, church, founded);
    raw.got.clear();
    raw.send({{"type", "want"}, {"library", church.uid}, {"parts", nlohmann::json::array({sha256})}});
    REQUIRE(raw.run_until("missing", seventhslide::test::scaled(5000)));
    const auto* missing = raw.first("missing");
    CHECK(missing->value("kind", "") == "part");
    CHECK(missing->value("sha256", "") == sha256);
    CHECK(raw.first("part") == nullptr);
    CHECK(raw.first("piece") == nullptr);
    CHECK_FALSE(std::filesystem::exists(file));
}

TEST_CASE("A part sent again while it is checked and written is written once", "[link][hardening]")
{
    SnapshotToPass s;
    // The link's store alone, which the engine does not use.
    const auto counting = std::make_shared<FaultStore>(s.laptop.root.path / "sync");
    s.laptop.link.add_library({s.church.uid, s.laptop.me.machine, counting, s.laptop.media, s.laptop.pieces, {}, {}, {}});
    RawPeer raw("office");
    s.offer(raw);
    const auto asked = s.parts_asked(raw, 2);
    for (int i = 0; i < 5; ++i) {
        send_part(raw, s.church.uid, asked[0], s.church.store.read_part(asked[0]));
    }
    // Another after them: once it is written, so is what came before, in turn.
    send_part(raw, s.church.uid, asked[1], s.church.store.read_part(asked[1]));
    REQUIRE(run_until(raw, [&] {
        const auto here = parts_in(s.laptop.store);
        return std::ranges::find(here, asked[1]) != here.end();
    }));
    CHECK(counting->plan().calls(StoreOp::WritePart) == 2);
    CHECK(raw.connected());
}

TEST_CASE("A snapshot's parts another connection was fetching when it paused or closed come through this one",
          "[link]")
{
    const bool pauses = GENERATE(true, false);
    INFO((pauses ? "paused" : "closed"));
    SnapshotToPass s;
    RawPeer office("office");
    s.offer(office);
    const auto asked = s.parts_asked(office);
    send_part(office, s.church.uid, asked[0], s.church.store.read_part(asked[0]));
    REQUIRE(run_until(office, [&] { return !s.laptop.store.parts().empty(); }));

    // Another has it too; while the first fetches it, it is not asked for.
    RawPeer pew("pew");
    s.let_in(pew);
    pew.send(s.have_of());
    pew.run({&s.laptop});
    for (const auto& m : pew.got) {
        if (m.value("type", "") == "want") {
            REQUIRE(m.value("snapshots", nlohmann::json::array()).empty());
        }
    }
    if (pauses) {
        office.send({{"type", "pause"}, {"paused", true}});
        office.run({&s.laptop});
    } else {
        office.socket.abort();
    }
    pew.got.clear();
    REQUIRE(run_until(pew, [&] { return pew.first("want") != nullptr; }));
    REQUIRE(pew.first("want")->at("snapshots").size() == 1);
    s.send_index(pew, s.index);
    std::set<std::string> sent;
    s.send_parts_asked(pew, sent, [&] { return s.stored(); });
    CHECK(s.stored());
    CHECK_FALSE(sent.contains(asked[0]));  // here already
    CHECK(s.laptop.refused.empty());
}

TEST_CASE("A snapshot whose sender sends no part for a while is fetched from another", "[link]")
{
    // Time is the test's: however slow this computer runs, only the quiet
    // end's time runs out, and only when the test says.
    FakeClock clock;
    SnapshotToPass s;
    clock.use_for(s.laptop.link);
    s.laptop.link.set_keep_alive(300, 120000);
    RawPeer quiet("office");
    s.offer(quiet);
    s.parts_asked(quiet);
    RawPeer pew("pew");
    s.let_in(pew);
    pew.send(s.have_of());
    pew.run({&s.laptop});
    REQUIRE(std::ranges::none_of(pew.got, [](const nlohmann::json& m) {
        return m.value("type", "") == "want" && !m.value("snapshots", nlohmann::json::array()).empty();
    }));
    // Seen asked, then nothing of it for as long as the quiet end has.
    REQUIRE(clock.looked());
    clock.advance(s.laptop.link.shared().unanswered_ms);
    pew.got.clear();
    REQUIRE(run_until(pew, [&] { return pew.first("want") != nullptr; }));
    REQUIRE(pew.first("want")->at("snapshots").size() == 1);
    s.send_index(pew, s.index);
    std::set<std::string> sent;
    s.send_parts_asked(pew, sent, [&] { return s.stored(); });
    CHECK(s.stored());
    CHECK(s.laptop.refused.empty());
}


TEST_CASE("No message is longer than a change file sent whole makes one", "[link][hardening]")
{
    using seventhslide::link::k_inline_file;
    using seventhslide::link::k_max_bytes_frame;
    using seventhslide::link::k_max_json_frame;
    // The longest a change file sent whole can make its message: every byte
    // written as six, and the longest names there are.
    const nlohmann::json change{{"type", "change"},
                                {"library", std::string(32, 'a')},
                                {"machine", std::string(64, 'm')},
                                {"sequence", std::int64_t{1} << 62},
                                {"text", std::string(static_cast<std::size_t>(k_inline_file), '\x01')}};
    CHECK(static_cast<std::int64_t>(seventhslide::link::encode_message(change).size()) - 5 <= k_max_json_frame);

    seventhslide::link::FrameReader reader;
    SECTION("a message as long as one may be is taken")
    {
        reader.feed(frame_head(k_max_json_frame) + QByteArray(static_cast<qsizetype>(k_max_json_frame), ' '));
        const auto frame = reader.next();
        REQUIRE(frame);
        CHECK(frame->payload.size() == k_max_json_frame);
    }
    SECTION("one a byte longer is not")
    {
        reader.feed(frame_head(k_max_json_frame + 1));
        CHECK_THROWS_AS(reader.next(), std::runtime_error);
    }
    SECTION("nor a bytes frame longer than a piece")
    {
        reader.feed(frame_head(k_max_bytes_frame + 1, 1));
        CHECK_THROWS_AS(reader.next(), std::runtime_error);
    }
}

TEST_CASE("Many frames come out of one large buffer whole and in order", "[link]")
{
    using seventhslide::link::encode_bytes;
    using seventhslide::link::encode_message;
    constexpr int count = 20000;
    QByteArray all;
    for (int i = 0; i < count; ++i) {
        all += i % 3 == 0 ? encode_bytes(QByteArray(i % 97, static_cast<char>(i))) : encode_message({{"n", i}});
    }
    // Most of it in one feed, the last frame cut in two, then the rest in odd
    // pieces between reads, so what is left over is kept across each feed.
    const qsizetype first = all.size() - 7;
    seventhslide::link::FrameReader reader;
    reader.feed(all.first(first));
    int taken = 0;
    const auto take_all = [&] {
        while (auto frame = reader.next()) {
            if (taken % 3 == 0) {
                REQUIRE(frame->bytes);
                REQUIRE(frame->payload == QByteArray(taken % 97, static_cast<char>(taken)));
            } else {
                REQUIRE_FALSE(frame->bytes);
                REQUIRE(nlohmann::json::parse(frame->payload.toStdString()) == nlohmann::json{{"n", taken}});
            }
            ++taken;
        }
    };
    take_all();
    CHECK(taken == count - 1);
    for (qsizetype at = first; at < all.size(); at += 3) {
        reader.feed(all.sliced(at, std::min<qsizetype>(3, all.size() - at)));
        take_all();
    }
    CHECK(taken == count);
    CHECK_FALSE(reader.next());

    // A reader drained to its last byte goes on as a new one would.
    reader.feed(encode_message({{"n", 1}}) + encode_message({{"n", 2}}).first(3));
    REQUIRE(reader.next());
    CHECK_FALSE(reader.next());
    reader.feed(encode_message({{"n", 2}}).sliced(3));
    const auto last = reader.next();
    REQUIRE(last);
    CHECK(nlohmann::json::parse(last->payload.toStdString()) == nlohmann::json{{"n", 2}});
}

TEST_CASE("A computer takes no more in pieces at once than one file may be", "[link][hardening]")
{
    using seventhslide::sync::k_largest_store_file;
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    RawPeer raw("raw");
    admit(raw, church, founded);
    // A snapshot newer than any the church has, and a change file of its own
    // past its last: it asks for both.
    const auto next = church.store.sequences(Numbered::Changes, "church").back() + 1;
    raw.send({{"type", "have"},
              {"library", church.uid},
              {"changes", {{"church", next}}},
              {"snapshots", nlohmann::json::array({one_holding(machine_of("raw"), 1000)})}});
    REQUIRE(raw.run_until("want"));
    const auto* want = raw.first("want");
    REQUIRE(want->at("snapshots").size() == 1);
    REQUIRE(want->at("changes").size() == 1);
    // One that ``closes`` the connection is waited on until it has; one that
    // must not is given a moment to.
    const auto piece = [&](std::int64_t number, std::int64_t size, bool closes = false) {
        const bool snapshot = number == 1000;
        raw.send({{"type", "piece"},
                  {"library", church.uid},
                  {"kind", snapshot ? "snapshot" : "change"},
                  {"machine", snapshot ? machine_of("raw") : "church"},
                  {"number", number},
                  {"offset", 0},
                  {"size", size}});
        raw.send_bytes(QByteArray(static_cast<qsizetype>(seventhslide::link::k_max_bytes_frame), '{'));
        if (closes) {
            REQUIRE(raw.run_until_closed());
        } else {
            raw.run({&church});
        }
    };

    SECTION("one larger than any sent in pieces")
    {
        const LoggedWarnings logged;
        piece(1000, k_largest_store_file + 1, true);
        REQUIRE_FALSE(church.closed.empty());
        CHECK_THAT(church.closed.back().toStdString(), ContainsSubstring("larger than any sent in pieces"));
        // Said, with what it was and its size.
        INFO(logged.all());
        CHECK(logged.count({"Raw sent", "snapshot/" + machine_of("raw") + "/1000",
                            std::to_string(k_largest_store_file + 1)}) == 1);
    }
    // What the first holds so far and the second whole: one file's worth, or
    // a byte more.
    SECTION("one as large as may be, then another that fits beside what came of it")
    {
        piece(1000, k_largest_store_file);
        REQUIRE(raw.connected());
        piece(next, k_largest_store_file - seventhslide::link::k_max_bytes_frame);
        CHECK(raw.connected());
    }
    SECTION("one as large as may be, then another a byte too large beside it")
    {
        piece(1000, k_largest_store_file);
        REQUIRE(raw.connected());
        const LoggedWarnings logged;
        piece(next, k_largest_store_file - seventhslide::link::k_max_bytes_frame + 1, true);
        REQUIRE_FALSE(church.closed.empty());
        CHECK_THAT(church.closed.back().toStdString(), ContainsSubstring("more of files in pieces"));
        INFO(logged.all());
        CHECK(logged.count({"Raw sent", "change/church/" + std::to_string(next), "beside"}) == 1);
    }
}

TEST_CASE("A computer that sends a file too large is said once, whatever size it says", "[link][hardening]")
{
    using seventhslide::sync::k_largest_store_file;
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    const LoggedWarnings logged;
    // Once reconnected, it may send it again, of another size.
    for (const auto size : {k_largest_store_file + 1, k_largest_store_file + 2}) {
        RawPeer raw("raw");
        REQUIRE(raw.connect_to(church.port()));
        raw.hello(church.uid, church.members().invite(Role::Editor, k_expires, founded.admin));
        raw.send({{"type", "have"},
                  {"library", church.uid},
                  {"snapshots", nlohmann::json::array({one_holding(machine_of("raw"), 1000)})}});
        REQUIRE(raw.run_until("want"));
        const auto* want = raw.first("want");
        REQUIRE(want->at("snapshots").size() == 1);
        raw.send({{"type", "piece"},
                  {"library", church.uid},
                  {"kind", "snapshot"},
                  {"machine", machine_of("raw")},
                  {"number", 1000},
                  {"offset", 0},
                  {"size", size}});
        raw.send_bytes(QByteArray(static_cast<qsizetype>(seventhslide::link::k_max_bytes_frame), '{'));
        REQUIRE(raw.run_until_closed());
    }
    INFO(logged.all());
    CHECK(logged.count({"Raw sent", "snapshot/" + machine_of("raw") + "/1000"}) == 1);
}

TEST_CASE("A computer that speaks another protocol is refused, saying which to update, once each "
          "knows what the other runs",
          "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    std::vector<std::string> heard;
    std::vector<std::string> asked;
    QObject::connect(&church.link, &Link::opening_read,
                     [&](seventhslide::link::Peer* peer) { heard.push_back(peer->app()); });
    QObject::connect(&church.link, &Link::update_asked,
                     [&](seventhslide::link::Peer*, const std::string& version) { asked.push_back(version); });
    constexpr int here = seventhslide::link::k_protocol_version;

    SECTION("a later one, which says what it runs and to update")
    {
        RawPeer raw("raw");
        REQUIRE(raw.connect_to(church.port()));
        raw.hello(church.uid, church.members().invite(Role::Editor, k_expires, founded.admin), "Raw", here + 1,
                  "9.0.0");
        raw.send({{"type", "update_now"}, {"version", "9.0.0"}});
        REQUIRE(seventhslide::test::wait_until([&] { return !church.closed.empty(); }, 5000));
        // What it sent before the close may still be on its way.
        REQUIRE(raw.run_until("hello"));
        CHECK(raw.first("have") == nullptr);
        CHECK_THAT(church.closed.back().toStdString(), ContainsSubstring("a newer SeventhSlide (9.0.0)"));
        CHECK(heard == std::vector<std::string>{"9.0.0"});
        CHECK(asked == std::vector<std::string>{"9.0.0"});
        // It heard what this one runs, before the close.
        const auto* hello = raw.first("hello");
        REQUIRE(hello != nullptr);
        CHECK(hello->value("app", "") == seventhslide::version_string());
    }
    SECTION("1.0.0-beta.4, as it says hello")
    {
        church.link.shared().opening_grace_ms = 200;
        RawPeer raw("raw");
        REQUIRE(raw.connect_to(church.port()));
        raw.send({{"type", "hello"},
                  {"version", 14},
                  {"app", "1.0.0-beta.4"},
                  {"machine", std::string(32, 'a')},
                  {"name", "Office PC"},
                  {"libraries", {{{"library", church.uid}}}}});
        REQUIRE(raw.run_until_closed());
        CHECK(raw.first("have") == nullptr);
        REQUIRE_FALSE(church.closed.empty());
        CHECK(church.closed.back()
              == QStringLiteral("The other computer runs an earlier SeventhSlide (1.0.0-beta.4). Update it to sync with "
                                "this one."));
        CHECK(heard == std::vector<std::string>{"1.0.0-beta.4"});
    }
    SECTION("an earlier one, which says nothing more: closed in a moment")
    {
        church.link.shared().opening_grace_ms = 200;
        RawPeer raw("raw");
        REQUIRE(raw.connect_to(church.port()));
        raw.hello(church.uid, church.members().invite(Role::Editor, k_expires, founded.admin), "Raw", here - 1);
        REQUIRE(raw.run_until_closed());
        REQUIRE_FALSE(church.closed.empty());
        CHECK(raw.first("have") == nullptr);
        CHECK_THAT(church.closed.back().toStdString(), ContainsSubstring("an earlier SeventhSlide"));
        CHECK(heard == std::vector<std::string>{""});
        CHECK(asked.empty());
    }
}

TEST_CASE("Each computer says what it runs, and may be told to update", "[link]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    const auto founded = put_online(church);
    church.link.shared().update_now = [](const seventhslide::link::Peer&) {
        return std::optional<std::string>("9.1.0");
    };
    std::vector<std::string> asked;
    QObject::connect(&laptop.link, &Link::update_asked,
                     [&](seventhslide::link::Peer*, const std::string& version) { asked.push_back(version); });
    join_library(laptop, church, founded);
    REQUIRE(settle({&church, &laptop}));
    REQUIRE(laptop.link.peers().size() == 1);
    REQUIRE(church.link.peers().size() == 1);
    CHECK(laptop.link.peers().front()->app() == seventhslide::version_string());
    CHECK(church.link.peers().front()->app() == seventhslide::version_string());
    CHECK(asked == std::vector<std::string>{"9.1.0"});
    CHECK(laptop.link.peers().front()->update_now() == "9.1.0");
    // The same protocol: it syncs all the same.
    CHECK(laptop.store.sequences(Numbered::Changes, "church") == std::vector<std::int64_t>{1});
}

TEST_CASE("A computer not yet let in holds little open, and learns nothing", "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);

    SECTION("a large message before hello")
    {
        RawPeer raw("raw");
        REQUIRE(raw.connect_to(church.port()));
        // Only the header of a message longer than one may be before hello.
        raw.socket.write(frame_head(seventhslide::link::k_max_json_frame_unadmitted + 1));
        REQUIRE(raw.run_until_closed());
        REQUIRE_FALSE(church.closed.empty());
        CHECK_THAT(church.closed.back().toStdString(), ContainsSubstring("not a sync message"));
    }
    SECTION("one that never says hello")
    {
        church.link.set_hello_timeout(300);
        RawPeer raw("raw");
        REQUIRE(raw.connect_to(church.port()));
        REQUIRE(raw.run_until_closed());
        REQUIRE_FALSE(church.closed.empty());
        CHECK_THAT(church.closed.back().toStdString(), ContainsSubstring("did not say who it is"));
    }
    SECTION("too many at once from one address")
    {
        std::vector<std::unique_ptr<RawPeer>> waiting;
        for (int i = 0; i < seventhslide::link::k_max_unadmitted_per_address; ++i) {
            waiting.push_back(std::make_unique<RawPeer>("raw" + std::to_string(i)));
            REQUIRE(waiting.back()->connect_to(church.port()));
            waiting.back()->run({&church}, 100);
        }
        RawPeer extra("extra");
        (void)extra.connect_to(church.port());
        CHECK(extra.run_until_closed());
        // Those already waiting are kept: the church closed none of them.
        CHECK(static_cast<int>(church.link.peers().size()) == seventhslide::link::k_max_unadmitted_per_address);
        for (const auto& raw : waiting) {
            CHECK(raw->connected());
        }
        // One let in makes room for another.
        waiting.front()->hello(church.uid, church.members().invite(Role::Editor, k_expires, founded.admin));
        REQUIRE(waiting.front()->run_until("have"));
        RawPeer next("next");
        REQUIRE(next.connect_to(church.port()));
        next.run({&church}, 300);
        CHECK(next.connected());
    }
    SECTION("its hello names no library; an invite gets one offered")
    {
        RawPeer raw("raw");
        REQUIRE(raw.connect_to(church.port()));
        REQUIRE(raw.run_until("hello"));
        const auto* hello = raw.first("hello");
        CHECK(hello->at("libraries").empty());
        raw.hello(church.uid, church.members().invite(Role::Editor, k_expires, founded.admin));
        REQUIRE(raw.run_until("offer"));
        const auto* offer = raw.first("offer");
        CHECK(offer->at("library") == church.uid);
        CHECK(raw.run_until("have"));
    }
}

#if !defined(_WIN32)
TEST_CASE("A computer that ran out of open files takes connections again once it has some",
          "[link][hardening]")
{
    Computer church{"church", "Church PC"};

    // Every descriptor this process may have, used up but one.
    std::vector<int> held;
    for (;;) {
        const int fd = ::open("/dev/null", O_RDONLY | O_CLOEXEC);
        if (fd < 0) {
            REQUIRE(errno == EMFILE);
            break;
        }
        held.push_back(fd);
        if (held.size() > 200000) {
            for (const int h : held) {
                ::close(h);
            }
            SKIP("This process may open too many files to run out");
        }
    }
    REQUIRE(held.size() > 1);
    ::close(held.back());
    held.pop_back();

    // That one is the caller's socket: the computer's accept() then fails
    // with EMFILE, and QTcpServer stops taking connections.
    QTcpSocket caller;
    caller.connectToHost(QHostAddress::LocalHost, church.port());
    run_events_for(300);
    for (const int fd : held) {
        ::close(fd);
    }

    // Files free again: a computer that connects now is let in (within the
    // second the link waits before it tries again).
    RawPeer later("later");
    CHECK(later.connect_to(church.port()));
}
#endif

namespace {

/// ``files``'s worker kept busy, by a put of its own, until ``release`` (or
/// the end of the test): the change files and indexes put meanwhile wait.
/// Told on ``context``, which outlasts it.
class HeldWorker {
public:
    HeldWorker(seventhslide::link::LibraryStore& files, QObject& context)
    {
        files.put(
            [go = go_.get_future().share()](seventhslide::sync::SyncStore&) {
                go.wait();
                return seventhslide::link::Taken{};
            },
            &context, [](const seventhslide::link::Taken&) {});
    }
    HeldWorker(const HeldWorker&) = delete;
    HeldWorker& operator=(const HeldWorker&) = delete;
    ~HeldWorker() { release(); }
    void release()
    {
        if (!released_) {
            released_ = true;
            go_.set_value();
        }
    }

private:
    std::promise<void> go_;
    bool released_ = false;
};

}  // namespace

TEST_CASE("A computer whose invite is withdrawn is served nothing more once the link hears, the library's worker "
          "busy or not",
          "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    RawPeer raw("raw");
    const auto code = admit(raw, church, founded);

    raw.got.clear();
    // Withdrawn and read again, as the library's thread does before it tells.
    church.members().withdraw_invite(seventhslide::sync::read_invite(code).invite.id, founded.admin);
    church.reread();
    // The worker busy (a put, or a slow folder's read): what the link hears is
    // decided at once, by the view that holds the withdrawal.
    HeldWorker busy(*church.link.files(church.uid), church.link);
    church.link.library_changed(church.uid);
    raw.send({{"type", "want"},
              {"library", church.uid},
              {"admin_keys", {founded.admin.public_key().fingerprint()}}});
    listed_only(raw, church);
}

TEST_CASE("A change file waits a while at most for its media, then is stored without it", "[link]")
{
    FakeClock clock;
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    clock.use_for(laptop.link);
    const int hold = 60000;
    laptop.link.set_hold_for_media(hold);
    laptop.link.set_keep_alive(300, 120000);
    const auto video = big_video(2 * k_media_piece_bytes);
    const auto founded = put_online(church, {{"videos/cd34.mp4", video}});
    // Its files are not sent for now (the church's thread for reading them
    // through, held): as a video coming over a slow line.
    auto held = std::make_unique<HeldThread>(church.link.shared().checks);

    join_library(laptop, church, founded);
    const auto stored = [&] { return !laptop.store.sequences(Numbered::Changes, "church").empty(); };
    REQUIRE(wait_until([&] { return laptop.link.media_coming(church.uid).contains("videos/cd34.mp4"); }));
    CHECK_FALSE(stored());

    // Held for it, but not for long: stored without it, the edit taken in.
    clock.advance(hold - 1);
    REQUIRE(clock.looked());
    CHECK_FALSE(stored());
    clock.advance(1);
    REQUIRE(wait_until(stored));
    CHECK_FALSE(laptop.has_file("videos/cd34.mp4"));
    CHECK(laptop.joins().files_applied == 1);
    // Its files are named, and missing.
    const auto missing = laptop.missing();
    CHECK(std::ranges::any_of(missing, [](const auto& d) { return d.path == "videos/cd34.mp4"; }));
    // Still on its way, and fetched on: the library is not all here yet.
    CHECK(laptop.link.media_coming(church.uid).contains("videos/cd34.mp4"));
    CHECK_FALSE(laptop.link.has_all_of(church.uid));

    held.reset();
    REQUIRE(settle({&church, &laptop}));
    CHECK(laptop.file("videos/cd34.mp4") == video);
    CHECK(laptop.refused.empty());
    (void)laptop.sync();
    CHECK(laptop.missing().empty());
    CHECK(laptop.link.has_all_of(church.uid));
}

TEST_CASE("An edit made while a big file is still coming is asked for at once", "[link]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    const auto video = big_video(2 * k_media_piece_bytes);
    const auto founded = put_online(church, {{"videos/cd34.mp4", video}});
    // The video is asked for, and none of it comes yet: as one coming over a
    // slow line, for as long as it takes.
    auto held = std::make_unique<HeldThread>(church.link.shared().checks);
    // What the laptop asks for, as it says it.
    static const auto asks = QString::fromStdString(machine_of("laptop") + " -> church want");
    static std::vector<std::string> asked;
    asked.clear();
    QLoggingCategory::setFilterRules(QStringLiteral("seventhslide.link.debug=true"));
    const auto previous = qInstallMessageHandler([](QtMsgType, const QMessageLogContext&, const QString& text) {
        if (text.startsWith(asks)) {
            asked.push_back(text.toStdString());
        }
    });
    const auto restore = qScopeGuard([previous] {
        qInstallMessageHandler(previous);
        QLoggingCategory::setFilterRules(QString());
    });
    join_library(laptop, church, founded);
    REQUIRE(wait_until([&] { return laptop.link.media_coming(church.uid).contains("videos/cd34.mp4"); }));
    const auto stored = [&] { return laptop.store.sequences(Numbered::Changes, "church"); };

    // An edit at the church after the video: the laptop asks for it though the
    // video is still on its way, and has it long before the minute is up.
    church.db.exec("UPDATE services SET name = 'Evensong'");
    REQUIRE(church.sync().sent.size() == 1);
    REQUIRE(wait_until([&] {
        const auto s = stored();
        return std::ranges::find(s, std::int64_t{2}) != s.end();
    }, 10000));
    CHECK_FALSE(laptop.has_file("videos/cd34.mp4"));
    // The video was asked for once: what is on its way is not asked for again.
    run_events_for(500);
    const auto video_asks = std::ranges::count_if(asked, [](const std::string& line) {
        return line.find("videos/cd34.mp4") != std::string::npos;
    });
    CHECK(video_asks == 1);
    // Nor is the other end asked for nothing.
    CHECK(std::ranges::none_of(asked, [](const std::string& line) {
        return line.find("want") + 4 == line.size();
    }));

    held.reset();
    REQUIRE(settle({&church, &laptop}));
    CHECK(laptop.file("videos/cd34.mp4") == video);
    CHECK(stored() == std::vector<std::int64_t>{1, 2});
    CHECK(laptop.refused.empty());
}

TEST_CASE("A small file is waited for, and the edit naming it never seen without it", "[link]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    const auto founded = put_online(church);
    // Each time something goes into the laptop's store, what it names is here.
    bool stored = false;
    bool all_there = true;
    QObject::connect(&laptop.link, &seventhslide::link::Link::store_changed, [&](const std::string&) {
        if (!laptop.store.sequences(Numbered::Changes, "church").empty()) {
            stored = true;
            all_there = all_there && laptop.has_file("images/ab12.png") && laptop.has_file("videos/cd34.mp4")
                        && laptop.has_file("audio/ef56.mp3");
        }
    });
    join_library(laptop, church, founded);
    REQUIRE(settle({&church, &laptop}));
    CHECK(stored);
    CHECK(all_there);
}

TEST_CASE("A connection that closes stores what it held, and later edits are taken in after it",
          "[link]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    const auto video = big_video(2 * k_media_piece_bytes);
    const auto founded = put_online(church, {{"videos/cd34.mp4", video}});
    // Its files are not sent for now.
    auto held = std::make_unique<HeldThread>(church.link.shared().checks);
    join_library(laptop, church, founded);
    REQUIRE(wait_until([&] { return laptop.link.media_coming(church.uid).contains("videos/cd34.mp4"); }));
    const auto stored = [&] { return laptop.store.sequences(Numbered::Changes, "church"); };
    CHECK(stored().empty());

    // The church goes away mid-video, as one switched off: not left to be
    // fetched again from a computer that may be gone for days.
    REQUIRE(laptop.link.peers().size() == 1);
    int told = 0;
    QObject::connect(&laptop.link, &seventhslide::link::Link::store_changed, [&](const std::string&) { ++told; });
    laptop.link.peers().front()->close("the church PC was switched off");
    REQUIRE(wait_until([&] { return stored() == std::vector<std::int64_t>{1}; }));
    // The library hears of it, as of anything stored, though the connection is gone.
    REQUIRE(wait_until([&] { return told > 0; }));
    CHECK(fetches_nothing(laptop));
    CHECK(laptop.link.media_coming(church.uid).empty());  // no connection: nothing known to come
    CHECK(laptop.joins().files_applied == 1);

    // Back on, with an edit made since: it is taken in, the video still to come.
    church.db.exec("UPDATE services SET name = 'Evensong'");
    REQUIRE(church.sync().files_sent > 0);
    laptop.link.connect_to("127.0.0.1", church.port(), church.key(), {{church.uid, laptop.join_entry()}});
    REQUIRE(wait_until([&] { return stored().size() == 2; }));
    CHECK(laptop.sync().files_applied == 1);
    CHECK(laptop.text("SELECT name FROM services") == "Evensong");
    CHECK_FALSE(laptop.has_file("videos/cd34.mp4"));

    held.reset();
    REQUIRE(settle({&church, &laptop}));
    CHECK(laptop.file("videos/cd34.mp4") == video);
}

TEST_CASE("A change file being written as its connection closes is told of once written", "[link]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    const auto founded = put_online(church);
    std::unique_ptr<HeldWorker> writing;
    // The change file was let in, its media to come: what is written from
    // now on waits.
    QObject::connect(&laptop.link, &Link::files_coming, [&](const std::string& uid) {
        if (!writing) {
            writing = std::make_unique<HeldWorker>(*laptop.link.files(uid), laptop.link);
        }
    });
    // The church lists the invite's entry with its first, so the laptop takes
    // both before the change file: nothing else is written behind it.
    const auto code = church.members().invite(Role::Editor, k_expires, founded.admin);
    church.reread();
    join_through(laptop, church.uid, code, church.key(), church.port());
    REQUIRE(wait_until([&] {
        return writing && laptop.has_file("images/ab12.png") && laptop.has_file("videos/cd34.mp4")
               && laptop.has_file("audio/ef56.mp3") && laptop.link.shared().storing == 1;
    }));
    CHECK(entry_numbers(laptop.store, "church") == std::vector<std::int64_t>{1, 2});
    CHECK(laptop.store.admin_keys().size() == 1);
    const auto stored = [&] { return laptop.store.sequences(Numbered::Changes, "church"); };
    const auto fetched = [&] { return laptop.link.shared().fetches.claimed(church.uid, "change/church/1"); };
    CHECK(stored().empty());
    CHECK(fetched());

    REQUIRE(laptop.link.peers().size() == 1);
    const QPointer peer = laptop.link.peers().front();
    int told = 0;
    QObject::connect(&laptop.link, &Link::store_changed, [&](const std::string& uid) {
        CHECK(uid == church.uid);
        ++told;
    });
    peer->close("the church PC was switched off");
    REQUIRE(wait_until([&] { return peer.isNull(); }));
    // Still being fetched: no other connection is to ask for it meanwhile.
    CHECK(fetched());
    CHECK(laptop.link.busy());
    CHECK(told == 0);

    writing->release();
    laptop.link.wait_for_writes();
    CHECK(stored() == std::vector<std::int64_t>{1});
    REQUIRE(wait_until([&] { return !laptop.link.busy(); }));
    CHECK(told == 1);
    CHECK_FALSE(fetched());
    CHECK(laptop.joins().files_applied == 1);
    CHECK(laptop.refused.empty());
}

TEST_CASE("A change file that cannot be written while its connection is paused is let go of", "[link]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    const auto founded = put_online(church);
    std::unique_ptr<HeldWorker> writing;
    QObject::connect(&laptop.link, &Link::files_coming, [&](const std::string& uid) {
        if (!writing) {
            writing = std::make_unique<HeldWorker>(*laptop.link.files(uid), laptop.link);
        }
    });
    join_library(laptop, church, founded);
    REQUIRE(wait_until([&] {
        return writing && laptop.has_file("images/ab12.png") && laptop.has_file("videos/cd34.mp4")
               && laptop.has_file("audio/ef56.mp3") && laptop.link.shared().storing == 1;
    }));
    church.link.set_paused(true);
    REQUIRE(laptop.link.peers().size() == 1);
    REQUIRE(wait_until([&] { return laptop.link.peers().front()->paused_there(); }));
    int let_go = 0;
    QObject::connect(&laptop.link, &Link::not_there, [&](const std::string&) { ++let_go; });
    SECTION("there already, it is had: not written again, nor refused")
    {
        laptop.store.write(Numbered::Changes, "church", 1, church.store.read(Numbered::Changes, "church", 1));
        writing->release();
        REQUIRE(wait_until([&] { return !laptop.link.busy(); }));
        CHECK(laptop.refused.empty());
        CHECK(laptop.troubles.empty());
        CHECK(let_go == 0);
    }
    SECTION("not to be written here, it is let go of, and this computer's trouble")
    {
        // As a folder this computer may not write in.
        const auto refused_here = laptop.faults->scoped(
            {.ops = {StoreOp::Write}, .under = "changes/church/", .fault = Fault::WriteFails});
        writing->release();
        REQUIRE(wait_until([&] { return !laptop.link.busy(); }));
        CHECK(laptop.faults->fired(refused_here.ids().front()) == 1);
        CHECK(laptop.refused.empty());
        CHECK(laptop.troubles.size() == 1);
        CHECK(let_go == 1);
    }
    CHECK(fetches_nothing(laptop));
}

TEST_CASE("What is stored for a connection gone is told of though the member list cannot be read", "[link]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    const auto store = std::make_shared<FaultStore>(church.root.path / "sync");
    church.link.add_library({church.uid, church.me.machine, store, church.media, church.pieces, {}, {}, {}});
    // Two that ask to be introduced: the list is read to introduce them.
    RawPeer office("office");
    RawPeer pew("pew");
    for (auto* raw : {&office, &pew}) {
        REQUIRE(raw->connect_to(church.port()));
        raw->hello(church.uid, church.members().invite(Role::Editor, k_expires, founded.admin));
        raw->send({{"type", "introduce"}, {"library", church.uid}, {"port", 8766}});
    }
    REQUIRE(wait_until([&] {
        return std::ranges::count_if(church.link.peers(), [&](const seventhslide::link::Peer* p) {
                   return p->ready() && p->asks_introductions(church.uid).has_value();
               }) == 2;
    }));
    int told = 0;
    QObject::connect(&church.link, &Link::store_changed, [&](const std::string&) { ++told; });
    const LoggedWarnings warnings;
    // The folder read again as it will not list: the view says so.
    const auto unlisted = store->plan().scoped({.ops = {StoreOp::Machines}, .fault = Fault::Unreadable});
    church.reread();
    CHECK(store->plan().fired(unlisted.ids().front()) > 0);
    CHECK_NOTHROW(church.link.shared().stored(church.uid));
    CHECK(wait_until([&] { return told == 1; }));
    INFO(warnings.all());
    // Nothing is decided by it, and nothing goes wrong: its problem is the
    // library's to show, and the connections wait for it.
    CHECK(warnings.count({"not told of all that was stored"}) == 0);
    for (const auto* peer : church.link.peers()) {
        CHECK_FALSE(peer->is_closed());
    }
}

TEST_CASE("A snapshot's index being written as its connection closes is told of once written", "[link]")
{
    SnapshotToPass s;
    for (const auto& part : s.parts) {
        s.laptop.store.write_part(part.sha256, s.church.store.read_part(part.sha256));
    }
    std::unique_ptr<HeldWorker> writing;
    QObject::connect(&s.laptop.link, &Link::files_coming, [&](const std::string& uid) {
        if (!writing) {
            writing = std::make_unique<HeldWorker>(*s.laptop.link.files(uid), s.laptop.link);
        }
    });
    RawPeer raw("office");
    s.offer(raw);
    REQUIRE(wait_until([&] { return s.laptop.link.shared().storing == 1; }));
    REQUIRE(s.laptop.link.peers().size() == 1);
    const QPointer peer = s.laptop.link.peers().front();
    int told = 0;
    QObject::connect(&s.laptop.link, &Link::store_changed, [&](const std::string&) { ++told; });
    raw.socket.abort();
    REQUIRE(wait_until([&] { return peer.isNull(); }));
    CHECK(s.laptop.link.busy());
    CHECK_FALSE(s.stored());

    writing->release();
    REQUIRE(wait_until([&] { return !s.laptop.link.busy(); }));
    CHECK(s.stored());
    CHECK(told == 1);
}

TEST_CASE("A snapshot's part being written as its connection closes is waited for by no other", "[link]")
{
    SnapshotToPass s;
    const auto second = s.second_snapshot();
    const auto second_index = s.church.store.read_snapshot(second);
    const auto second_parts = label_of(s.church, second).parts;
    RawPeer office("office");
    s.offer(office);
    const auto asked = s.parts_asked(office);
    const auto both = std::ranges::find_if(asked, [&](const std::string& sha256) {
        return std::ranges::find(second_parts, sha256, &seventhslide::sync::SnapshotPartRef::sha256)
               != second_parts.end();
    });
    REQUIRE(both != asked.end());
    RawPeer pew("pew");
    s.offer(pew, second_index);
    // It waits for its parts, the one both hold among them.
    s.parts_asked(pew);
    REQUIRE(s.laptop.link.peers().size() == 2);
    const QPointer peer = s.laptop.link.peers().front();

    HeldThread writing(s.laptop.link.shared().files);
    send_part(office, s.church.uid, *both, s.church.store.read_part(*both));
    REQUIRE(wait_until([&] { return s.laptop.link.shared().storing == 1; }));
    office.socket.abort();
    REQUIRE(wait_until([&] { return peer.isNull(); }));
    CHECK(s.laptop.link.busy());
    writing.release();

    // Never sent by the other, whose snapshot comes whole all the same.
    std::set<std::string> sent{*both};
    s.send_parts_asked(pew, sent, [&] { return s.stored(second); });
    CHECK(s.stored(second));
    CHECK(s.laptop.refused.empty());
}

TEST_CASE("What a file was stored without is still to come, until it is here or no one has it",
          "[link]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    const auto video = big_video(2 * k_media_piece_bytes);
    const auto founded = put_online(church, {{"videos/cd34.mp4", video}});
    auto held = std::make_unique<HeldThread>(church.link.shared().checks);
    join_library(laptop, church, founded);
    REQUIRE(wait_until([&] { return laptop.link.media_coming(church.uid).contains("videos/cd34.mp4"); }));
    REQUIRE(laptop.link.peers().size() == 1);
    const auto stored = [&] { return laptop.store.sequences(Numbered::Changes, "church"); };
    const auto cut_off = [&] { laptop.link.peers().front()->close("the church PC was switched off"); };
    const auto back_on = [&] {
        laptop.link.connect_to("127.0.0.1", church.port(), church.key(), {{church.uid, laptop.join_entry()}});
    };

    SECTION("the link is busy until what the connection held is written")
    {
        auto writing = std::make_unique<HeldWorker>(*laptop.link.files(church.uid), laptop.link);
        cut_off();
        CHECK(laptop.link.shared().storing == 1);
        CHECK(stored().empty());
        // Still being fetched: no other connection is to ask for it meanwhile.
        CHECK(laptop.link.shared().fetches.claimed(church.uid, "change/church/1"));
        writing.reset();
        laptop.link.wait_for_writes();
        CHECK(stored() == std::vector<std::int64_t>{1});
        REQUIRE(wait_until([&] { return !laptop.link.busy(); }));
        CHECK_FALSE(laptop.link.shared().fetches.claimed(church.uid, "change/church/1"));
    }
    SECTION("asked for by nothing while paused, it is not all here")
    {
        cut_off();
        REQUIRE(wait_until([&] { return stored() == std::vector<std::int64_t>{1}; }));
        laptop.link.set_paused(true);
        back_on();
        REQUIRE(wait_until([&] {
            return !laptop.link.peers().empty() && laptop.link.peers().front()->told(church.uid);
        }));
        run_events_for(300);
        CHECK(laptop.link.media_coming(church.uid).contains("videos/cd34.mp4"));
        CHECK_FALSE(laptop.link.has_all_of(church.uid));
    }
    SECTION("one no computer has holds nothing back")
    {
        cut_off();
        REQUIRE(wait_until([&] { return stored() == std::vector<std::int64_t>{1}; }));
        std::filesystem::remove(church.media / "videos/cd34.mp4");
        held.reset();
        back_on();
        REQUIRE(settle({&church, &laptop}));
        CHECK_FALSE(laptop.has_file("videos/cd34.mp4"));
        CHECK(laptop.has_file("images/ab12.png"));
        CHECK(laptop.link.media_coming(church.uid).empty());
        CHECK(laptop.link.has_all_of(church.uid));
    }
    SECTION("one past the size limit since is not fetched, nor waited for")
    {
        cut_off();
        REQUIRE(wait_until([&] { return stored() == std::vector<std::int64_t>{1}; }));
        laptop.room = 1000;  // room for the small files, not the video
        held.reset();
        back_on();
        REQUIRE(settle({&church, &laptop}));
        CHECK(laptop.has_file("images/ab12.png"));
        CHECK_FALSE(laptop.has_file("videos/cd34.mp4"));
        CHECK_FALSE(laptop.link.media_coming(church.uid).contains("videos/cd34.mp4"));
        CHECK(laptop.link.has_all_of(church.uid));
    }
    SECTION("one that has come is not said to be coming, though nothing more is asked for")
    {
        cut_off();
        REQUIRE(wait_until([&] { return stored() == std::vector<std::int64_t>{1}; }));
        held.reset();
        QObject::connect(&laptop.link, &Link::media_stored, [&](const std::string&, const std::string& path) {
            if (path == "videos/cd34.mp4") {
                laptop.link.set_paused(true);
            }
        });
        back_on();
        REQUIRE(wait_until([&] { return laptop.has_file("videos/cd34.mp4"); }, 30000));
        CHECK(wait_until([&] { return !laptop.link.media_coming(church.uid).contains("videos/cd34.mp4"); }, 5000));
    }
}

TEST_CASE("What is on its way is told once, within limits, and not while paused", "[link]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    const auto code = church.members().invite(Role::Editor, k_expires, founded.admin);
    church.link.set_tell_coming_every(20);
    RawPeer raw("raw");
    REQUIRE(raw.connect_to(church.port()));
    raw.hello(church.uid, code);
    REQUIRE(raw.run_until("have"));
    REQUIRE(church.link.peers().size() == 1);
    auto* peer = church.link.peers().front();
    const auto is_coming = [](const nlohmann::json& m) { return m.value("type", "") == "coming"; };
    const auto said = [&] { return std::ranges::count_if(raw.got, is_coming); };
    // What the newest of them says is on its way.
    const auto last_said = [&] {
        const auto it = std::ranges::find_if(raw.got.rbegin(), raw.got.rend(), is_coming);
        return it == raw.got.rend() ? nlohmann::json::array({"x"}) : it->value("paths", nlohmann::json::array({"x"}));
    };
    // Nothing on its way: nothing said, however often it looks.
    raw.run({&church}, 100);
    CHECK(said() == 0);

    church.link.set_tell_coming_every(3600 * 1000);
    church.link.set_paused(true);
    peer->tell_coming(church.uid, {"images/a.png"});
    raw.run({&church}, 100);
    CHECK(said() == 0);
    church.link.set_paused(false);

    peer->tell_coming(church.uid, {"images/a.png"});
    peer->tell_coming(church.uid, {"images/a.png"});
    REQUIRE(run_until(raw, [&] { return said() >= 1; }));
    raw.run({&church}, 100);
    CHECK(said() == 1);

    // It may have forgotten, having shared the library afresh: told again.
    QSignalSpy shared(peer, &seventhslide::link::Peer::library_shared);
    raw.send({{"type", "offer"}, {"library", church.uid}, {"name", "Raw"}});
    REQUIRE(run_until(raw, [&] { return shared.count() == 1; }));
    peer->tell_coming(church.uid, {"images/a.png"});
    REQUIRE(run_until(raw, [&] { return said() >= 2; }));
    CHECK(said() == 2);

    // Never more than the other end will take.
    std::set<std::string> many;
    for (int i = 0; i < 1500; ++i) {
        many.insert("images/" + std::to_string(i) + ".png");
    }
    peer->tell_coming(church.uid, many);
    REQUIRE(run_until(raw, [&] { return said() >= 3; }));
    REQUIRE(said() == 3);
    CHECK(last_said().size() == 1000);
    CHECK(raw.connected());

    // The library taken offline here: none of that is on its way any more.
    church.link.remove_library(church.uid);
    REQUIRE(run_until(raw, [&] { return said() >= 4; }));
    REQUIRE(said() == 4);
    CHECK(last_said().empty());
}

TEST_CASE("A file a connected computer is itself getting reads as on its way to that one", "[link]")
{
    Computer church{"church", "Church PC"};
    Computer server{"server", "Church server"};
    Computer laptop{"laptop", "Laptop"};
    const auto founded = put_online(church);
    pair_server(church, server, founded);
    const auto code = church.members().invite(Role::Editor, k_expires, founded.admin);
    join_through(laptop, church.uid, code, server.key(), server.port());
    REQUIRE(settle({&church, &server, &laptop}));
    REQUIRE(laptop.joins().files_applied == 1);

    // The church's new video does not leave it for now. The server has the
    // edit and is getting the video; the laptop, connected only to the server,
    // has the edit and hears the server has not got the video.
    server.link.set_hold_for_media(100);
    laptop.link.set_hold_for_media(100);
    auto held = std::make_unique<HeldThread>(church.link.shared().checks);
    const std::string path = "videos/new1.mp4";
    const auto video = big_video(k_media_piece_bytes);
    church.put_file(path, video);
    church.db.exec("INSERT INTO video_files (filename, display_name) VALUES ('new1.mp4', 'New')");
    REQUIRE(church.sync().sent.size() == 1);
    REQUIRE(wait_until([&] { return laptop.link.peers().front()->said_missing(church.uid, path); }));

    REQUIRE(wait_until([&] { return laptop.link.coming_through(church.uid, path).has_value(); }));
    CHECK(*laptop.link.coming_through(church.uid, path) == "Church server");
    CHECK_FALSE(laptop.link.nobody_has(church.uid, path));

    // It comes on through the server, the laptop's library having taken in
    // the edit and named the video as missing.
    REQUIRE(wait_until([&] { return laptop.store.sequences(Numbered::Changes, "church").size() == 2; }));
    REQUIRE(laptop.sync().files_applied == 1);
    held.reset();
    REQUIRE(wait_until([&] { return laptop.has_file(path); }, 30000));
    CHECK(laptop.file(path) == video);
    REQUIRE(wait_until([&] { return !laptop.link.coming_through(church.uid, path).has_value(); }));
    CHECK(laptop.refused.empty());
}

TEST_CASE("A file being checked when the pause comes is let go of, and comes again after", "[link]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    const auto founded = put_online(church);
    {
        // The laptop's file thread held up: the change file waits there to
        // be checked when the laptop pauses, and is checked only after. The
        // church lists the invite's entry with its first, so the laptop takes
        // both before it asks for the change file.
        HeldThread held(laptop.link.shared().files);
        const auto code = church.members().invite(Role::Editor, k_expires, founded.admin);
        church.reread();
        join_through(laptop, church.uid, code, church.key(), church.port());
        REQUIRE(wait_until([&] {
            return entry_numbers(laptop.store, "church") == std::vector<std::int64_t>{1, 2}
                   && laptop.link.busy();
        }));
        laptop.link.set_paused(true);
        held.release();
        REQUIRE(settle({&church, &laptop}));
    }
    INFO("church: " << why(church) << "; laptop: " << why(laptop));
    CHECK(laptop.store.sequences(Numbered::Changes, "church").empty());
    CHECK_FALSE(laptop.has_file("images/ab12.png"));
    CHECK(fetches_nothing(laptop));

    laptop.link.set_paused(false);
    REQUIRE(settle({&church, &laptop}));
    CHECK(laptop.store.sequences(Numbered::Changes, "church") == std::vector<std::int64_t>{1});
    CHECK(laptop.file("videos/cd34.mp4") == "welcome");
    CHECK(laptop.link.has_all_of(church.uid));
    CHECK(laptop.refused.empty());
    CHECK(church.refused.empty());
}

TEST_CASE("A connection that once replaced another gives way to a new one like any other", "[link]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    const auto founded = put_online(church);
    join_library(laptop, church, founded);
    REQUIRE(settle({&church, &laptop}));

    // A closer way: the new one stays at both ends, the old one goes.
    auto* old_one = laptop.link.peers().front();
    auto* closer = laptop.link.connect_instead("127.0.0.1", church.port(), church.key());
    REQUIRE(settle({&church, &laptop}));
    REQUIRE(laptop.link.peers().size() == 1);
    CHECK(laptop.link.peers().front() == closer);
    CHECK(laptop.link.peers().front() != old_one);
    REQUIRE(church.link.peers().size() == 1);
    CHECK(church.link.peers().front()->replaces());

    // The laptop gone without a word, and back the usual way, as after a power
    // cut: its new connection is kept, not the dead one that once replaced.
    auto* dead_at_church = church.link.peers().front();
    auto* fresh = laptop.link.connect_to("127.0.0.1", church.port(), std::nullopt);
    REQUIRE(settle({&church, &laptop}));
    CHECK(church.link.peers().size() == 1);
    CHECK(laptop.link.peers().size() == 1);
    CHECK(laptop.link.peers().front() == fresh);
    CHECK(church.link.peers().front() != dead_at_church);
}

TEST_CASE("Connections that go away, however many, leave the door open", "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    const auto port = church.port();

    // As a port scanner does: in, and gone before any TLS. Far more than the 30
    // that used to stop a computer taking connections for good.
    std::atomic<bool> done{false};
    std::thread scanner([&] {
        for (int i = 0; i < 400; ++i) {
            QTcpSocket socket;
            socket.connectToHost(QHostAddress::LocalHost, port);
            (void)socket.waitForConnected(500);
            socket.abort();
        }
        done = true;
    });
    while (!done) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    }
    scanner.join();
    settle({&church});

    RawPeer raw("office");
    REQUIRE(raw.connect_to(port));
    raw.hello(church.uid, church.members().invite(Role::Editor, k_expires, founded.admin));
    CHECK(raw.run_until("have"));
    CHECK(raw.connected());
}

TEST_CASE("Those hanging back from many addresses give way to a real computer", "[link][hardening]")
{
    // One address for each share of the places, and one more for after.
    need_loopback("127.0.1.1");
    need_loopback("127.0.1.9");
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    const auto port = church.port();
    // Nor do they go for hanging back too long, however slow this computer.
    church.link.set_handshake_timeout(3600 * 1000);
    church.link.set_hello_timeout(3600 * 1000);

    // Every place taken, each address with its share.
    std::vector<std::unique_ptr<QTcpSocket>> idle;
    const auto from = [&](int address) {
        for (int i = 0; i < seventhslide::link::k_max_unadmitted_per_address; ++i) {
            idle.push_back(std::make_unique<QTcpSocket>());
            REQUIRE(idle.back()->bind(QHostAddress(QStringLiteral("127.0.1.%1").arg(address))));
            idle.back()->connectToHost(QHostAddress::LocalHost, port);
        }
    };
    const int addresses = seventhslide::link::k_max_unadmitted / seventhslide::link::k_max_unadmitted_per_address;
    static_assert(seventhslide::link::k_max_unadmitted / seventhslide::link::k_max_unadmitted_per_address < 9,
                  "the test binds 127.0.1.1 to 127.0.1.9 (macos.yml adds them)");
    for (int address = 1; address <= addresses; ++address) {
        from(address);
        // Taken in, in the order they came, before the next address's come.
        REQUIRE(wait_until([&] { return church.link.peers().size() == idle.size(); },
                           seventhslide::test::scaled(20000)));
    }
    REQUIRE(static_cast<int>(church.link.peers().size()) == seventhslide::link::k_max_unadmitted);

    // The one waiting longest goes for a real computer, which gets in.
    RawPeer raw("office");
    REQUIRE(raw.connect_to(port));
    CHECK(wait_until([&] { return idle.front()->state() == QAbstractSocket::UnconnectedState; },
                     seventhslide::test::scaled(20000)));
    CHECK(idle.back()->state() == QAbstractSocket::ConnectedState);
    CHECK(static_cast<int>(church.link.peers().size()) == seventhslide::link::k_max_unadmitted);
    raw.hello(church.uid, church.members().invite(Role::Editor, k_expires, founded.admin));
    REQUIRE(raw.run_until("have", seventhslide::test::scaled(20000)));

    // Let in, it is none of those that give way to more from another address.
    from(addresses + 1);
    const QHostAddress last(QStringLiteral("127.0.1.%1").arg(addresses + 1));
    REQUIRE(wait_until(
        [&] {
            return std::ranges::count_if(church.link.peers(), [&](const seventhslide::link::Peer* peer) {
                       return !peer->is_closed() && peer->address().isEqual(last);
                   })
                   == seventhslide::link::k_max_unadmitted_per_address;
        },
        seventhslide::test::scaled(20000)));
    CHECK(std::ranges::count_if(church.link.peers(), [](const seventhslide::link::Peer* peer) {
              return peer->admitted() && !peer->is_closed();
          })
          == 1);
    CHECK(raw.connected());
}

TEST_CASE("Connections count as from one address by IPv4 address, or by IPv6 network", "[link][hardening]")
{
    using seventhslide::link::same_source;
    const auto a = [](const char* text) { return QHostAddress(QString::fromLatin1(text)); };
    // One home's /64: every address in it is one.
    CHECK(same_source(a("2a01:4f8:1:2::5"), a("2a01:4f8:1:2:ffff:1:2:3")));
    CHECK_FALSE(same_source(a("2a01:4f8:1:2::5"), a("2a01:4f8:1:3::5")));
    // IPv4 as a listener taking both shows it: each address alone, not all of
    // ::ffff:0:0/96 together.
    CHECK_FALSE(same_source(a("::ffff:10.0.0.1"), a("::ffff:10.0.0.2")));
    CHECK(same_source(a("::ffff:10.0.0.1"), a("10.0.0.1")));
    CHECK_FALSE(same_source(a("10.0.0.1"), a("10.0.0.2")));
    CHECK_FALSE(same_source(a("10.0.0.1"), a("::1")));
}

TEST_CASE("On a port taking both IPv4 and IPv6, IPv4 addresses each have their share", "[link][hardening]")
{
    need_loopback("127.0.1.1");
    need_loopback("127.0.1.2");
    QTcpServer probe;
    if (!probe.listen(QHostAddress::Any)) {
        SKIP("This computer takes no IPv6");
    }
    probe.close();
    Computer church{"church", "Church PC", QHostAddress::Any};
    const auto founded = put_online(church);
    // None closed for saying nothing while the test waits.
    church.link.set_handshake_timeout(60000);
    church.link.set_hello_timeout(60000);
    std::vector<std::unique_ptr<QTcpSocket>> idle;
    const auto from = [&](const QString& address, int count) {
        for (int i = 0; i < count; ++i) {
            idle.push_back(std::make_unique<QTcpSocket>());
            REQUIRE(idle.back()->bind(QHostAddress(address)));
            idle.back()->connectToHost(QHostAddress::LocalHost, church.port());
        }
    };
    const auto turned_away = [&] {
        return std::ranges::count_if(
            idle, [](const auto& one) { return one->state() == QAbstractSocket::UnconnectedState; });
    };
    // Each connection seen to: held, or turned away as it came.
    const auto seen_to = [&] { return std::ssize(church.link.peers()) + turned_away() == std::ssize(idle); };
    const auto share = static_cast<std::size_t>(seventhslide::link::k_max_unadmitted_per_address);
    from(QStringLiteral("127.0.1.1"), seventhslide::link::k_max_unadmitted_per_address + 1);
    REQUIRE(wait_until(seen_to));
    REQUIRE(church.link.peers().size() == share);
    REQUIRE(church.link.peers().front()->address().protocol() == QAbstractSocket::IPv6Protocol);  // as ::ffff:
    CHECK(idle.back()->state() == QAbstractSocket::UnconnectedState);  // the newest, not one held
    from(QStringLiteral("127.0.1.2"), 1);
    REQUIRE(wait_until([&] {
        const auto state = idle.back()->state();
        return seen_to() && (state == QAbstractSocket::ConnectedState || state == QAbstractSocket::UnconnectedState);
    }));
    CHECK(idle.back()->state() == QAbstractSocket::ConnectedState);
    CHECK(church.link.peers().size() == share + 1);
}

TEST_CASE("Two computers sync over IPv6", "[link]")
{
    QTcpServer probe;
    if (!probe.listen(QHostAddress::LocalHostIPv6)) {
        SKIP("This computer has no IPv6 loopback");
    }
    probe.close();
    Computer church{"church", "Church PC", QHostAddress::LocalHostIPv6};
    Computer laptop{"laptop", "Laptop"};
    const auto founded = put_online(church);
    const auto code = church.members().invite(Role::Editor, k_expires, founded.admin);
    laptop.share(church.uid);
    laptop.members().join(seventhslide::sync::read_invite(code));
    laptop.link.connect_to(QStringLiteral("::1"), church.port(), church.key(), {{church.uid, laptop.join_entry()}});
    REQUIRE(settle({&church, &laptop}));
    INFO("church closed: " << why(church) << "; laptop closed: " << why(laptop));
    REQUIRE(laptop.link.peers().size() == 1);
    CHECK(laptop.link.peers().front()->address() == QHostAddress(QHostAddress::LocalHostIPv6));
    CHECK(laptop.file("videos/cd34.mp4") == "welcome");
    CHECK(laptop.joins().files_applied == 1);
    seventhslide::test::check_same_records(laptop.db, church.db);
}

TEST_CASE("One that never finishes TLS goes before one that has yet to say hello", "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    (void)put_online(church);
    church.link.set_handshake_timeout(300);
    church.link.set_hello_timeout(60000);
    QTcpSocket plain;
    plain.connectToHost(QHostAddress::LocalHost, church.port());
    RawPeer raw("raw");
    REQUIRE(raw.connect_to(church.port()));
    // At the handshake's time, well before hello's.
    CHECK(seventhslide::test::wait_until([&] { return plain.state() == QAbstractSocket::UnconnectedState; },
                                         seventhslide::test::scaled(3000)));
    // Past the keep-alive's next looks (every 100 ms here), the other is still
    // there: the handshake's time is not its time.
    run_events_for(300);
    CHECK(raw.connected());
}

TEST_CASE("Those that stay, saying nothing, hold only their share, and are counted before TLS", "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    (void)put_online(church);
    // Long enough for each connection to be seen to before hello's timeout
    // closes those held, and far shorter than the handshake's.
    church.link.set_hello_timeout(2000);
    church.link.set_handshake_timeout(60000);
    const auto port = church.port();

    // Plain connections that never begin TLS, all from one address.
    std::vector<std::unique_ptr<QTcpSocket>> idle;
    for (int i = 0; i < seventhslide::link::k_max_unadmitted_per_address + 3; ++i) {
        idle.push_back(std::make_unique<QTcpSocket>());
        idle.back()->connectToHost(QHostAddress::LocalHost, port);
    }
    // Each seen to: held, or turned away as it came.
    REQUIRE(wait_until([&] {
        const auto turned_away = std::ranges::count_if(
            idle, [](const auto& one) { return one->state() == QAbstractSocket::UnconnectedState; });
        return std::ssize(church.link.peers()) + turned_away == std::ssize(idle);
    }));
    CHECK(static_cast<int>(church.link.peers().size()) == seventhslide::link::k_max_unadmitted_per_address);
    // And they are not this computer's work.
    CHECK_FALSE(church.link.busy());

    // Gone at hello's timeout, well before the handshake's, with room again.
    CHECK(seventhslide::test::wait_until([&] { return church.link.peers().empty(); }, seventhslide::test::scaled(5000)));
    idle.clear();
    RawPeer raw("office");
    CHECK(raw.connect_to(port));
}

TEST_CASE("A connection silent for long is closed; one that answers stays", "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    const auto founded = put_online(church);

    SECTION("one gone silent, as a laptop that went to sleep")
    {
        church.link.set_keep_alive(100, 800);
        RawPeer raw("raw");
        admit(raw, church, founded);
        REQUIRE(raw.run_until_closed());  // reading, saying nothing
        CHECK(raw.first("ping") != nullptr);
        REQUIRE_FALSE(church.closed.empty());
        CHECK_THAT(church.closed.back().toStdString(), ContainsSubstring("Nothing heard"));
    }
    SECTION("two that answer each other, with nothing to sync")
    {
        // Asked often, and given time enough to answer on a busy machine.
        church.link.set_keep_alive(150, 2000);
        laptop.link.set_keep_alive(150, 2000);
        join_library(laptop, church, founded);
        REQUIRE(settle({&church, &laptop}));
        run_events_for(4000);  // longer than either waits, saying nothing
        INFO("church: " << why(church) << "; laptop: " << why(laptop));
        CHECK(laptop.link.peers().size() == 1);
        CHECK(church.link.peers().size() == 1);
        CHECK(church.closed.empty());
    }
}

TEST_CASE("A paused computer sends and fetches nothing until it goes on", "[link]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    const auto founded = put_online(church);

    // Paused at the church: the laptop is let in, and gets nothing.
    church.link.set_paused(true);
    join_library(laptop, church, founded);
    REQUIRE(settle({&church, &laptop}));
    INFO("church: " << why(church) << "; laptop: " << why(laptop));
    REQUIRE(laptop.link.peers().size() == 1);
    CHECK(laptop.link.peers().front()->paused_there());
    CHECK(laptop.store.sequences(Numbered::Changes, "church").empty());
    CHECK_FALSE(laptop.has_file("images/ab12.png"));
    // Not all here: the church has what it has not sent.
    CHECK_FALSE(laptop.link.has_all_of(church.uid));

    // Going on, it all comes.
    church.link.set_paused(false);
    REQUIRE(settle({&church, &laptop}));
    CHECK_FALSE(laptop.link.peers().front()->paused_there());
    CHECK(laptop.store.sequences(Numbered::Changes, "church") == std::vector<std::int64_t>{1});
    CHECK(laptop.file("videos/cd34.mp4") == "welcome");
    CHECK(laptop.link.has_all_of(church.uid));
    REQUIRE(laptop.joins().files_applied == 1);
    REQUIRE(settle({&church, &laptop}));

    // Paused at the laptop: with nothing more to come, all is here still,
    // and the church's next change waits there.
    laptop.link.set_paused(true);
    REQUIRE(settle({&church, &laptop}));
    CHECK(laptop.link.has_all_of(church.uid));
    church.put_file("images/new1.png", "a new picture");
    church.db.exec("INSERT INTO image_files (filename, display_name) VALUES ('new1.png', 'New')");
    REQUIRE(church.sync().sent.size() == 1);
    REQUIRE(settle({&church, &laptop}));
    REQUIRE(church.link.peers().size() == 1);
    CHECK(church.link.peers().front()->paused_there());
    CHECK(laptop.store.sequences(Numbered::Changes, "church") == std::vector<std::int64_t>{1});
    CHECK_FALSE(laptop.has_file("images/new1.png"));
    laptop.link.set_paused(false);
    REQUIRE(settle({&church, &laptop}));
    CHECK(laptop.store.sequences(Numbered::Changes, "church") == std::vector<std::int64_t>{1, 2});
    CHECK(laptop.file("images/new1.png") == "a new picture");
    CHECK(laptop.refused.empty());
    CHECK(church.refused.empty());
}

TEST_CASE("A computer paused mid-video leaves the rest to another that has it", "[link]")
{
    Computer church{"church", "Church PC"};
    Computer server{"server", "Church server"};
    Computer laptop{"laptop", "Laptop"};
    // Large enough that a pause as it starts is heard while most of it is
    // still to come.
    const auto video = big_video(48 * 1024 * 1024);
    const auto founded = put_online(church, {{"videos/cd34.mp4", video}});
    pair_server(church, server, founded);
    REQUIRE(server.file("videos/cd34.mp4") == video);

    // The laptop is connected to both; whichever sends it the video pauses
    // as its first piece comes, and the rest comes from the other.
    const auto code = church.members().invite(Role::Editor, k_expires, founded.admin);
    join_through(laptop, church.uid, code, server.key(), server.port());
    laptop.link.connect_to("127.0.0.1", church.port(), church.key(), {{church.uid, laptop.join_entry()}});
    REQUIRE(laptop.link.peers().size() == 2);
    Computer* paused = nullptr;
    const seventhslide::link::Peer* first = nullptr;
    bool from_the_other = false;
    for (auto* peer : laptop.link.peers()) {
        QObject::connect(peer, &seventhslide::link::Peer::media_progress,
                         [&, peer](const std::string&, const std::string& path, std::int64_t) {
                             if (path != "videos/cd34.mp4") {
                                 return;
                             }
                             if (paused == nullptr) {
                                 first = peer;
                                 paused = *peer->key() == church.key() ? &church : &server;
                                 paused->link.set_paused(true);
                             } else if (peer != first) {
                                 from_the_other = true;
                             }
                         });
    }
    REQUIRE(settle({&church, &server, &laptop}));
    INFO("church: " << why(church) << "; server: " << why(server) << "; laptop: " << why(laptop));
    REQUIRE(paused != nullptr);
    CHECK(from_the_other);
    CHECK(laptop.file("videos/cd34.mp4") == video);
    CHECK_FALSE(std::filesystem::exists(laptop.media / "videos/cd34.mp4.part"));
    CHECK(laptop.store.sequences(Numbered::Changes, "church") == std::vector<std::int64_t>{1});
    CHECK(laptop.refused.empty());
}

TEST_CASE("A computer that had not got a media file says so once it has", "[link]")
{
    Computer church{"church", "Church PC"};
    Computer office{"office", "Office"};
    Computer laptop{"laptop", "Laptop"};
    const auto founded = put_online(church);
    join_library(office, church, founded);
    REQUIRE(settle({&church, &office}));
    REQUIRE(office.file("audio/ef56.mp3") == "prelude");

    // The office goes home; the church loses its copy.
    REQUIRE(church.link.peers().size() == 1);
    church.link.peers().front()->close("the office went home");
    REQUIRE(settle({&church, &office}));
    std::filesystem::remove(church.media / "audio/ef56.mp3");
    church.sync();
    REQUIRE_FALSE(church.missing().empty());

    // The laptop joins through the church, which says it has not got it.
    join_library(laptop, church, founded);
    REQUIRE(settle({&church, &laptop}));
    laptop.joins();
    laptop.sync();
    laptop.link.fetch_more(church.uid);
    REQUIRE(settle({&church, &laptop}));
    INFO("church: " << why(church) << "; laptop: " << why(laptop));
    REQUIRE(laptop.link.nobody_has(church.uid, "audio/ef56.mp3"));

    // The office is back: the church gets it there, and the laptop, hearing
    // the church has it now, asks again.
    church.link.connect_to("127.0.0.1", office.port(), office.key());
    REQUIRE(settle({&church, &office, &laptop}));
    CHECK(church.file("audio/ef56.mp3") == "prelude");
    CHECK(laptop.file("audio/ef56.mp3") == "prelude");
    CHECK_FALSE(laptop.link.nobody_has(church.uid, "audio/ef56.mp3"));
}

TEST_CASE("A file asked only of a computer is not said to that one to be coming", "[link]")
{
    Computer church{"church", "Church PC"};
    Computer office{"office", "Office"};
    Computer laptop{"laptop", "Laptop"};
    const auto founded = put_online(church);
    join_library(office, church, founded);
    REQUIRE(settle({&church, &office}));
    REQUIRE(office.file("audio/ef56.mp3") == "prelude");

    // The office goes home with the only other copy; the church loses its own.
    church.link.peers().front()->close("the office went home");
    REQUIRE(settle({&church, &office}));
    std::filesystem::remove(church.media / "audio/ef56.mp3");
    church.sync();
    REQUIRE_FALSE(church.missing().empty());

    // The laptop joins, and has not got it either. The church asks it again
    // each time the laptop says what it has; told what is coming every few
    // milliseconds, it would tell the laptop of the file while asking it.
    church.link.set_tell_coming_every(5);
    join_library(laptop, church, founded);
    REQUIRE(settle({&church, &laptop}));
    laptop.joins();
    laptop.sync();
    laptop.link.fetch_more(church.uid);

    // Nothing else is getting it for the church: coming from no one, the
    // laptop never hears it is coming, and says nobody has it.
    bool heard_coming = false;
    QElapsedTimer watched;
    watched.start();
    while (watched.elapsed() < 2000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        for (const auto* peer : laptop.link.peers()) {
            heard_coming = heard_coming || peer->says_coming(church.uid, "audio/ef56.mp3");
        }
    }
    INFO("church: " << why(church) << "; laptop: " << why(laptop));
    CHECK_FALSE(heard_coming);
    CHECK(laptop.link.nobody_has(church.uid, "audio/ef56.mp3"));
    CHECK_FALSE(laptop.link.coming_through(church.uid, "audio/ef56.mp3").has_value());
}

TEST_CASE("A part here that is not of the file is fetched again from the start, and blames no one",
          "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    const auto video = big_video(2 * k_media_piece_bytes + 1024 * 1024);
    const auto founded = put_online(church, {{"videos/cd34.mp4", video}});
    laptop.put_file("videos/cd34.mp4.part", std::string(k_media_piece_bytes, 'x'));
    SECTION("no hashes kept for it")
    {
    }
    SECTION("the hashes kept are another file's")
    {
        const auto other = seventhslide::sync::hash_media_file(laptop.media / "videos/cd34.mp4.part");
        REQUIRE(other);
        REQUIRE(seventhslide::sync::PieceHashes(laptop.pieces)
                    .save("videos/cd34.mp4", static_cast<std::int64_t>(video.size()), *other + *other + *other));
    }

    join_library(laptop, church, founded);
    REQUIRE(settle({&church, &laptop}));
    INFO("church: " << why(church) << "; laptop: " << why(laptop));
    CHECK(laptop.file("videos/cd34.mp4") == video);
    CHECK(laptop.store.sequences(Numbered::Changes, "church") == std::vector<std::int64_t>{1});
    CHECK(laptop.refused.empty());
}

TEST_CASE("A damaged piece is blamed on the computer that sent it, and the rest comes from another",
          "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    Computer server{"server", "Church server"};
    Computer laptop{"laptop", "Laptop"};
    const auto video = big_video(3 * k_media_piece_bytes);
    const auto founded = put_online(church, {{"videos/cd34.mp4", video}});
    pair_server(church, server, founded);
    REQUIRE(server.file("videos/cd34.mp4") == video);
    // The church's copy goes bad in its second piece, after its hashes were
    // worked out.
    auto damaged = video;
    damaged[static_cast<std::size_t>(k_media_piece_bytes) + 10] ^= 1;
    church.put_file("videos/cd34.mp4", damaged);
    // Bit rot leaves the time the file was last written as it was.
    std::filesystem::last_write_time(church.media / "videos/cd34.mp4",
                                     std::filesystem::last_write_time(church.pieces / "videos/cd34.mp4"));
    church.link.peers().front()->close("the server went home");
    REQUIRE(settle({&church, &server}));

    join_library(laptop, church, founded);
    REQUIRE(settle({&church, &laptop}));
    INFO("church: " << why(church) << "; laptop: " << why(laptop));
    REQUIRE(laptop.refused.size() == 1);
    CHECK_THAT(laptop.refused.front().toStdString(), ContainsSubstring("arrived damaged"));
    // The first piece is kept, checked; the church is not asked again, and
    // sends nothing more of it.
    CHECK(std::filesystem::file_size(laptop.media / "videos/cd34.mp4.part")
          == static_cast<std::uintmax_t>(k_media_piece_bytes));
    CHECK_FALSE(laptop.has_file("videos/cd34.mp4"));
    CHECK_FALSE(church.link.busy());
    // The change file is kept without it, and the video is still missing.
    CHECK(laptop.store.sequences(Numbered::Changes, "church") == std::vector<std::int64_t>{1});
    laptop.joins();
    laptop.sync();
    REQUIRE(laptop.missing().size() == 1);
    // The church saying what it has again does not get it asked again: its
    // copy is the same. Nothing more of the library is to come from it.
    church.changed();
    REQUIRE(settle({&church, &laptop}));
    const auto refusals = [&laptop] {
        std::string out;
        for (const auto& r : laptop.refused) {
            out += r.toStdString() + "\n";
        }
        return out;
    };
    {
        INFO("laptop refused:\n" << refusals());
        CHECK(laptop.refused.size() == 1);
    }
    CHECK(std::filesystem::file_size(laptop.media / "videos/cd34.mp4.part")
          == static_cast<std::uintmax_t>(k_media_piece_bytes));
    CHECK(laptop.link.nobody_has(church.uid, "videos/cd34.mp4"));
    CHECK(laptop.link.has_all_of(church.uid));

    // The server has it: the rest comes from there, from the piece that was bad.
    std::vector<std::int64_t> progress;
    laptop.link.connect_to("127.0.0.1", server.port(), server.key(), {{church.uid, laptop.join_entry()}});
    for (auto* peer : laptop.link.peers()) {
        if (peer->expected() && *peer->expected() == server.key()) {
            QObject::connect(peer, &seventhslide::link::Peer::media_progress,
                             [&](const std::string&, const std::string& path, std::int64_t bytes) {
                                 if (path == "videos/cd34.mp4") {
                                     progress.push_back(bytes);
                                 }
                             });
        }
    }
    REQUIRE(settle({&church, &server, &laptop}));
    REQUIRE_FALSE(progress.empty());
    CHECK(progress.front() == 2 * k_media_piece_bytes);
    CHECK(laptop.file("videos/cd34.mp4") == video);
    INFO("laptop refused:\n" << refusals());
    CHECK(laptop.refused.size() == 1);
}


namespace {

/// A connection's media coming in, with no connection: what it is told.
struct Arrivals {
    seventhslide::test::QtBootstrap qt;
    seventhslide::test::TempDir root;
    std::vector<seventhslide::link::SyncedLibrary> libraries;
    seventhslide::link::PeerShared shared;
    std::vector<std::int64_t> progress;
    std::vector<std::string> refused;
    std::vector<std::string> failed;
    std::vector<std::string> again;
    int done = 0;
    int room = 0;
    int part_free = 0;

    Arrivals()
    {
        shared.checks.setMaxThreadCount(1);
        shared.pieces.setMaxThreadCount(1);
        shared.part_free = [this](const std::string&) { ++part_free; };
        libraries.push_back({"lib", "me", nullptr, root.path / "media", root.path / "pieces", {}, {}, {}});
    }
    const seventhslide::link::SyncedLibrary& lib() const { return libraries.front(); }
    std::unique_ptr<seventhslide::link::MediaIn> connection()
    {
        const auto note = [](std::vector<std::string>& into) {
            return [&into](const std::string&, const std::string&, const QString& why) {
                into.push_back(why.toStdString());
            };
        };
        return std::make_unique<seventhslide::link::MediaIn>(
            shared, libraries,
            seventhslide::link::MediaIn::Events{
                [this](const std::string&, const std::string&, std::int64_t bytes) { progress.push_back(bytes); },
                note(refused), note(failed), note(again),
                [this](const std::string&, const std::string&) { ++done; }, [this] { ++room; }});
    }
    static seventhslide::db::MediaDigest digest_of(const std::string& path, const std::string& bytes,
                                                   const std::filesystem::path& scratch)
    {
        return {path, static_cast<std::int64_t>(bytes.size()),
                seventhslide::sync::media_root(hashes_of(bytes, scratch).toStdString())};
    }
    static QByteArray hashes_of(const std::string& bytes, const std::filesystem::path& scratch)
    {
        std::filesystem::create_directories(scratch.parent_path());
        std::ofstream(scratch, std::ios::binary) << bytes;
        const auto hashes = seventhslide::sync::hash_media_file(scratch);
        std::filesystem::remove(scratch);
        return QByteArray::fromStdString(*hashes);
    }
    /// ``bytes`` from ``from``, frames as a sender sends them; ``last``: and
    /// then it says it has no more.
    static void send(seventhslide::link::MediaIn& in, const std::string& path, const std::string& bytes,
                     std::int64_t from = 0, bool last = true)
    {
        const auto size = static_cast<std::int64_t>(bytes.size());
        do {
            const auto n = std::min(seventhslide::link::k_media_piece, size - from);
            in.take_bytes("lib", path, from, QByteArray(bytes.data() + from, static_cast<qsizetype>(n)),
                          last && from + n >= size);
            from += n;
        } while (from < size);
    }
};

}  // namespace

TEST_CASE("Pieces that come are written off the thread, and no more is read while they wait",
          "[link][hardening]")
{
    Arrivals a;
    const auto video = big_video(3 * k_media_piece_bytes);
    const auto digest = Arrivals::digest_of("videos/cd34.mp4", video, a.root.path / "scratch");
    auto in = a.connection();
    REQUIRE(in->begin(a.lib(), digest) == 0);
    in->take_hashes("lib", digest.path, Arrivals::hashes_of(video, a.root.path / "scratch"));
    {
        HeldThread held(a.shared.pieces);
        Arrivals::send(*in, digest.path, video.substr(0, 2 * k_media_piece_bytes), 0, false);
        CHECK_FALSE(in->has_room());
        CHECK(in->busy());
        CHECK_FALSE(in->free_to_begin("lib", digest.path));
        CHECK(a.progress.empty());
        held.release();
        REQUIRE(wait_until([&] { return in->has_room() && a.progress.size() == 2; }));
    }
    CHECK(a.room >= 1);
    CHECK(std::filesystem::file_size(a.lib().media / "videos/cd34.mp4.part")
          == static_cast<std::uintmax_t>(2 * k_media_piece_bytes));
    Arrivals::send(*in, digest.path, video, 2 * k_media_piece_bytes);
    REQUIRE(wait_until([&] { return a.done == 1; }));
    CHECK(seventhslide::util::read_file(a.lib().media / digest.path) == video);
    CHECK(a.refused.empty());
    CHECK(a.failed.empty());
    CHECK_FALSE(in->busy());
    CHECK(in->free_to_begin("lib", digest.path));
}

TEST_CASE("A part being put in place is begun on by no other connection, even once its own has gone",
          "[link][hardening]")
{
    Arrivals a;
    const auto video = big_video(k_media_piece_bytes + 1000);
    const auto digest = Arrivals::digest_of("videos/cd34.mp4", video, a.root.path / "scratch");
    auto first = a.connection();
    auto second = a.connection();
    REQUIRE(first->begin(a.lib(), digest) == 0);
    first->take_hashes("lib", digest.path, Arrivals::hashes_of(video, a.root.path / "scratch"));
    {
        HeldThread held(a.shared.checks);
        Arrivals::send(*first, digest.path, video);
        REQUIRE(wait_until([&] { return a.progress.size() == 2; }));
        // Whole, waiting to go in place; its connection goes.
        first.reset();
        CHECK_FALSE(second->free_to_begin("lib", digest.path));
        held.release();
        REQUIRE(wait_until([&] { return second->free_to_begin("lib", digest.path); }));
    }
    CHECK(a.part_free == 1);
    CHECK(seventhslide::util::read_file(a.lib().media / digest.path) == video);
    CHECK_FALSE(std::filesystem::exists(a.lib().media / "videos/cd34.mp4.part"));
}

TEST_CASE("A sender that stops short, or turns to another file within a piece, is refused",
          "[link][hardening]")
{
    Arrivals a;
    const auto video = big_video(k_media_piece_bytes + 1000);
    const auto digest = Arrivals::digest_of("videos/cd34.mp4", video, a.root.path / "scratch");
    auto in = a.connection();
    SECTION("short of the file")
    {
        REQUIRE(in->begin(a.lib(), digest) == 0);
        in->take_hashes("lib", digest.path, Arrivals::hashes_of(video, a.root.path / "scratch"));
        Arrivals::send(*in, digest.path, video.substr(0, k_media_piece_bytes - 5));
        REQUIRE(a.refused.size() == 1);
        CHECK_THAT(a.refused.front(), ContainsSubstring("shorter than declared"));
        CHECK_FALSE(in->expects_bytes("lib", digest.path, k_media_piece_bytes - 5));
    }
    SECTION("another file within a piece")
    {
        const auto other = big_video(1000) + "x";
        const auto other_digest = Arrivals::digest_of("videos/ef56.mp4", other, a.root.path / "scratch");
        REQUIRE(in->begin(a.lib(), digest) == 0);
        REQUIRE(in->begin(a.lib(), other_digest) == 0);
        in->take_hashes("lib", digest.path, Arrivals::hashes_of(video, a.root.path / "scratch"));
        in->take_hashes("lib", other_digest.path, Arrivals::hashes_of(other, a.root.path / "scratch"));
        in->take_bytes("lib", digest.path, 0, QByteArray(video.data(), 1000), false);
        Arrivals::send(*in, other_digest.path, other);
        REQUIRE(a.refused.size() == 1);
        CHECK_THAT(a.refused.front(), ContainsSubstring("out of turn"));
        // The first goes on.
        Arrivals::send(*in, digest.path, video, 1000);
        REQUIRE(wait_until([&] { return a.done == 1; }));
        CHECK(seventhslide::util::read_file(a.lib().media / digest.path) == video);
    }
}

TEST_CASE("A part gone on from is read through before it goes in place, and cut back to what is good",
          "[link][hardening]")
{
    Arrivals a;
    const auto video = big_video(3 * k_media_piece_bytes);
    const auto digest = Arrivals::digest_of("videos/cd34.mp4", video, a.root.path / "scratch");
    const auto hashes = Arrivals::hashes_of(video, a.root.path / "scratch");
    // Two pieces on the disk from before the power went, the second torn.
    auto torn = video.substr(0, 2 * k_media_piece_bytes);
    std::fill_n(torn.begin() + k_media_piece_bytes + 4096, 4096, '\0');
    const auto part = a.lib().media / "videos/cd34.mp4.part";
    std::filesystem::create_directories(part.parent_path());
    std::ofstream(part, std::ios::binary) << torn;
    REQUIRE(seventhslide::sync::PieceHashes(a.lib().pieces).save(digest.path, digest.size, hashes.toStdString()));

    auto in = a.connection();
    REQUIRE(in->begin(a.lib(), digest) == 2 * k_media_piece_bytes);
    in->take_hashes("lib", digest.path, hashes);
    Arrivals::send(*in, digest.path, video, 2 * k_media_piece_bytes);
    REQUIRE(wait_until([&] { return a.again.size() == 1; }));
    CHECK(a.done == 0);
    CHECK(a.refused.empty());  // no one's fault
    CHECK_FALSE(std::filesystem::exists(a.lib().media / digest.path));
    CHECK(std::filesystem::file_size(part) == static_cast<std::uintmax_t>(k_media_piece_bytes));

    // Fetched on from the piece that was bad.
    REQUIRE(wait_until([&] { return in->free_to_begin("lib", digest.path); }));
    REQUIRE(in->begin(a.lib(), digest) == k_media_piece_bytes);
    in->take_hashes("lib", digest.path, hashes);
    Arrivals::send(*in, digest.path, video, k_media_piece_bytes);
    REQUIRE(wait_until([&] { return a.done == 1; }));
    CHECK(seventhslide::util::read_file(a.lib().media / digest.path) == video);
}

TEST_CASE("A part written in this run is gone on from without being read through; one from before is",
          "[link][hardening]")
{
    Arrivals a;
    const auto video = big_video(3 * k_media_piece_bytes);
    const auto digest = Arrivals::digest_of("videos/cd34.mp4", video, a.root.path / "scratch");
    const auto hashes = Arrivals::hashes_of(video, a.root.path / "scratch");
    const auto part = a.lib().media / "videos/cd34.mp4.part";
    auto first = a.connection();
    REQUIRE(first->begin(a.lib(), digest) == 0);
    first->take_hashes("lib", digest.path, hashes);
    for (std::int64_t at = 0; at < 2 * k_media_piece_bytes; at += seventhslide::link::k_media_piece) {
        first->take_bytes("lib", digest.path, at,
                          QByteArray(video.data() + at, static_cast<qsizetype>(seventhslide::link::k_media_piece)), false);
    }
    REQUIRE(wait_until([&] {
        std::error_code ec;
        return std::filesystem::file_size(part, ec) == static_cast<std::uintmax_t>(2 * k_media_piece_bytes)
               && first->free_to_begin("lib", digest.path);
    }));
    first.reset();  // the connection is replaced

    // Marked here, so a read through would be seen: it would cut this back.
    const auto marked = [&] {
        std::fstream file(part, std::ios::in | std::ios::out | std::ios::binary);
        file.seekp(100);
        file.put(static_cast<char>(video[100] ^ 1));
    };
    SECTION("gone on from in the same run")
    {
        marked();
        auto second = a.connection();
        REQUIRE(second->begin(a.lib(), digest) == 2 * k_media_piece_bytes);
        second->take_hashes("lib", digest.path, hashes);
        Arrivals::send(*second, digest.path, video, 2 * k_media_piece_bytes);
        REQUIRE(wait_until([&] { return a.done == 1; }));
        CHECK(a.again.empty());
        CHECK(a.shared.parts_written.empty());
    }
    SECTION("a piece still being written as the connection is replaced counts too")
    {
        std::unique_ptr<seventhslide::link::MediaIn> second;
        {
            HeldThread held(a.shared.pieces);
            second = a.connection();
            REQUIRE(second->begin(a.lib(), digest) == 2 * k_media_piece_bytes);
            second->take_hashes("lib", digest.path, hashes);
            // The rest: held at the piece thread.
            Arrivals::send(*second, digest.path, video, 2 * k_media_piece_bytes);
            second.reset();  // replaced, with a piece on its way to the disk
        }
        REQUIRE(wait_until([&] { return a.shared.parts_at_work.empty(); }));
        marked();
        auto third = a.connection();
        const auto from = third->begin(a.lib(), digest);
        third->take_hashes("lib", digest.path, hashes);
        Arrivals::send(*third, digest.path, video, from);
        REQUIRE(wait_until([&] { return a.done == 1; }));
        CHECK(a.again.empty());
    }
    SECTION("after a restart, when nothing is known of it")
    {
        marked();
        a.shared.parts_written.clear();
        auto second = a.connection();
        REQUIRE(second->begin(a.lib(), digest) == 2 * k_media_piece_bytes);
        second->take_hashes("lib", digest.path, hashes);
        Arrivals::send(*second, digest.path, video, 2 * k_media_piece_bytes);
        REQUIRE(wait_until([&] { return a.again.size() == 1; }));
        CHECK(a.done == 0);
    }
}

TEST_CASE("A piece that cannot be written is this computer's trouble, not the sender's", "[link][hardening]")
{
    Arrivals a;
    const std::string bytes = "lilies";
    const auto digest = Arrivals::digest_of("images/ab12.png", bytes, a.root.path / "scratch");
    // Something stands where the part would go.
    std::filesystem::create_directories(a.lib().media / "images/ab12.png.part");
    auto in = a.connection();
    REQUIRE(in->begin(a.lib(), digest) == 0);
    in->take_hashes("lib", digest.path, Arrivals::hashes_of(bytes, a.root.path / "scratch"));
    Arrivals::send(*in, digest.path, bytes);
    REQUIRE(wait_until([&] { return !a.failed.empty(); }));
    CHECK_THAT(a.failed.front(), ContainsSubstring("could not be written"));
    CHECK(a.refused.empty());
    CHECK(a.done == 0);
}

TEST_CASE("Change files are checked, stored and read off the connection's thread", "[link]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    const auto founded = put_online(church);

    // The laptop's file thread busy: its member list entry and admin key are
    // stored as they come, and the connection goes on, while the change file
    // waits there to be checked. The church lists the invite's entry with its
    // first, so the laptop takes both before it asks for the change file.
    {
        HeldThread held(laptop.link.shared().files);
        const auto code = church.members().invite(Role::Editor, k_expires, founded.admin);
        church.reread();
        join_through(laptop, church.uid, code, church.key(), church.port());
        // The change file waits on the held thread once the list and key are in.
        CHECK(wait_until([&] {
            return entry_numbers(laptop.store, "church") == std::vector<std::int64_t>{1, 2}
                   && laptop.store.admin_keys().size() == 1 && laptop.link.busy();
        }));
        INFO("church: " << why(church) << "; laptop: " << why(laptop));
        REQUIRE(laptop.link.peers().size() == 1);
        CHECK(laptop.store.sequences(Numbered::Changes, "church").empty());
        held.release();
        REQUIRE(settle({&church, &laptop}));
    }
    CHECK(laptop.refused.empty());
    CHECK(laptop.store.sequences(Numbered::Changes, "church") == std::vector<std::int64_t>{1});
    CHECK(laptop.file("videos/cd34.mp4") == "welcome");

    // The church's busy: a change asked for is read from its store there,
    // and goes once it is.
    church.db.exec("UPDATE services SET name = 'Divine Service'");
    {
        HeldThread held(church.link.shared().files);
        REQUIRE(church.sync().sent.size() == 1);
        // Asked for, it waits on the held thread.
        CHECK(wait_until([&] { return church.link.busy(); }));
        CHECK(laptop.store.sequences(Numbered::Changes, "church") == std::vector<std::int64_t>{1});
        held.release();
        REQUIRE(settle({&church, &laptop}));
    }
    CHECK(laptop.store.sequences(Numbered::Changes, "church") == std::vector<std::int64_t>{1, 2});
    laptop.joins();
    laptop.sync();
    seventhslide::test::check_same_records(laptop.db, church.db);
}

// Hidden: how much a connection flood holds up the thread the link runs on, which
// on a desktop is the window's. Run by hand on the computer to judge:
//   seventhslide_tests_sync "[.scanners]"
TEST_CASE("What connections from strangers cost the thread the link runs on", "[.scanners]")
{
    Computer church{"church", "Church PC"};
    (void)put_online(church);
    const auto port = church.port();

    // Clients on threads of their own, as computers elsewhere would be.
    enum class Kind { Nothing, Refused, Hanging, Handshake };
    const auto measure = [&](Kind kind, const char* what, int clients) {
        std::atomic<bool> stop{false};
        std::atomic<std::int64_t> made{0};
        std::vector<std::thread> threads;
        if (kind != Kind::Nothing) {
            for (int i = 0; i < clients; ++i) {
                threads.emplace_back([&, kind] {
                    const Identity me{"scanner", "Scanner", SigningKey::generate()};
                    const auto config = seventhslide::link::tls_configuration(me);
                    std::vector<std::unique_ptr<QTcpSocket>> hanging;
                    int from = 0;
                    while (!stop) {
                        if (kind == Kind::Hanging) {
                            // Saying nothing, from address after address.
                            hanging.push_back(std::make_unique<QTcpSocket>());
                            auto& socket = *hanging.back();
                            (void)socket.bind(QHostAddress(0x7f010001U + static_cast<quint32>(from++ % 250)));
                            socket.connectToHost(QHostAddress::LocalHost, port);
                            if (socket.waitForConnected(1000)) {
                                ++made;
                            }
                            if (hanging.size() > 64) {
                                hanging.erase(hanging.begin());
                            }
                        } else if (kind == Kind::Refused) {
                            QTcpSocket socket;
                            socket.connectToHost(QHostAddress::LocalHost, port);
                            if (socket.waitForConnected(1000)) {
                                ++made;
                            }
                            socket.abort();
                        } else {
                            QSslSocket socket;
                            socket.setSslConfiguration(config);
                            QObject::connect(&socket, &QSslSocket::sslErrors, [](const QList<QSslError>&) {});
                            socket.connectToHostEncrypted(QStringLiteral("127.0.0.1"), port);
                            if (socket.waitForEncrypted(2000)) {
                                ++made;
                            }
                            socket.abort();
                        }
                    }
                });
            }
        }
        // A timer every millisecond: how late it comes is how long this thread
        // was held up.
        std::vector<double> gaps;
        QElapsedTimer since;
        since.start();
        QElapsedTimer total;
        total.start();
        QTimer tick;
        tick.setTimerType(Qt::PreciseTimer);
        tick.setInterval(1);
        QObject::connect(&tick, &QTimer::timeout, [&] {
            gaps.push_back(static_cast<double>(since.nsecsElapsed()) / 1e6);
            since.restart();
        });
        tick.start();
        while (total.elapsed() < 5000) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        }
        tick.stop();
        stop = true;
        for (auto& t : threads) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
            t.join();
        }
        std::ranges::sort(gaps);
        const auto at = [&](double share) { return gaps[static_cast<std::size_t>(share * static_cast<double>(gaps.size() - 1))]; };
        const auto over = std::ranges::count_if(gaps, [](double g) { return g > 16.7; });
        std::cout << what << ": " << made.load() / 5 << " connections/s; thread held up p50 " << at(0.5) << " ms, p99 "
                  << at(0.99) << " ms, longest " << gaps.back() << " ms, " << over << " over a 60 Hz frame in 5 s\n"
                  << std::flush;
    };
    // A real computer's connection, right after: whether the door is still open.
    const auto door = [&](const char* after) {
        for (const int wait_ms : {0, 1000, 6000, 15000}) {
            QElapsedTimer waited;
            waited.start();
            while (waited.elapsed() < wait_ms) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            }
            RawPeer raw("raw");
            QElapsedTimer took;
            took.start();
            const bool through = raw.connect_to(port);
            std::cout << "  after " << after << ", " << wait_ms << " ms on: "
                      << (through ? "a computer gets through in " : "NO connection after ") << took.elapsed() << " ms\n"
                      << std::flush;
            if (through) {
                return;
            }
        }
    };
    measure(Kind::Nothing, "quiet", 0);
    door("quiet");
    measure(Kind::Refused, "port scanners, one", 1);
    door("port scanners, one");
    measure(Kind::Refused, "port scanners, four", 4);
    door("port scanners, four");
    measure(Kind::Hanging, "hanging back from many addresses, one", 1);
    door("hanging back, one");
    measure(Kind::Hanging, "hanging back from many addresses, four", 4);
    door("hanging back, four");
    measure(Kind::Handshake, "TLS strangers, one", 1);
    door("TLS strangers, one");
    measure(Kind::Handshake, "TLS strangers, four", 4);
    door("TLS strangers, four");
    measure(Kind::Nothing, "quiet again", 0);
}

// Media shared between connections (media_plan.hpp), and held to the upload
// speed cap (routes.hpp).

namespace {

using seventhslide::link::Peer;
using seventhslide::link::k_large_at_once;
using seventhslide::link::k_media_at_once;

/// ``count`` pictures, each its own.
std::map<std::string, std::string> pictures(int count)
{
    std::map<std::string, std::string> out;
    for (int i = 0; i < count; ++i) {
        out["images/p" + std::to_string(i) + ".png"] = "picture " + std::to_string(i);
    }
    return out;
}

/// ``laptop`` joins ``church``'s library through it and takes it in, then loses
/// ``lost`` of its files: they are missing here, and asked for over the next
/// connection.
void join_and_lose(Computer& church, Computer& laptop, const MemberLog::Founded& founded,
                   const std::map<std::string, std::string>& lost)
{
    join_library(laptop, church, founded);
    REQUIRE(settle({&church, &laptop}, seventhslide::test::scaled(60000)));
    REQUIRE(laptop.joins().files_applied > 0);
    for (const auto& [path, bytes] : lost) {
        REQUIRE(laptop.file(path) == bytes);
        std::filesystem::remove(laptop.media / path);
    }
    laptop.sync();
    REQUIRE(laptop.missing().size() == lost.size());
    for (auto* peer : laptop.link.peers()) {
        peer->close("the laptop slept");
    }
    REQUIRE(settle({&church, &laptop}));
}

/// The connection of ``c`` to the computer with ``key``.
Peer* connection_to(Computer& c, const seventhslide::crypto::PublicKey& key)
{
    for (auto* peer : c.link.peers()) {
        if (!peer->is_closed() && peer->key() == key) {
            return peer;
        }
    }
    return nullptr;
}

/// Every media file ``raw`` was told is not wanted of it after all, in turn.
std::vector<std::string> media_cancelled(const RawPeer& raw)
{
    std::vector<std::string> out;
    for (const auto& m : raw.got) {
        if (m.value("type", "") == "cancel") {
            out.push_back(m.at("path").get<std::string>());
        }
    }
    return out;
}

/// ``raw`` sends the bytes ``from`` to ``to`` of media file ``path``, whose own
/// are ``bytes``, in frames.
void send_media(RawPeer& raw, const std::string& library, const std::string& path, const std::string& bytes,
                std::int64_t from, std::int64_t to)
{
    while (from < to) {
        const auto n = std::min(seventhslide::link::k_media_piece, to - from);
        raw.send({{"type", "media"},
                  {"library", library},
                  {"path", path},
                  {"offset", from},
                  {"last", from + n == static_cast<std::int64_t>(bytes.size())}});
        raw.send_bytes(QByteArray(bytes.data() + from, static_cast<qsizetype>(n)));
        from += n;
    }
}

}  // namespace

TEST_CASE("A connection asks for a few media files at a time, and two large ones at most", "[link][routes]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    // Large ones first, as the library lists what is missing by path.
    auto files = pictures(20);
    for (int i = 0; i < 3; ++i) {
        files["images/a" + std::to_string(i) + ".png"] =
            big_video(static_cast<std::size_t>(seventhslide::link::k_large_media) + i);
    }
    const auto founded = put_online(church, files);
    join_and_lose(church, laptop, founded, files);

    {
        // Nothing comes whole meanwhile: what is asked for stays asked for.
        HeldThread held(laptop.link.shared().pieces);
        laptop.link.connect_to("127.0.0.1", church.port(), church.key());
        REQUIRE(wait_until([&] { return laptop.link.media_coming(church.uid).size() >= k_media_at_once; }));
        run_events_for(300);
        const auto coming = laptop.link.media_coming(church.uid);
        CHECK(coming.size() == k_media_at_once);
        CHECK(std::ranges::count_if(coming, [](const std::string& p) { return p.starts_with("images/a"); })
              == static_cast<std::ptrdiff_t>(k_large_at_once));
        // The rest is still to come from it.
        CHECK_FALSE(laptop.link.has_all_of(church.uid));
    }
    REQUIRE(settle({&church, &laptop}, seventhslide::test::scaled(60000)));
    INFO("laptop: " << why(laptop));
    for (const auto& [path, bytes] : files) {
        CHECK(laptop.file(path) == bytes);
    }
    CHECK(laptop.link.has_all_of(church.uid));
    CHECK(laptop.refused.empty());
}

TEST_CASE("A library is not all here while media missing here may still come from a connection", "[link][routes]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    const auto files = pictures(5);
    const auto founded = put_online(church, files);
    join_and_lose(church, laptop, founded, files);

    // Every part is being worked on, as by a connection gone: none can be asked
    // for yet, and nothing is on its way.
    for (const auto& [path, bytes] : files) {
        laptop.link.shared().parts_at_work.insert({church.uid, path});
    }
    laptop.link.connect_to("127.0.0.1", church.port(), church.key());
    REQUIRE(wait_until([&] {
        auto* peer = connection_to(laptop, church.key());
        return peer != nullptr && peer->told(church.uid);
    }));
    run_events_for(300);
    CHECK(laptop.link.media_coming(church.uid).empty());
    CHECK_FALSE(laptop.link.has_all_of(church.uid));
    CHECK_FALSE(laptop.link.nobody_has(church.uid, "images/p0.png"));

    laptop.link.shared().parts_at_work.clear();
    laptop.link.shared().part_free(church.uid);
    REQUIRE(settle({&church, &laptop}));
    for (const auto& [path, bytes] : files) {
        CHECK(laptop.file(path) == bytes);
    }
    CHECK(laptop.link.has_all_of(church.uid));
}

TEST_CASE("Media to a computer not on this network goes no faster than the upload speed cap", "[link][routes]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    Computer stage{"stage", "Stage display"};
    const auto video = big_video(3'000'000);
    const auto founded = put_online(church, {{"videos/cd34.mp4", video}});
    church.link.set_upload_cap(1'000'000);  // 8 Mbit/s

    QElapsedTimer timer;
    timer.start();
    join_library(laptop, church, founded);
    REQUIRE(wait_until([&] { return laptop.has_file("videos/cd34.mp4"); }, 30000));
    // Three megabytes at one a second, a moment's worth aside.
    CHECK(timer.elapsed() >= 2500);
    CHECK(laptop.file("videos/cd34.mp4") == video);

    // A computer on this network is not held to it: it uses no uplink. Held to
    // it, the video would take half a minute now.
    church.link.set_upload_cap(100'000);
    church.link.shared().close_by = [&](const Peer& peer) { return peer.key() == stage.key(); };
    timer.restart();
    join_library(stage, church, founded, Role::Viewer);
    REQUIRE(wait_until([&] { return stage.has_file("videos/cd34.mp4"); }, 60000));
    CHECK(timer.elapsed() < 10000);
    CHECK(stage.file("videos/cd34.mp4") == video);
    REQUIRE(settle({&church, &laptop, &stage}));
    CHECK(laptop.refused.empty());
    CHECK(stage.refused.empty());
}

TEST_CASE("A file is left to a connection to a computer on this network", "[link][routes]")
{
    // As many as the church's connection has room for, and more: the rest the
    // server sends meanwhile, rather than wait.
    const auto count = GENERATE(10, 24);
    // Held still: none is long enough on its way to go to another.
    FakeClock clock;
    Computer church{"church", "Church PC"};
    Computer server{"server", "Church server"};
    Computer laptop{"laptop", "Laptop"};
    const auto files = pictures(count);
    const auto founded = put_online(church, files);
    pair_server(church, server, founded);
    const auto code = church.members().invite(Role::Editor, k_expires, founded.admin);
    // The server's connection first: it is the first asked.
    join_through(laptop, church.uid, code, server.key(), server.port());
    REQUIRE(settle({&church, &server, &laptop}));
    REQUIRE(laptop.joins().files_applied > 0);
    laptop.link.connect_to("127.0.0.1", church.port(), church.key(), {{church.uid, laptop.join_entry()}});
    REQUIRE(settle({&church, &server, &laptop}));
    REQUIRE(laptop.link.peers().size() == 2);
    REQUIRE(*laptop.link.peers().front()->key() == server.key());

    // Both have it all; the church is on the laptop's network, the server is not.
    laptop.link.shared().close_by = [&](const Peer& peer) { return peer.key() == church.key(); };
    clock.use_for(laptop.link);
    std::map<std::string, int> came;
    for (auto* peer : laptop.link.peers()) {
        QObject::connect(peer, &Peer::media_done, [&, peer](const std::string&, const std::string&) {
            ++came[peer->key() == church.key() ? "church" : "server"];
        });
    }
    for (const auto& [path, bytes] : files) {
        std::filesystem::remove(laptop.media / path);
    }
    laptop.sync();
    REQUIRE(laptop.missing().size() == files.size());
    laptop.link.fetch_more(church.uid);
    REQUIRE(settle({&church, &server, &laptop}));
    INFO("laptop: " << why(laptop));
    for (const auto& [path, bytes] : files) {
        CHECK(laptop.file(path) == bytes);
    }
    const auto room = static_cast<int>(k_media_at_once);
    CHECK(came["church"] == std::min(count, room));
    CHECK(came["server"] == count - std::min(count, room));
}

TEST_CASE("A video coming slowly goes on from a better computer that comes later, once its piece is whole",
          "[link][routes]")
{
    // The one that comes is on this network, or was never measured.
    const bool close = GENERATE(true, false);
    CAPTURE(close);
    // How long each has been fetching, and how fast, is by this clock.
    FakeClock clock;
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    clock.use_for(laptop.link);
    const std::string begun = "videos/a.mp4";
    const std::string not_begun = "videos/b.mp4";
    const std::map<std::string, std::string> videos{
        {begun, big_video(5 * static_cast<std::size_t>(k_media_piece_bytes))},
        {not_begun, big_video(2 * static_cast<std::size_t>(k_media_piece_bytes) + 1)}};
    const auto founded = put_online(church, videos);
    join_and_lose(church, laptop, founded, videos);
    seventhslide::test::TempDir scratch;
    laptop.link.shared().close_by = [&](const Peer& peer) { return close && peer.key() == church.key(); };

    RawPeer slow("slow");
    REQUIRE(slow.connect_to(laptop.port()));
    slow.hello(church.uid, church.members().invite(Role::Viewer, k_expires, founded.admin));
    REQUIRE(slow.run_until("have"));
    slow.send({{"type", "have"}, {"library", church.uid}});
    REQUIRE(run_until(slow, [&] { return media_wanted(slow).size() == videos.size(); }));
    for (const auto& [path, bytes] : videos) {
        slow.send({{"type", "pieces"}, {"library", church.uid}, {"path", path}});
        slow.send_bytes(Arrivals::hashes_of(bytes, scratch.path / "scratch"));
    }
    // A piece and a half of one, the piece written, and nothing of the other
    // yet.
    const auto half = k_media_piece_bytes / 2;
    send_media(slow, church.uid, begun, videos.at(begun), 0, k_media_piece_bytes + half);
    REQUIRE(wait_until([&] {
        std::error_code ec;
        const auto written = std::filesystem::file_size(laptop.media / (begun + ".part"), ec);
        if (ec || written != static_cast<std::uintmax_t>(k_media_piece_bytes)) {
            return false;
        }
        return std::ranges::any_of(laptop.link.peers(), [&](const Peer* peer) {
            return std::ranges::any_of(peer->media_on_way(), [&](const auto& coming) {
                return coming.file.path == begun && coming.unwritten == half;
            });
        });
    }));

    laptop.link.connect_to("127.0.0.1", church.port(), church.key());
    REQUIRE(wait_until([&] {
        const auto* peer = connection_to(laptop, church.key());
        return peer != nullptr && peer->told(church.uid);
    }));
    // How much of each is here once the church has sent some of it.
    std::map<std::string, std::int64_t> first_written;
    QObject::connect(connection_to(laptop, church.key()), &Peer::media_progress,
                     [&](const std::string&, const std::string& path, std::int64_t bytes) {
                         first_written.try_emplace(path, bytes);
                     });
    // Each is shown as coming until it is here, whoever sends it.
    bool shown = true;
    const auto comes = [&](const std::string& wanted) {
        return run_until(slow, [&] {
            const auto coming = laptop.link.media_coming(church.uid);
            for (const auto& [path, bytes] : videos) {
                shown = shown && (coming.contains(path) || laptop.has_file(path));
            }
            return laptop.has_file(wanted);
        });
    };

    // Long enough that what came of the piece is more than two seconds' work.
    clock.advance(static_cast<int>(1000 * seventhslide::link::Throughput::k_window_seconds));
    REQUIRE(comes(not_begun));
    // Half a piece is not thrown away.
    CHECK(media_cancelled(slow) == std::vector{not_begun});
    send_media(slow, church.uid, begun, videos.at(begun), k_media_piece_bytes + half, 2 * k_media_piece_bytes);
    REQUIRE(comes(begun));
    CHECK(media_cancelled(slow) == std::vector{not_begun, begun});
    CHECK(shown);
    // What the slow one sent is not fetched again.
    CHECK(first_written[begun] == 3 * k_media_piece_bytes);
    CHECK(first_written[not_begun] == k_media_piece_bytes);
    for (const auto& [path, bytes] : videos) {
        CHECK(laptop.file(path) == bytes);
        CHECK_FALSE(std::filesystem::exists(laptop.media / (path + ".part")));
    }
    CHECK(laptop.refused.empty());
}

TEST_CASE("A connection that closes as a media file goes in place asks for nothing more", "[link][routes]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    const std::string path = "videos/cd34.mp4";
    const auto video = big_video(static_cast<std::size_t>(k_media_piece_bytes) + 1000);
    const auto founded = put_online(church, {{path, video}});
    join_and_lose(church, laptop, founded, {{path, video}});
    const auto keys = nlohmann::json::array({made_up_fingerprint(1)});
    const nlohmann::json has_key{{"type", "have"}, {"library", church.uid}, {"admin_keys", keys}};
    const auto let_in = [&](RawPeer& raw) {
        REQUIRE(raw.connect_to(laptop.port()));
        raw.hello(church.uid, church.members().invite(Role::Viewer, k_expires, founded.admin));
        REQUIRE(raw.run_until("have"));
    };
    const auto asked_for_key = [&](RawPeer& raw) {
        return run_until(raw, [&] {
            return std::ranges::any_of(raw.got, [&](const nlohmann::json& m) {
                return m.value("type", "") == "want" && m.value("admin_keys", nlohmann::json()) == keys;
            });
        });
    };
    RawPeer sender("sender");
    let_in(sender);
    sender.send({{"type", "have"}, {"library", church.uid}});
    REQUIRE(run_until(sender, [&] { return media_wanted(sender).size() == 1; }));
    // Asked of another meanwhile, the key is not asked of this one, which has it too.
    RawPeer other("other");
    let_in(other);
    other.send(has_key);
    REQUIRE(asked_for_key(other));
    sender.send(has_key);

    // All of the file comes, and it is put in place as the connection closes.
    std::int64_t written = 0;
    QObject::connect(connection_to(laptop, sender.me.key.public_key()), &Peer::media_progress,
                     [&](const std::string&, const std::string&, std::int64_t bytes) { written = bytes; });
    HeldThread checks(laptop.link.shared().checks);
    seventhslide::test::TempDir scratch;
    sender.send({{"type", "pieces"}, {"library", church.uid}, {"path", path}});
    sender.send_bytes(Arrivals::hashes_of(video, scratch.path / "scratch"));
    send_media(sender, church.uid, path, video, 0, static_cast<std::int64_t>(video.size()));
    REQUIRE(wait_until([&] { return written == static_cast<std::int64_t>(video.size()); }));
    checks.release();
    laptop.link.shared().checks.waitForDone();
    connection_to(laptop, sender.me.key.public_key())->close("The sender slept");
    connection_to(laptop, other.me.key.public_key())->close("The other slept");

    // Nothing holds the key: it is asked of the next one that has it.
    RawPeer next("next");
    let_in(next);
    next.send(has_key);
    CHECK(asked_for_key(next));
    CHECK(laptop.file(path) == video);
}

TEST_CASE("A file let go of within a piece is gone on from by another connection, from the end of the last one "
          "written and without a read through",
          "[link][routes]")
{
    Arrivals a;
    const auto video = big_video(3 * k_media_piece_bytes);
    const auto digest = Arrivals::digest_of("videos/cd34.mp4", video, a.root.path / "scratch");
    const auto hashes = Arrivals::hashes_of(video, a.root.path / "scratch");
    const auto part = a.lib().media / "videos/cd34.mp4.part";
    auto first = a.connection();
    REQUIRE(first->begin(a.lib(), digest) == 0);
    first->take_hashes("lib", digest.path, hashes);
    const auto sent = k_media_piece_bytes + k_media_piece_bytes / 2;
    Arrivals::send(*first, digest.path, video.substr(0, static_cast<std::size_t>(sent)), 0, false);
    REQUIRE(wait_until([&] { return a.progress.size() == 1 && first->free_to_begin("lib", digest.path); }));
    first->forget("lib", digest.path);
    // What was on its way is let by.
    CHECK_FALSE(first->expects_bytes("lib", digest.path, sent));
    CHECK(first->arriving("lib").empty());
    CHECK(std::filesystem::file_size(part) == static_cast<std::uintmax_t>(k_media_piece_bytes));

    // Marked, so a read through would be seen: it would cut this back.
    {
        std::fstream file(part, std::ios::in | std::ios::out | std::ios::binary);
        file.seekp(100);
        file.put(static_cast<char>(video[100] ^ 1));
    }
    auto second = a.connection();
    REQUIRE(second->begin(a.lib(), digest) == k_media_piece_bytes);
    second->take_hashes("lib", digest.path, hashes);
    Arrivals::send(*second, digest.path, video, k_media_piece_bytes);
    REQUIRE(wait_until([&] { return a.done == 1; }));
    CHECK(a.again.empty());
    CHECK(a.refused.empty());
}

namespace {

/// Takes one TLS connection, as ``me``.
struct TlsListener : QTcpServer {
    QSslConfiguration config;
    std::unique_ptr<QSslSocket> accepted;

    void incomingConnection(qintptr descriptor) override
    {
        accepted = std::make_unique<QSslSocket>();
        accepted->setSslConfiguration(config);
        QObject::connect(accepted.get(), &QSslSocket::sslErrors, [](const QList<QSslError>&) {});
        accepted->setSocketDescriptor(descriptor);
        accepted->startServerEncryption();
    }
};

/// The church's outbox for one library, over a connection to a far end that
/// a test reads as it likes.
struct OutboxPair {
    seventhslide::test::QtBootstrap qt;
    bool tls{seventhslide::link::use_openssl_tls()};
    seventhslide::test::TempDir dir;
    std::shared_ptr<FolderStore> store{std::make_shared<FolderStore>(dir.path / "sync")};
    TlsListener listener;
    QSslSocket near;
    seventhslide::link::PeerShared shared;
    std::vector<seventhslide::link::SyncedLibrary> libraries{
        {.uid = "lib", .store = store, .media = dir.path / "media"}};
    seventhslide::link::Outbox out{near, shared, libraries};

    OutboxPair()
    {
        REQUIRE(tls);
        shared.files.setMaxThreadCount(1);
        shared.checks.setMaxThreadCount(1);
        listener.config = seventhslide::link::tls_configuration({"laptop", "Laptop", SigningKey::generate()});
        REQUIRE(listener.listen(QHostAddress::LocalHost, 0));
        near.setSslConfiguration(
            seventhslide::link::tls_configuration({"church", "Church PC", SigningKey::generate()}));
        QObject::connect(&near, &QSslSocket::sslErrors, [](const QList<QSslError>&) {});
        near.connectToHostEncrypted(QStringLiteral("127.0.0.1"), listener.serverPort());
        REQUIRE(seventhslide::test::wait_until(
            [this] { return near.isEncrypted() && listener.accepted && listener.accepted->isEncrypted(); }));
        QObject::connect(&near, &QSslSocket::bytesWritten, [this](qint64) { out.pump(); });
        QObject::connect(&near, &QSslSocket::encryptedBytesWritten, [this](qint64) { out.pump(); });
    }
    OutboxPair(const OutboxPair&) = delete;
    OutboxPair& operator=(const OutboxPair&) = delete;
    /// No thread is at work for the outbox as it goes.
    ~OutboxPair()
    {
        shared.files.waitForDone();
        shared.checks.waitForDone();
    }
    QSslSocket& far() { return *listener.accepted; }
};

}  // namespace

TEST_CASE("The outbox reads no store file while one it read waits to go", "[link][hardening]")
{
    using seventhslide::link::StoreFile;
    OutboxPair pair;
    auto& out = pair.out;
    pair.store->write(Numbered::Changes, "church", 1, R"({"change":1})");
    const std::string part(3 * 1024 * 1024 + 17, 'p');
    const auto sha256 = seventhslide::crypto::sha256_hex(part);
    pair.store->write_part(sha256, part);
    // The far end reads nothing until told.
    pair.far().setReadBufferSize(64 * 1024);

    // The part is read while the file thread is held; meanwhile more than
    // the write-ahead goes out, so once read it waits.
    HeldThread files(pair.shared.files);
    out.part("lib", sha256);
    out.pump();
    // Far more than a connection holds unread: Windows takes in some 26 MB
    // on a loopback connection whose far end reads nothing.
    for (int i = 0; i < 3; ++i) {
        out.message({{"type", "filler"}, {"text", std::string(24 * 1024 * 1024, 'f')}});
    }
    files.release();
    pair.shared.files.waitForDone();
    run_events_for(200);
    INFO("unsent: " << out.unsent() << " bytes");
    REQUIRE(out.unsent() > 2 * 1024 * 1024);
    // A change file asked for then, which goes before parts when neither is
    // read yet.
    out.file("lib", StoreFile::Change, "church", 1);
    out.pump();

    // Drained: the part goes first, then the change file is read and goes.
    seventhslide::link::FrameReader reader;
    reader.set_limits(32 * 1024 * 1024, seventhslide::link::k_max_bytes_frame);
    std::vector<std::string> came;
    const auto take = [&] {
        reader.feed(pair.far().readAll());
        while (auto frame = reader.next()) {
            // Bytes, and the filler: only it is that large (the part goes in
            // pieces of k_max_bytes_frame), and reading it would be most of
            // the drain's time.
            if (frame->bytes || frame->payload.size() > 2 * seventhslide::link::k_max_bytes_frame) {
                continue;
            }
            const auto m = nlohmann::json::parse(frame->payload.toStdString());
            const auto type = m.value("type", "");
            if (type == "piece" || type == "part" || type == "change") {
                const auto kind = type == "piece" ? m.value("kind", "") : type;
                if (came.empty() || came.back() != kind) {
                    came.push_back(kind);
                }
            }
        }
    };
    QObject::connect(&pair.far(), &QSslSocket::readyRead, take);
    take();
    // Without a sleep between the runs of events, as wait_until has: the far
    // end takes in 64 KB at a time.
    const auto drained = [&] { return came.size() == 2 && !out.busy(); };
    const seventhslide::test::Deadline deadline(10000);
    while (!drained() && deadline.left() > 0) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    }
    REQUIRE(drained());
    CHECK(came == std::vector<std::string>{"part", "change"});
}

TEST_CASE("What throws as the outbox writes is said to its connection, and nothing more is written",
          "[link][hardening]")
{
    // Qt calls it as what went drains, with nothing to catch what it throws.
    OutboxPair pair;
    int asked = 0;
    pair.shared.upload.set_rate(1'000'000'000);
    pair.out.set_capped([&]() -> bool {
        ++asked;
        throw std::runtime_error("the network could not say");
    });
    std::vector<QString> failed;
    pair.out.set_failed([&](const QString& why) { failed.push_back(why); });
    CHECK_NOTHROW(pair.out.message({{"type", "ping"}}));
    CHECK(failed == std::vector{QStringLiteral("the network could not say")});
    CHECK(asked == 1);
    CHECK_NOTHROW(pair.out.pump());
    CHECK(failed.size() == 1);
    CHECK(asked == 1);
}

TEST_CASE("The outbox says when a media file is no longer going", "[link]")
{
    // What says "Sending" is what is going: each time a file leaves it, the
    // outbox says so, as nothing from the other end does.
    OutboxPair pair;
    auto& out = pair.out;
    const auto& library = pair.libraries.front();
    const auto file = library.media / "audio" / "a.mp3";
    std::filesystem::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << std::string(300 * 1000, 'a');
    // The far end reads all that comes, so nothing waits on it.
    QObject::connect(&pair.far(), &QSslSocket::readyRead, [&] { (void)pair.far().readAll(); });
    std::vector<std::set<std::string>> going_when_told;
    out.set_media_gone([&](const std::string& uid) {
        CHECK(uid == "lib");
        going_when_told.push_back(out.media_going("lib"));
    });

    SECTION("sent")
    {
        out.media(library, "audio/a.mp3", 0);
        CHECK(out.media_going("lib") == std::set<std::string>{"audio/a.mp3"});
        REQUIRE(seventhslide::test::wait_until([&] { return !going_when_told.empty(); }, 10000));
        CHECK(going_when_told.front().empty());
    }
    SECTION("no longer wanted, its hashes still being worked out")
    {
        const HeldThread checks(pair.shared.checks);
        out.media(library, "audio/a.mp3", 0);
        out.cancel_media("lib", "audio/a.mp3");
        REQUIRE(going_when_told.size() == 1);
        CHECK(going_when_told.front().empty());
    }
    SECTION("not there")
    {
        std::filesystem::remove(file);
        out.media(library, "audio/a.mp3", 0);
        CHECK(going_when_told.empty());  // never going
        CHECK(out.media_going("lib").empty());
    }
}

TEST_CASE("Two snapshots that each hold a file the other does not are both fetched, and one that adds nothing is not",
          "[link]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    const auto founded = put_online(church);
    join_library(laptop, church, founded);
    REQUIRE(settle({&church, &laptop}));
    laptop.joins();
    church.snapshot();
    const auto first = church.store.snapshots().front();
    // Each edits, and writes a snapshot, while it hears nothing of the other.
    for (auto* peer : church.link.peers()) {
        peer->close("the laptop went home");
    }
    REQUIRE(settle({&church, &laptop}));
    church.db.exec("UPDATE songs SET key = 'A' WHERE title = 'Amazing Grace'");
    church.snapshot();
    laptop.db.exec("INSERT INTO songs (title, lyrics) VALUES ('Be Thou My Vision', '[V1]\nline')");
    laptop.snapshot();
    laptop.link.connect_to("127.0.0.1", church.port(), church.key(), {{church.uid, laptop.join_entry()}});
    REQUIRE(settle({&church, &laptop}));
    INFO("church: " << why(church) << "; laptop: " << why(laptop));
    const auto newest = [](Computer& c, const std::string& machine) {
        const auto here = c.store.snapshots();
        return std::ranges::count(here, machine_of(machine), &seventhslide::sync::SnapshotName::machine);
    };
    CHECK(newest(church, "laptop") == 1);
    CHECK(newest(laptop, "church") == 1);
    // The church's second holds all its first does.
    const auto at_laptop = laptop.store.snapshots();
    CHECK(std::ranges::find(at_laptop, first) == at_laptop.end());
    CHECK(church.link.settled(church.uid));
    CHECK(laptop.link.settled(church.uid));
}

namespace {

/// A program of one picture, ab12.png.
seventhslide::signage::EditionContent one_picture()
{
    seventhslide::signage::EditionContent content;
    content.program = seventhslide::signage::new_program("Lobby", "UTC");
    content.program.uid = "0123456789abcdef0123456789abcdef";
    seventhslide::model::SignageEntry picture;
    picture.uid = "fedcba9876543210fedcba9876543210";
    picture.item_type = "image";
    picture.data = {{"filename", "ab12.png"}};
    content.program.entries = {picture};
    return content;
}

/// The edition of ``content`` for the signage machine "raw", from ``church``'s
/// media.
std::shared_ptr<const seventhslide::signage::Edition> edition_for_raw(
    const Computer& church, const seventhslide::signage::EditionContent& content)
{
    return std::make_shared<const seventhslide::signage::Edition>(seventhslide::signage::make_edition(
        content, church.uid, machine_of("raw"), seventhslide::signage::digests_in(church.media, {})));
}

/// A Send of ``edition`` to "raw", as the library keeps it: sealed by the
/// church, with the ``files`` the church has of it as it names them.
std::shared_ptr<seventhslide::link::SentSend> sent_to_raw(
    const Computer& church, const std::shared_ptr<const seventhslide::signage::Edition>& edition,
    std::set<std::string> files = {})
{
    auto out = std::make_shared<seventhslide::link::SentSend>();
    const seventhslide::signage::Send send{seventhslide::signage::new_send_uid(),
                                           church.uid,
                                           machine_of("raw"),
                                           edition->index.program,
                                           edition->hash,
                                           seventhslide::signage::send_time_now(),
                                           church.me.machine};
    out->send = seventhslide::signage::unseal_send(seventhslide::signage::seal_send(send, church.me.key));
    out->edition = edition;
    out->files = std::move(files);
    return out;
}

/// The church's connection from ``raw``, once it is ready.
seventhslide::link::Peer* ready_side(Computer& church, const RawPeer& raw)
{
    seventhslide::link::Peer* peer = nullptr;
    REQUIRE(wait_until([&] {
        peer = church_side(church, raw);
        return peer != nullptr && peer->ready();
    }));
    return peer;
}

}  // namespace

TEST_CASE("A computer serves a signage machine what it offers it alone, and only while it is what it offers",
          "[link][signage]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    church.put_file("images/ab12.png", "lilies");
    church.put_file("images/other.png", "not the program's");

    // A signage machine, joining by its invite.
    RawPeer raw("raw");
    REQUIRE(raw.connect_to(church.port()));
    raw.hello(church.uid, church.members().invite(Role::Signage, k_expires, founded.admin), "Lobby screen");
    auto* peer = ready_side(church, raw);

    auto content = one_picture();
    const auto edition = edition_for_raw(church, content);
    REQUIRE(edition->index.files.size() == 1);
    peer->offer_send(church.uid, sent_to_raw(church, edition, {"images/ab12.png"}));
    REQUIRE(raw.run_until("signage_send"));
    const auto offered = raw.first("signage_send");
    CHECK(seventhslide::signage::unseal_send(offered->value("send", std::string())).send.edition == edition->hash);
    CHECK(offered->contains("index"));

    // Its parts and files are served; another file of the library is not.
    const auto& part = edition->index.parts.front().sha256;
    raw.send({{"type", "signage_want"},
              {"library", church.uid},
              {"edition", edition->hash},
              {"parts", {part, part}},
              {"media", {{{"path", "images/other.png"}, {"offset", 0}}}}});
    REQUIRE(raw.run_until("edition_part"));
    REQUIRE(raw.run_until("missing"));
    CHECK(raw.first("missing")->value("path", std::string()) == "images/other.png");
    const auto parts =
        std::ranges::count_if(raw.got, [](const auto& m) { return m.value("type", "") == "edition_part"; });
    CHECK(parts == 1);  // asked twice, sent once

    // Another offered in its place: the first is gone.
    content.program.name = "Front lobby";
    const auto next = edition_for_raw(church, content);
    // The church has the picture no more as the edition names it.
    peer->offer_send(church.uid, sent_to_raw(church, next));
    raw.send({{"type", "signage_want"}, {"library", church.uid}, {"edition", edition->hash}, {"parts", {part}}});
    REQUIRE(raw.run_until("signage_gone"));
    CHECK(raw.first("signage_gone")->value("edition", std::string()) == edition->hash);
    // A file of it the church has not got as it names it: another computer
    // may have.
    raw.got.clear();
    raw.send({{"type", "signage_want"},
              {"library", church.uid},
              {"edition", next->hash},
              {"parts", nlohmann::json::array()},
              {"media", {{{"path", "images/ab12.png"}, {"offset", 0}}}}});
    REQUIRE(raw.run_until("missing"));
    CHECK(raw.first("missing")->value("path", std::string()) == "images/ab12.png");
}

TEST_CASE("An edition's part asked for before a signage machine offers its library again is sent all the same",
          "[link][signage][hardening]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    church.put_file("images/ab12.png", "lilies");
    RawPeer raw("raw");
    REQUIRE(raw.connect_to(church.port()));
    raw.hello(church.uid, church.members().invite(Role::Signage, k_expires, founded.admin), "Lobby screen");
    auto* peer = ready_side(church, raw);
    REQUIRE(raw.run_until("have"));

    const auto edition = edition_for_raw(church, one_picture());
    peer->offer_send(church.uid, sent_to_raw(church, edition));
    REQUIRE(raw.run_until("signage_send"));

    // A member list entry asked for, waiting to be read; a part of the
    // edition asked for after it, waiting behind it.
    HeldThread entries(church.link.shared().entries);
    raw.got.clear();
    raw.want_entries(church.uid, {founding_of(church)});
    raw.send({{"type", "signage_want"},
              {"library", church.uid},
              {"edition", edition->hash},
              {"parts", {edition->index.parts.front().sha256}}});
    REQUIRE(wait_until([&] { return peer->moving(church.uid); }));
    // Offered again: what it asked of the library is over, but the edition
    // goes on, at both ends.
    raw.send({{"type", "offer"}, {"library", church.uid}, {"name", "Lobby screen"}});
    REQUIRE(raw.run_until("have"));
    entries.release();
    REQUIRE(raw.run_until("edition_part"));
    CHECK(raw.first("edition_part")->value("edition", std::string()) == edition->hash);
    CHECK(raw.first("member") == nullptr);
    CHECK(raw.connected());
}

TEST_CASE("A founding that comes before this computer's own join entry waits for it", "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    const auto founded = put_online(church);
    const auto code = church.members().invite(Role::Editor, k_expires, founded.admin);
    laptop.share(church.uid);
    laptop.members().join(seventhslide::sync::read_invite(code));
    // Offered as it joins, while its own entry is not written yet.
    const auto entry = entry_text(laptop.store, machine_of("laptop"), 1);
    std::filesystem::remove_all(laptop.root.path / "sync" / "members" / laptop.me.machine);
    REQUIRE(entry_numbers(laptop.store, machine_of("laptop")).empty());
    laptop.reread();
    laptop.link.connect_to("127.0.0.1", church.port(), church.key(), {{church.uid, entry}});
    REQUIRE(settle({&church, &laptop}));
    CHECK(laptop.link.peer_with(church.key()) != nullptr);
    CHECK_FALSE(laptop.list().founded());
    CHECK(laptop.refused.empty());

    // Written, the founding is asked for again over the same connection.
    keep_entry(laptop.store, entry);
    laptop.changed(church.uid);
    REQUIRE(settle({&church, &laptop}));
    INFO("laptop refused: " << (laptop.refused.empty() ? "" : laptop.refused.front().toStdString()));
    CHECK(laptop.list().founded());
    CHECK(laptop.list().find(machine_of("laptop")) != nullptr);
    CHECK(laptop.closed.empty());
}

TEST_CASE("What the member list did not let in is asked for again once it may", "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    Computer pew{"pew", "Pew computer"};
    Computer laptop{"laptop", "Laptop"};
    const auto founded = put_online(church);
    const auto fetch = [&](Computer& c, Role role) {
        join_library(c, church, founded, role);
        REQUIRE(settle({&church, &c}));
    };
    fetch(pew, Role::Editor);
    fetch(laptop, Role::Viewer);
    REQUIRE(settle({&church, &pew, &laptop}));
    REQUIRE(pew.list().find(machine_of("laptop")) != nullptr);
    // The laptop is away, the pew computer connected.
    for (auto* p : std::vector(laptop.link.peers())) {
        p->close(QStringLiteral("away"));
    }
    run_events_for(0);

    SECTION("a note of a computer made an editor")
    {
        // Both at once: the note is asked for, and comes, before the entry.
        church.members().set_role(machine_of("laptop"), Role::Editor, founded.admin);
        seventhslide::sync::LogBook notes(church.store, laptop.me, church.uid);
        notes.post_message("Can I sing this one?");
        notes.post_message("In D");
        church.changed();
        REQUIRE(settle({&church, &pew}));
        CHECK(pew.list().find(machine_of("laptop"))->role == Role::Editor);
        CHECK(pew.store.sequences(Numbered::Log, machine_of("laptop")) == std::vector<std::int64_t>{1, 2});
    }
    SECTION("a snapshot of a computer made an editor")
    {
        seventhslide::test::TempDir dir;
        std::filesystem::copy(church.root.path / "sync", dir.path / "sync", std::filesystem::copy_options::recursive);
        FolderStore later(dir.path / "sync");
        MemberLog(later, church.me, church.uid).set_role(machine_of("laptop"), Role::Editor, founded.admin);
        const auto last = entry_numbers(later, "church").back();
        const auto promotion = entry_text(later, "church", last);
        keep_entry(laptop.store, promotion);
        REQUIRE(laptop.joins().files_applied > 0);
        laptop.db.exec("UPDATE songs SET key = 'D'");
        REQUIRE(laptop.sync().files_sent > 0);
        laptop.snapshot();
        const auto name = laptop.store.snapshots().back();
        REQUIRE(name.machine == machine_of("laptop"));
        // Its snapshot first, as through another connection.
        for (const auto& part : label_of(laptop, name).parts) {
            if (!church.store.keep_part(part.sha256)) {
                church.store.write_part(part.sha256, laptop.store.read_part(part.sha256));
            }
        }
        church.store.write_snapshot(name, laptop.store.read_snapshot(name));
        church.changed();
        REQUIRE(settle({&church, &pew}));
        const auto held = [&] {
            const auto names = pew.store.snapshots();
            return std::ranges::find(names, name) != names.end();
        };
        CHECK_FALSE(held());
        const auto refused = pew.refused.size();
        CHECK(refused > 0);
        // What lets nobody write has nothing asked for again.
        MemberLog(church.store, laptop.me, church.uid).rename("Balcony laptop");
        church.changed();
        REQUIRE(settle({&church, &pew}));
        CHECK(pew.list().find(machine_of("laptop"))->name == "Balcony laptop");
        CHECK(pew.refused.size() == refused);
        keep_entry(church.store, promotion);
        church.changed();
        REQUIRE(settle({&church, &pew}));
        CHECK(held());
    }
    SECTION("an admin key")
    {
        // The new key first, as through another connection.
        seventhslide::test::TempDir dir;
        std::filesystem::copy(church.root.path / "sync", dir.path / "sync", std::filesystem::copy_options::recursive);
        FolderStore later(dir.path / "sync");
        const auto changed = MemberLog(later, church.me, church.uid).replace_admin("roses of sharon", founded.admin, k_quick);
        const auto fingerprint = changed.admin.public_key().fingerprint();
        church.store.write_admin_key(fingerprint, later.read_admin_key(fingerprint));
        church.changed();
        REQUIRE(settle({&church, &pew}));
        const auto held = [&] {
            const auto keys = pew.store.admin_keys();
            return std::ranges::find(keys, fingerprint) != keys.end();
        };
        CHECK_FALSE(held());
        const auto last = entry_numbers(later, "church").back();
        keep_entry(church.store, entry_text(later, "church", last));
        church.changed();
        REQUIRE(settle({&church, &pew}));
        REQUIRE(*pew.list().admin == changed.admin.public_key());
        CHECK(held());
    }
}

namespace {

/// ``laptop`` joins ``church``'s library over the one connection, and is in
/// step with it.
void join_in_step(Computer& church, Computer& laptop, const MemberLog::Founded& founded)
{
    join_library(laptop, church, founded);
    REQUIRE(settle({&church, &laptop}));
    laptop.joins();
    laptop.sync();
    REQUIRE(settle({&church, &laptop}));
    REQUIRE(church.link.peers().size() == 1);
}

/// The church and a laptop that joined its library, in step.
struct Joined {
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    MemberLog::Founded founded = put_online(church);
    Joined() { join_in_step(church, laptop, founded); }
};

/// ``Joined``, with a second library of the church's, the school, which the
/// laptop has an invite to and has not offered yet.
struct SecondLibrary : Joined {
    seventhslide::test::TempDir second;
    std::string school = std::string(32, 'e');
    std::shared_ptr<FaultStore> at_church = std::make_shared<FaultStore>(second.path / "church" / "sync");
    std::shared_ptr<FaultStore> at_laptop = std::make_shared<FaultStore>(second.path / "laptop" / "sync");
    /// The laptop's join entry in it.
    std::string entry;
    SecondLibrary()
    {
        const auto school_founded = MemberLog(*at_church, church.me, school).found(k_passphrase, k_quick);
        church.link.add_library({school, church.me.machine, at_church, second.path / "church" / "media", {}, {}, {}});
        const auto code = MemberLog(*at_church, church.me, school).invite(Role::Editor, k_expires, school_founded.admin);
        laptop.link.add_library({school, laptop.me.machine, at_laptop, second.path / "laptop" / "media", {}, {}, {}});
        MemberLog(*at_laptop, laptop.me, school).join(seventhslide::sync::read_invite(code));
        const auto read = seventhslide::sync::member_list(*at_laptop, school);
        REQUIRE(read.now() != nullptr);
        const auto own = seventhslide::sync::own_invite(*read.now(), laptop.me.machine);
        REQUIRE(own.has_value());
        entry = own->entry;
    }
};

}  // namespace

TEST_CASE("A connection waits while the member list cannot be read, and goes on as it was once it can", "[link]")
{
    Joined j;
    auto& church = j.church;
    auto& laptop = j.laptop;
    auto* laptop_there = church.link.peers().front();
    const auto in_step = [&] {
        return church.store.sequences(Numbered::Changes, machine_of("laptop"))
               == laptop.store.sequences(Numbered::Changes, machine_of("laptop"));
    };
    {
        const auto members = seventhslide::test::unlistable(*church.faults, "members/");
        // Not taken back from the laptop: the list says nothing now.
        church.changed();
        CHECK(laptop_there->libraries().contains(church.uid));
        // An edit on the laptop meanwhile is not asked for.
        laptop.db.exec("UPDATE songs SET key = 'D' WHERE title = 'Amazing Grace'");
        REQUIRE(laptop.sync().sent.size() == 1);
        REQUIRE(settle({&church, &laptop}));
        CHECK_FALSE(in_step());
        CHECK(fetches_nothing(church));
        CHECK(church.link.peers() == std::vector<seventhslide::link::Peer*>{laptop_there});
        CHECK(laptop_there->libraries().contains(church.uid));
    }
    // Asked for once the list can be read, by no word from outside, over the
    // same connection.
    REQUIRE(wait_until(in_step));
    CHECK(church.link.peers() == std::vector<seventhslide::link::Peer*>{laptop_there});
    INFO(why(church) << " / " << why(laptop));
    CHECK(church.closed.empty());
    CHECK(laptop.closed.empty());
}

TEST_CASE("A library offered while its member list cannot be read is shared over the same connection once it can",
          "[link]")
{
    SecondLibrary j;
    auto& church = j.church;
    auto& laptop = j.laptop;
    auto* laptop_there = church.link.peers().front();
    auto* church_there = laptop.link.peers().front();

    auto members = seventhslide::test::unlistable(j.at_church->plan(), "members/");
    church.reread(j.school);
    // The laptop joins the school over the connection it has.
    REQUIRE(laptop.link.connect_to("127.0.0.1", church.port(), church.key(), {{j.school, j.entry}}) == church_there);
    REQUIRE(settle({&church, &laptop}));
    // Not shared, and the connection not closed for it.
    CHECK_FALSE(laptop_there->libraries().contains(j.school));
    CHECK(laptop_there->libraries().contains(church.uid));
    CHECK(entry_numbers(*j.at_laptop, "church").empty());

    members.end();
    // Taken as it was offered, by no word from outside: the laptop has the
    // school's list.
    REQUIRE(wait_until([&] { return !entry_numbers(*j.at_laptop, "church").empty(); }));
    CHECK(laptop_there->libraries().contains(j.school));
    CHECK(church.link.peers() == std::vector<seventhslide::link::Peer*>{laptop_there});
    INFO(why(church) << " / " << why(laptop));
    CHECK(church.closed.empty());
    CHECK(laptop.closed.empty());
}

namespace {

/// ``SecondLibrary``, the laptop sharing the school too, over the same
/// connection.
struct TwoJoined : SecondLibrary {
    TwoJoined()
    {
        REQUIRE(laptop.link.connect_to("127.0.0.1", church.port(), church.key(), {{school, entry}})
                == laptop.link.peers().front());
        REQUIRE(wait_until([&] { return entry_numbers(*at_church, machine_of("laptop")).size() == 1; }));
        REQUIRE(settle({&church, &laptop}));
        REQUIRE(church.link.peers().front()->libraries() == std::set<std::string>{church.uid, school});
    }
    /// Whether the school's newest entry of the church's is on the laptop.
    [[nodiscard]] bool school_in_step() const
    {
        return entry_numbers(*at_laptop, "church") == entry_numbers(*at_church, "church");
    }
};

}  // namespace

TEST_CASE("A library two connected computers come to share by a third is shared over the connection they have",
          "[link]")
{
    SecondLibrary j;
    auto& church = j.church;
    auto& laptop = j.laptop;
    auto* laptop_there = church.link.peers().front();
    // The laptop joined the school through another computer, by which its join comes to
    // the church, and the list to the laptop, in any order.
    const auto at_church = [&] { keep_entry(*j.at_church, j.entry); };
    const auto at_laptop = [&] { copy_member_entries(*j.at_church, *j.at_laptop); };
    SECTION("the church first")
    {
        at_church();
        church.changed(j.school);
        REQUIRE(settle({&church, &laptop}));
        CHECK_FALSE(laptop.link.peers().front()->libraries().contains(j.school));
        at_laptop();
        laptop.changed(j.school);
    }
    SECTION("the laptop first")
    {
        at_laptop();
        laptop.changed(j.school);
        REQUIRE(settle({&church, &laptop}));
        CHECK_FALSE(laptop_there->libraries().contains(j.school));
        at_church();
        church.changed(j.school);
    }
    SECTION("both at once")
    {
        at_church();
        at_laptop();
        church.changed(j.school);
        laptop.changed(j.school);
    }
    REQUIRE(settle({&church, &laptop}));
    CHECK(laptop_there->libraries().contains(j.school));
    CHECK(laptop.link.peers().front()->libraries().contains(j.school));
    CHECK(church.link.peers() == std::vector<seventhslide::link::Peer*>{laptop_there});
    // Each hears of what the other writes from now on.
    MemberLog(*j.at_church, church.me, j.school).set_addresses({"192.0.2.7:7433"});
    church.changed(j.school);
    MemberLog(*j.at_laptop, laptop.me, j.school).set_addresses({"192.0.2.8:7433"});
    laptop.changed(j.school);
    REQUIRE(settle({&church, &laptop}));
    CHECK(entry_numbers(*j.at_laptop, "church") == entry_numbers(*j.at_church, "church"));
    CHECK(entry_numbers(*j.at_laptop, "laptop") == entry_numbers(*j.at_church, "laptop"));
}

TEST_CASE("A library a computer left and joined again is shared again over a connection kept by another library",
          "[link]")
{
    TwoJoined j;
    auto& church = j.church;
    auto& laptop = j.laptop;
    auto* laptop_there = church.link.peers().front();
    // The church hears of the leave first.
    MemberLog(*j.at_laptop, laptop.me, j.school).leave();
    copy_member_entries(*j.at_laptop, *j.at_church);
    church.changed(j.school);
    REQUIRE(settle({&church, &laptop}));
    REQUIRE_FALSE(laptop_there->libraries().contains(j.school));
    REQUIRE(laptop_there->libraries().contains(church.uid));

    const Identity again{machine_of("laptop-2"), "Laptop", laptop.me.key};
    MemberLog log(*j.at_church, church.me, j.school);
    const auto admin = log.unlock_admin(k_passphrase);
    REQUIRE(admin);
    const auto code = log.invite(Role::Viewer, k_expires, *admin);
    MemberLog(*j.at_church, again, j.school).join(seventhslide::sync::read_invite(code));
    church.changed(j.school);
    REQUIRE(settle({&church, &laptop}));
    CHECK(laptop_there->libraries().contains(j.school));
    CHECK(j.school_in_step());
    CHECK(church.link.peers() == std::vector<seventhslide::link::Peer*>{laptop_there});
}

TEST_CASE("A computer removed while it waits for a file it asked for learns of its removal at once", "[link]")
{
    Joined j;
    auto& church = j.church;
    auto& laptop = j.laptop;
    auto* laptop_there = church.link.peers().front();
    // No file is read at the church for now.
    HeldThread files(church.link.shared().files);
    church.db.exec("UPDATE songs SET key = 'D' WHERE title = 'Amazing Grace'");
    REQUIRE(church.sync().sent.size() == 1);
    SECTION("Asked for before the church took the library back")
    {
        REQUIRE(wait_until([&] { return laptop_there->moving(church.uid); }));
    }
    SECTION("Asked for as it took it back")
    {
        CHECK_FALSE(laptop_there->moving(church.uid));
    }
    church.members().remove(machine_of("laptop"), j.founded.admin);
    church.changed();
    files.release();
    CHECK(wait_until([&] { return laptop.list().find(machine_of("laptop"))->removed; }));
    CHECK(laptop.store.sequences(Numbered::Changes, "church").size()
          < church.store.sequences(Numbered::Changes, "church").size());
}

TEST_CASE("A computer removed while what is here cannot be said is taken back all the same", "[link]")
{
    Joined j;
    auto& church = j.church;
    church.members().remove(machine_of("laptop"), j.founded.admin);
    const auto admin_keys = seventhslide::test::unlistable(*church.faults, "admin_keys/");
    church.changed();
    // By the list alone, which can be read: no connection serves it the library.
    CHECK(wait_until([&] {
        return std::ranges::none_of(church.link.peers(), [&](seventhslide::link::Peer* peer) {
            return peer->libraries().contains(church.uid);
        });
    }));
}

namespace {

/// ``TwoJoined``, the laptop missing pictures the church has: of the church's
/// library more than a connection is asked for at once, and one of the school's.
struct TwoLacking : TwoJoined {
    using Lacking = std::function<std::vector<seventhslide::db::MediaDigest>()>;
    Lacking of_church = lacking(church.media, laptop.media, 2 * static_cast<int>(k_media_at_once));
    Lacking of_school = lacking(second.path / "church" / "media", second.path / "laptop" / "media", 1);
    TwoLacking()
    {
        laptop.link.add_library({church.uid, laptop.me.machine, laptop.shared_store, laptop.media, laptop.pieces,
                                 of_church, {}, {}});
        laptop.link.add_library(
            {school, laptop.me.machine, at_laptop, second.path / "laptop" / "media", {}, of_school, {}, {}});
    }

private:
    /// ``count`` pictures put in ``there``: those not in ``here`` yet.
    [[nodiscard]] Lacking lacking(const std::filesystem::path& there, const std::filesystem::path& here, int count) const
    {
        std::vector<seventhslide::db::MediaDigest> files;
        for (const auto& [path, bytes] : pictures(count)) {
            std::filesystem::create_directories((there / path).parent_path());
            std::ofstream(there / path, std::ios::binary) << bytes;
            files.push_back(Arrivals::digest_of(path, bytes, second.path / "scratch"));
        }
        return [files, here] {
            auto out = files;
            std::erase_if(out, [&](const auto& file) { return std::filesystem::exists(here / file.path); });
            return out;
        };
    }
};

}  // namespace

TEST_CASE("The media of every library shared over a connection comes, however much one of them is missing",
          "[link][routes]")
{
    TwoLacking j;
    REQUIRE(wait_until([&] { return j.of_church().empty() && j.of_school().empty(); }));
    REQUIRE(settle({&j.church, &j.laptop}));
    CHECK(fetches_nothing(j.laptop));
    CHECK(j.laptop.refused.empty());
}

TEST_CASE("Media a computer stops sending of one library leaves its room to another's", "[link][routes]")
{
    FakeClock clock;
    TwoLacking j;
    auto& church = j.church;
    auto& laptop = j.laptop;
    clock.use_for(laptop.link);
    {
        // The church's pictures take all the room there is, and none is sent:
        // the church's computer takes its library offline.
        const HeldThread held(church.link.shared().checks);
        REQUIRE(wait_until([&] {
            return laptop.link.media_coming(church.uid).size() >= k_media_at_once
                   && laptop.link.peers().front()->told(j.school);
        }));
        church.link.remove_library(church.uid);
    }
    // At once: the clock stands still.
    REQUIRE(wait_until([&] { return j.of_school().empty(); }));
    CHECK_FALSE(j.of_church().empty());
}

TEST_CASE("A library whose member list cannot be read as a connection is made is shared over it once it can",
          "[link]")
{
    TwoJoined j;
    auto& church = j.church;
    auto& laptop = j.laptop;
    church.link.peers().front()->close(QStringLiteral("Gone a moment"));
    REQUIRE(wait_until([&] { return church.link.peers().empty() && laptop.link.peers().empty(); }));

    auto members = seventhslide::test::unlistable(j.at_church->plan(), "members/");
    church.reread(j.school);
    // Made again: the church's library is shared over it, and the school not.
    REQUIRE(laptop.link.connect_to("127.0.0.1", church.port(), church.key(), {}) != nullptr);
    REQUIRE(wait_until([&] { return church.link.peers().size() == 1 && church.link.peers().front()->ready(); }));
    REQUIRE(settle({&church, &laptop}));
    auto* laptop_there = church.link.peers().front();
    CHECK(laptop_there->libraries() == std::set<std::string>{church.uid});

    members.end();
    // Shared over the same connection, by no word from outside, and what the
    // church writes there comes.
    REQUIRE(wait_until([&] { return laptop_there->libraries().contains(j.school); }));
    MemberLog(*j.at_church, church.me, j.school).rename("Church office");
    church.changed(j.school);
    CHECK(wait_until([&] { return j.school_in_step(); }));
    CHECK(church.link.peers() == std::vector<seventhslide::link::Peer*>{laptop_there});
}

TEST_CASE("A library whose files cannot be listed waits, and the connection goes on with the others", "[link]")
{
    TwoJoined j;
    auto& church = j.church;
    auto& laptop = j.laptop;
    auto* laptop_there = church.link.peers().front();
    const auto admin_keys = j.second.path / "church" / "sync" / "admin_keys";
    REQUIRE(std::filesystem::is_directory(admin_keys));
    {
        const auto unlistable = seventhslide::test::unlistable(j.at_church->plan(), "admin_keys/");
        // The school cannot say what it has; the church's library is not held
        // up by it.
        MemberLog(*j.at_church, church.me, j.school).rename("Church office");
        church.changed(j.school);
        church.db.exec("UPDATE songs SET key = 'D' WHERE title = 'Amazing Grace'");
        REQUIRE(church.sync().sent.size() == 1);
        INFO(why(church) << " / " << why(laptop));
        REQUIRE(wait_until([&] {
            return laptop.store.sequences(Numbered::Changes, "church")
                   == church.store.sequences(Numbered::Changes, "church");
        }));
        REQUIRE(settle({&church, &laptop}));
        CHECK_FALSE(j.school_in_step());
        CHECK(church.link.peers() == std::vector<seventhslide::link::Peer*>{laptop_there});
        // Nothing of the school is waited for meanwhile (Sync Now): not the
        // church's new entry, which the laptop lacks. What is here of it is not
        // known, so neither is that it is all here.
        CHECK_FALSE(church.link.has_all_of(j.school));
        CHECK_FALSE(church.link.busy());
        CHECK_FALSE(church.link.others_lack_own());
    }
    // Once it can, by no word from outside, over the same connection.
    REQUIRE(wait_until([&] { return j.school_in_step(); }));
    CHECK(church.link.peers() == std::vector<seventhslide::link::Peer*>{laptop_there});
    INFO(why(church) << " / " << why(laptop));
    CHECK(church.closed.empty());
    CHECK(laptop.closed.empty());
}

TEST_CASE("A new invite offered while the member list cannot be read lets its computer in once it can", "[link]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    RawPeer raw("raw");
    const auto first = admit(raw, church, founded);
    const auto second = church.members().invite(Role::Editor, k_expires, founded.admin);
    {
        const auto members = seventhslide::test::unlistable(*church.faults, "members/");
        church.reread();
        raw.send({{"type", "offer"}, {"library", church.uid},
                  {"join", raw.join_entry(church.uid, second, machine_of("raw-2"))}});
        raw.got.clear();
        REQUIRE(raw.run_until("have"));
    }
    church.changed();
    // The first is withdrawn: the second, kept while the list could not be
    // read, still lets it in.
    church.members().withdraw_invite(seventhslide::sync::read_invite(first).invite.id, founded.admin);
    church.changed();
    raw.got.clear();
    ask(raw, church.uid, 1);
    CHECK(raw.run_until("change"));
    CHECK(raw.connected());
}

TEST_CASE("A library held back by what it cannot say waits for nothing the other end has", "[link]")
{
    TwoJoined j;
    auto& church = j.church;
    auto& laptop = j.laptop;
    auto* laptop_there = church.link.peers().front();
    const auto unlistable = seventhslide::test::unlistable(j.at_church->plan(), "admin_keys/");
    MemberLog(*j.at_church, church.me, j.school).rename("Church office");
    church.changed(j.school);
    // A change file the laptop has: not asked for, and never taken to be all here.
    j.at_laptop->write(Numbered::Changes, machine_of("laptop"), 1, R"({"change":1})");
    laptop.changed(j.school);
    REQUIRE(wait_until(
        [&] { return laptop_there->their_last(j.school, Numbered::Changes, machine_of("laptop")) == 1; }));
    REQUIRE(settle({&church, &laptop}));
    CHECK(j.at_church->sequences(Numbered::Changes, machine_of("laptop")).empty());
    CHECK_FALSE(church.link.has_all_of(j.school));
    CHECK_FALSE(church.link.busy());
}

TEST_CASE("A name and update settings sent to a signage machine whose member list cannot be read are taken once it can",
          "[link][signage]")
{
    using seventhslide::update::UpdateHours;
    using seventhslide::update::UpdateSettings;
    Computer church{"church", "Church PC"};
    Computer sign{"sign", "Lobby screen"};
    const auto founded = put_online(church);
    join_library(sign, church, founded, Role::Signage);
    REQUIRE(settle({&church, &sign}));
    std::vector<UpdateSettings> taken;
    std::vector<std::string> names;
    int checks = 0;
    QObject::connect(&sign.link, &Link::name_set, &sign.link,
                     [&](const std::string&, const std::string& name) { names.push_back(name); });
    QObject::connect(&sign.link, &Link::update_settings_set, &sign.link,
                     [&](const std::string&, const UpdateSettings& settings) { taken.push_back(settings); });
    QObject::connect(&sign.link, &Link::update_check_asked, &sign.link, [&](const std::string&) { ++checks; });
    auto* sign_there = church.link.peers().front();
    REQUIRE(sign_there->machine_in(church.uid) == sign.me.machine);
    {
        const auto members = seventhslide::test::unlistable(*sign.faults, "members/");
        sign.reread();
        // Two of each, then a check: the newest is held, and the check.
        sign_there->send_machine_name(church.uid, "Hall screen");
        sign_there->send_machine_name(church.uid, "Porch screen");
        sign_there->send_update_settings(church.uid, {false, UpdateHours{60, 120}});
        sign_there->send_update_settings(church.uid, {true, UpdateHours{120, 180}});
        sign_there->send_check_updates(church.uid);
        REQUIRE(settle({&church, &sign}));
        CHECK(names.empty());
        CHECK(taken.empty());
        CHECK(checks == 0);
    }
    REQUIRE(wait_until([&] { return taken.size() == 1 && checks == 1; }));
    CHECK(names == std::vector<std::string>{"Porch screen"});
    CHECK(taken.front() == UpdateSettings{true, UpdateHours{120, 180}});
    REQUIRE(settle({&church, &sign}));
    CHECK(taken.size() == 1);
    CHECK(checks == 1);
    CHECK(church.link.peers() == std::vector<seventhslide::link::Peer*>{sign_there});
}

TEST_CASE("A member list entry that comes while the list here cannot be read waits, and is stored once it can",
          "[link]")
{
    Joined j;
    auto& church = j.church;
    auto& laptop = j.laptop;
    church.members().rename("Church office");
    const auto n = entry_numbers(church.store, "church").back();
    const auto name = "member/" + entry_digest(church.store, "church", n);
    church.changed();
    // Asked for, it is not read there for now.
    auto held = church.faults->scoped({.ops = {StoreOp::Read}, .under = "members/", .fault = Fault::Held});
    REQUIRE(wait_until([&] { return laptop.link.shared().fetches.claimed(church.uid, name); }));

    auto members = seventhslide::test::unlistable(*laptop.faults, "members/");
    held.end();
    church.faults->let_all();
    // Come, and neither kept nor refused: let go of, to be asked for again.
    REQUIRE(wait_until([&] { return !laptop.link.shared().fetches.claimed(church.uid, name); }));
    CHECK(laptop.refused.empty());

    members.end();
    REQUIRE(wait_until([&] {
        const auto here = entry_numbers(laptop.store, "church");
        return !here.empty() && here.back() == n;
    }));
    CHECK(laptop.refused.empty());
    INFO(why(church) << " / " << why(laptop));
    CHECK(laptop.closed.empty());
}

namespace {

/// How many times ``raw`` got the member list entry named ``digest``.
std::ptrdiff_t got_entry(const RawPeer& raw, const std::string& digest)
{
    return std::ranges::count_if(raw.got, [&](const nlohmann::json& m) {
        return m.value("type", "") == "member" && m.value("digest", "") == digest;
    });
}

/// How many ``type`` messages ``raw`` got of ``machine``'s file ``n``.
std::ptrdiff_t got_of(const RawPeer& raw, const std::string& type, const std::string& machine, std::int64_t n)
{
    return std::ranges::count_if(raw.got, [&](const nlohmann::json& m) {
        return m.value("type", "") == type && m.value("machine", "") == machine && m.value("sequence", 0) == n;
    });
}

/// How many ``want`` messages ``raw`` got that name ``file``.
std::ptrdiff_t wants_of(const RawPeer& raw, const std::string& file)
{
    return std::ranges::count_if(raw.got, [&](const nlohmann::json& m) {
        return m.value("type", "") == "want" && m.dump().find(file) != std::string::npos;
    });
}

}  // namespace

TEST_CASE("Whose it is that something sent was not taken follows from where it failed", "[link]")
{
    using seventhslide::link::Put;
    // Each stage, failing each way: none fails after one has.
    enum class Fail { None, NotYet, There, Other };
    const auto fail = [](Fail how) {
        switch (how) {
        case Fail::None:
            return;
        case Fail::NotYet:
            throw seventhslide::sync::NotYet("not yet");
        case Fail::There:
            throw seventhslide::sync::AlreadyThere("there already");
        case Fail::Other:
            throw std::runtime_error("broken");
        }
    };
    struct Case {
        Fail here, check, keep;
        Put put;
    };
    const auto c = GENERATE(Case{Fail::None, Fail::None, Fail::None, Put::Stored},
                            Case{Fail::NotYet, Fail::None, Fail::None, Put::NotYet},
                            Case{Fail::There, Fail::None, Fail::None, Put::Ours},
                            Case{Fail::Other, Fail::None, Fail::None, Put::Ours},
                            Case{Fail::None, Fail::NotYet, Fail::None, Put::NotYet},
                            Case{Fail::None, Fail::There, Fail::None, Put::Bad},
                            Case{Fail::None, Fail::Other, Fail::None, Put::Bad},
                            Case{Fail::None, Fail::None, Fail::NotYet, Put::Ours},
                            Case{Fail::None, Fail::None, Fail::There, Put::Had},
                            Case{Fail::None, Fail::None, Fail::Other, Put::Ours});
    int ran = 0;
    const auto taken = seventhslide::link::put(
        [&] {
            ++ran;
            fail(c.here);
            return 7;
        },
        [&](int ready) {
            CHECK(ready == 7);
            ++ran;
            fail(c.check);
        },
        [&](int) {
            ++ran;
            fail(c.keep);
        });
    CHECK(taken.put == c.put);
    CHECK(taken.kept() == (c.put == Put::Stored || c.put == Put::Had));
    // Why, but for what is in the store.
    CHECK(taken.why.empty() == taken.kept());
    const int stages = c.here != Fail::None ? 1 : c.check != Fail::None ? 2 : 3;
    CHECK(ran == stages);
}

TEST_CASE("An entry, a file, a part or media, a piece of one, or its being missing answers; nothing else does",
          "[link]")
{
    using seventhslide::link::is_answer;
    // Each a message a connection takes, with what was asked for in it.
    for (const auto* type : {"member", "log", "admin_key", "change", "snapshot", "part", "edition_part", "piece",
                             "pieces", "media", "missing"}) {
        INFO(type);
        CHECK(is_answer(type));
    }
    // What the other end asks, offers, or says of itself: the rest of the
    // messages a connection takes.
    for (const auto* type : {"hello", "have", "have_media", "coming", "want", "cancel", "offer", "pause", "ping",
                             "introduce", "met", "signage_status", "signage_send", "signage_want", "signage_gone",
                             "machine_name", "update_settings", "check_updates", ""}) {
        INFO(type);
        CHECK_FALSE(is_answer(type));
    }
}

TEST_CASE("A signage machine's change file is refused as the other computer's, never this computer's trouble",
          "[link][signage]")
{
    using seventhslide::link::Put;
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    // A signage machine, joined by its invite.
    RawPeer raw("sign");
    keep_entry(church.store,
               raw.join_entry(church.uid, church.members().invite(Role::Signage, k_expires, founded.admin)));
    REQUIRE(church.list().find(machine_of("sign")) != nullptr);
    REQUIRE(church.list().find(machine_of("sign"))->role == Role::Signage);

    // Its own, signed by it: no change file of a signage machine is one.
    seventhslide::sync::FileChanges file;
    file.file = {machine_of("sign"), 1};
    file.last = 1;
    file.counter = 1;
    file.records[{"songs", std::string(32, 'a')}].fields["title"].value = "Joy";
    const auto text = seventhslide::sync::write_change_file({church.uid, "Sign", "2026-12-25T10:00:00Z"}, file,
                                                            raw.me.key).text;
    // Checked as a file that came is: by the gate on the list here.
    const auto taken = seventhslide::link::put(
        [&] { return church.list(); },
        [&](const seventhslide::sync::Members& list) {
            (void)seventhslide::sync::Gate(list).changes(file.file, text);
        },
        [&](const seventhslide::sync::Members&) { FAIL("kept"); });
    CHECK(taken.put == Put::Bad);
    CHECK_THAT(taken.why, ContainsSubstring("signage machine"));
}

TEST_CASE("A want lost while a library was let go of and taken up again is asked again", "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    const auto founded = put_online(church);
    join_in_step(church, laptop, founded);
    auto* laptop_there = church.link.peers().front();
    const auto in_step = [&] {
        return laptop.store.sequences(Numbered::Changes, "church") == church.store.sequences(Numbered::Changes, "church");
    };
    // The church reads no change file for now: the laptop's ask of one waits
    // there to be read.
    HeldThread files(church.link.shared().files);
    church.db.exec("UPDATE songs SET key = 'D' WHERE title = 'Amazing Grace'");
    REQUIRE(church.sync().sent.size() == 1);
    REQUIRE(wait_until([&] { return laptop_there->moving(church.uid); }));
    // Let go of there and taken up again: what it was to send goes with it,
    // and the laptop, offered the library again, asks anew.
    church.link.remove_library(church.uid);
    files.release();
    church.share(church.uid);
    REQUIRE(wait_until([&] { return in_step() && !laptop.link.busy(); }));
    // And goes on over the same connection.
    church.db.exec("UPDATE songs SET key = 'E' WHERE title = 'Amazing Grace'");
    REQUIRE(church.sync().sent.size() == 1);
    REQUIRE(wait_until([&] { return in_step() && !laptop.link.busy(); }));
    CHECK(church.link.peers() == std::vector<seventhslide::link::Peer*>{laptop_there});
    INFO(why(church) << " / " << why(laptop));
    CHECK(church.closed.empty());
    CHECK(laptop.closed.empty());
}

TEST_CASE("What was asked before a library is offered again is not sent after it", "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    RawPeer raw("raw");
    join_raw(raw, church, founded);
    auto* raw_there = church_side(church, raw);
    REQUIRE(raw_there != nullptr);
    const auto last = entry_digest(church.store, "church", entry_numbers(church.store, "church").back());
    REQUIRE(last != founding_of(church));
    // Asked for, and waiting to be read.
    HeldThread entries(church.link.shared().entries);
    raw.want_entries(church.uid, {founding_of(church)});
    REQUIRE(wait_until([&] { return raw_there->moving(church.uid); }));
    // Offered again there: it has forgotten what it asked, and is sent none of
    // it.
    raw.send({{"type", "offer"}, {"library", church.uid}, {"name", "Raw"}});
    REQUIRE(wait_until([&] { return !raw_there->moving(church.uid); }));
    entries.release();
    // What it asks anew is sent, in turn: once.
    raw.want_entries(church.uid, {founding_of(church), last});
    REQUIRE(run_until(raw, [&] { return got_entry(raw, last) == 1; }));
    CHECK(got_entry(raw, founding_of(church)) == 1);
    CHECK(raw.connected());
}

TEST_CASE("A library offered again by its join entry asks anew what was not answered before", "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    const auto founded = put_online(church);
    join_in_step(church, laptop, founded);
    laptop.link.peers().front()->close("the day ends");
    REQUIRE(wait_until([&] { return church.link.peers().empty() && laptop.link.peers().empty(); }));
    // A computer by the church's key that never sends what it is asked for.
    RawPeer raw("church");
    REQUIRE(raw.connect_to(laptop.port()));
    raw.hello(church.uid);
    REQUIRE(raw.run_until("have"));
    const auto ghost = made_up_fingerprint(3);
    raw.has_entries(church.uid, {ghost});
    REQUIRE(raw.run_until("want"));
    auto* raw_there = laptop.link.peer_with(church.key());
    REQUIRE(raw_there != nullptr);
    // Offered again over that connection, by the laptop's join entry: what
    // it asked before is over, and what the other end has is asked anew.
    raw.got.clear();
    REQUIRE(laptop.link.connect_to("127.0.0.1", laptop.port(), church.key(), {{church.uid, laptop.join_entry()}})
            == raw_there);
    REQUIRE(raw.run_until("offer"));
    CHECK_FALSE(laptop.link.shared().fetches.any(raw_there));
    raw.has_entries(church.uid, {ghost});
    REQUIRE(raw.run_until("want"));
    CHECK(wants_of(raw, ghost) == 1);
    CHECK(raw.connected());
}

TEST_CASE("A computer joining again by the code it joined by writes nothing until it has what it wrote before", "[link]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    const auto invite =
        seventhslide::sync::read_invite(church.members().invite(Role::Editor, k_expires, founded.admin));
    const Identity me{"laptop", "Laptop", SigningKey::generate()};
    const Identity before{seventhslide::sync::joined_id(invite.invite.proof, me.key.public_key()), "Old laptop",
                          me.key};

    // Its copy of the library deleted: a new folder, the church's list in it.
    seventhslide::test::TempDir dir;
    seventhslide::library::MachineStore machines(dir.path / "node");
    machines.load();
    auto options = node_options(machines, dir.path / "node", true);
    options.picture = {"song", "#2fb3a0", {}};
    std::filesystem::create_directories(options.data);
    seventhslide::link::SyncNode node(me, options);
    auto* lib = node.hold_joining(invite.invite, dir.path / "laptop");
    REQUIRE(lib != nullptr);
    REQUIRE(lib->machine() == before.machine);
    work_in(*lib, [&](seventhslide::sync::SyncStore& store, const Identity&) {
        for (const auto n : entry_numbers(church.store, "church")) {
            keep_entry(store, entry_text(church.store, "church", n));
        }
    });
    // What it wrote then, by another name: its join, and its name and
    // picture. The church has both.
    MemberLog(church.store, before, church.uid).join(invite);
    MemberLog(church.store, before, church.uid).rename("Laptop", options.picture);
    const auto digests = std::vector{entry_digest(church.store, before.machine, 1),
                                     entry_digest(church.store, before.machine, 2)};
    RawPeer raw("church");
    REQUIRE(raw.connect_to(node.link().port()));
    raw.hello(church.uid);
    REQUIRE(raw.run_until("have"));
    raw.entries = digests;
    raw.send({{"type", "have"}, {"library", church.uid}, {"ends", {digests.back()}}, {"yours", {digests.back()}}});
    REQUIRE(raw.run_until("want"));

    // It joins, with no picture on the list yet.
    work_in(*lib, [&](seventhslide::sync::SyncStore& store, const Identity& who) {
        MemberLog(store, who, church.uid).join(invite);
    });
    REQUIRE(wait_until([&] {
        const auto view = lib->files().view();
        return view->members.now() != nullptr && view->members.now()->find(before.machine) != nullptr;
    }));
    // Told its picture, it looks whether the list has it.
    node.set_computer_picture(options.picture);
    work_in(*lib, [](seventhslide::sync::SyncStore&, const Identity&) {});
    CHECK(entry_numbers(lib->store(), before.machine) == std::vector<std::int64_t>{1});

    for (const auto n : {1, 2}) {
        raw.send_entry(church.uid, entry_text(church.store, before.machine, n));
    }
    // Both joins, and the picture it had: none written anew.
    REQUIRE(wait_until([&] { return entry_numbers(lib->store(), before.machine).size() == 3; }));
    work_in(*lib, [](seventhslide::sync::SyncStore&, const Identity&) {});
    CHECK(entry_numbers(lib->store(), before.machine) == std::vector<std::int64_t>{1, 1, 2});
    CHECK(entry_digest(lib->store(), before.machine, 2) == digests.back());
}

TEST_CASE("What a computer is asked for and never sends is let go of, and it is asked nothing more until it says "
          "what it has",
          "[link][hardening]")
{
    FakeClock clock;
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    clock.use_for(church.link);
    church.link.set_keep_alive(300, 120000);
    RawPeer raw("raw");
    admit(raw, church, founded);
    // More entries than are asked for at once: the last is not asked for yet.
    std::vector<std::string> named;
    for (unsigned n = 0; n < 250; ++n) {
        named.push_back(made_up_fingerprint(n));
    }
    const auto& many = named.front();
    const auto& one = named.back();
    raw.has_entries(church.uid, named);
    REQUIRE(raw.run_until("want"));
    REQUIRE(wants_of(raw, many) == 1);
    REQUIRE(wants_of(raw, one) == 0);
    // Waited for as long as it may be from when it was asked, and no longer.
    REQUIRE(clock.looked());
    const auto unanswered = church.link.shared().unanswered_ms;
    clock.advance(unanswered - 1);
    REQUIRE(clock.looked());
    CHECK(church.link.busy());
    clock.advance(1);
    REQUIRE(wait_until([&] { return !church.link.busy(); }));
    CHECK(fetches_nothing(church));
    // Nothing of it is asked of that computer again, whatever happens here,
    // until it says what it has, or answers late.
    raw.got.clear();
    church.link.fetch_more(church.uid);
    REQUIRE(clock.looked());
    raw.read();
    CHECK(wants_of(raw, many) == 0);
    CHECK(wants_of(raw, one) == 0);
    SECTION("it says what it has")
    {
        raw.has_entries(church.uid, named);
    }
    SECTION("an answer comes late")
    {
        raw.send({{"type", "missing"}, {"library", church.uid}, {"kind", "member"}, {"digest", many}});
    }
    REQUIRE(raw.run_until("want"));
    CHECK(wants_of(raw, many) == 1);
    CHECK(raw.connected());
}

TEST_CASE("A computer that goes on saying what it has, and answers nothing, is let go of all the same",
          "[link][hardening]")
{
    FakeClock clock;
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    clock.use_for(church.link);
    church.link.set_keep_alive(300, 120000);
    RawPeer raw("raw");
    admit(raw, church, founded);
    const auto ghost = made_up_fingerprint(4);
    raw.has_entries(church.uid, {ghost});
    REQUIRE(raw.run_until("want"));
    REQUIRE(clock.looked());
    clock.advance(church.link.shared().unanswered_ms - 1);
    REQUIRE(clock.looked());
    // What it has, and an ask of its own, answered: none of it answers what
    // it was asked.
    raw.got.clear();
    raw.has_entries(church.uid, {ghost});
    raw.want_entries(church.uid, {founding_of(church)});
    REQUIRE(raw.run_until("member"));
    CHECK(church.link.busy());
    clock.advance(1);
    REQUIRE(wait_until([&] { return !church.link.busy(); }));
    CHECK(raw.connected());
}

TEST_CASE("What a computer sends that is not to be had stays refused, however long after", "[link][hardening]")
{
    FakeClock clock;
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    clock.use_for(church.link);
    church.link.set_keep_alive(300, 120000);
    RawPeer raw("raw");
    admit(raw, church, founded);
    // Whole, and of another library.
    RawPeer pew("pew");
    const auto entry = pew.join_entry("another", church.members().invite(Role::Viewer, k_expires, founded.admin));
    const auto ghost = seventhslide::sync::entry_name(entry).digest;
    raw.has_entries(church.uid, {ghost});
    REQUIRE(raw.run_until("want"));
    raw.send_entry(church.uid, entry);
    REQUIRE(wait_until([&] { return !church.refused.empty(); }));
    CHECK(church.troubles.empty());
    CHECK(church.link.trouble(church.uid).empty());
    // Long after, told again what it has, and the store changed here: not
    // asked for again. Asked for next, the church's first entry comes after
    // any want those would make.
    raw.got.clear();
    clock.advance(church.link.shared().unanswered_ms);
    REQUIRE(clock.looked());
    raw.has_entries(church.uid, {ghost});
    church.changed();
    raw.want_entries(church.uid, {founding_of(church)});
    REQUIRE(raw.run_until("member"));
    CHECK(wants_of(raw, ghost) == 0);
    CHECK(church.troubles.empty());
    CHECK(raw.connected());
}


namespace {

/// What ``store`` holds of the files under ``under`` (a prefix of
/// ``FaultRule::under``), by name, read past its plan.
std::vector<std::string> held_under(seventhslide::sync::SyncStore& store, const std::string& under)
{
    std::vector<std::string> out;
    const auto numbered = [&](Numbered kind, const std::string& machine) {
        for (const auto n : store.sequences(kind, machine)) {
            out.push_back(std::to_string(n));
        }
    };
    if (under == "members/church/") {
        for (const auto n : entry_numbers(store, "church")) {
            out.push_back(std::to_string(n));
        }
    } else if (under == "log/church/") {
        numbered(Numbered::Log, "church");
    } else if (under == "changes/church/") {
        numbered(Numbered::Changes, "church");
    } else if (under == "admin_keys/") {
        out = store.admin_keys();
    } else if (under == "snapshot_index/church/") {
        for (const auto& name : store.snapshots()) {
            if (name.machine == "church") {
                out.push_back(std::to_string(name.files));
            }
        }
    } else if (under == "snapshot_parts/") {
        out = parts_in(store);
    }
    std::ranges::sort(out);
    return out;
}

}  // namespace

TEST_CASE("What this computer cannot keep is its own trouble, whatever came", "[link]")
{
    // A folder this computer may not write in, of each kind of file the
    // church writes and the laptop keeps.
    const auto under = GENERATE(std::string("members/church/"), std::string("log/church/"), std::string("admin_keys/"),
                                std::string("changes/church/"), std::string("snapshot_index/church/"),
                                std::string("snapshot_parts/"));
    INFO(under);
    FakeClock clock;
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    const auto founded = put_online(church);
    clock.use_for(laptop.link);
    laptop.link.set_keep_alive(300, 120000);
    join_in_step(church, laptop, founded);
    const auto in_step = [&] {
        return held_under(laptop.store.inner(), under) == held_under(church.store.inner(), under);
    };
    REQUIRE(in_step());
    const auto refused_here = laptop.faults->scoped(
        {.ops = {StoreOp::Write, StoreOp::WriteSnapshot, StoreOp::WritePart, StoreOp::WriteAdminKey},
         .under = under,
         .times = 1,
         .fault = Fault::WriteFails});
    // One new file of that kind at the church.
    if (under == "members/church/") {
        church.members().set_size_limit(1000000000, founded.admin);
    } else if (under == "log/church/") {
        (void)seventhslide::sync::LogBook(church.store, church.me, church.uid).post_message("Service at ten");
    } else if (under == "admin_keys/") {
        (void)church.members().replace_admin("consider the ravens now", founded.admin, k_quick);
    } else {
        church.db.exec("UPDATE songs SET key = 'A' WHERE title = 'Amazing Grace'");
        REQUIRE(church.run_pass(200).files_sent > 0);
        if (under != "changes/church/") {
            church.snapshot();
        }
    }
    church.changed();
    REQUIRE_FALSE(in_step());
    // Not kept, and said so; not refused, as the church sent nothing wrong.
    REQUIRE(wait_until([&] { return !laptop.link.trouble(church.uid).empty(); }));
    CHECK_FALSE(laptop.troubles.empty());
    CHECK(laptop.refused.empty());
    CHECK(laptop.faults->fired(refused_here.ids().front()) == 1);
    REQUIRE(settle({&church, &laptop}));
    // Asked for again a while after it could not be kept, with no word from
    // either side.
    clock.advance(laptop.link.shared().unanswered_ms);
    REQUIRE(clock.looked());
    REQUIRE(wait_until(in_step));
    REQUIRE(settle({&church, &laptop}));
    CHECK(laptop.link.trouble(church.uid).empty());
    CHECK(laptop.refused.empty());
    INFO(why(church) << " / " << why(laptop));
    CHECK(laptop.closed.empty());
    CHECK(church.closed.empty());
}

TEST_CASE("Every ask ends when what was asked cannot be read where it is", "[link]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    const auto file = [](std::int64_t n) { return "changes/church/" + std::to_string(n); };
    // Each fault is put once the church's link has read the file for itself
    // (``Vouches``), so what meets it is the read for the one who asked.
    const auto vouched = [&](std::int64_t n) {
        return wait_until([&] { return church.faults->done(StoreOp::Read, file(n)) >= 1; });
    };

    SECTION("asked by hand, each is answered missing")
    {
        for (int edit = 0; church.store.sequences(Numbered::Changes, "church").size() < 3; ++edit) {
            church.db.exec("UPDATE songs SET lyrics = '[V1]\nedit " + std::to_string(edit) + "' WHERE id = 1");
            REQUIRE(church.sync().files_sent > 0);
        }
        RawPeer raw("raw");
        join_raw(raw, church, founded);
        REQUIRE(vouched(2));
        REQUIRE(vouched(3));
        const int unreadable = church.faults->add({.ops = {StoreOp::Read}, .under = file(2), .times = 1,
                                                   .fault = Fault::Unreadable});
        const int vanished = church.faults->add({.ops = {StoreOp::Read}, .under = file(3), .times = 1,
                                                 .fault = Fault::Vanished});
        raw.got.clear();
        raw.send({{"type", "want"},
                  {"library", church.uid},
                  {"changes", nlohmann::json::array({nlohmann::json::array({"church", 2}),
                                                      nlohmann::json::array({"church", 3})})}});
        REQUIRE(run_until(raw, [&] {
            return got_of(raw, "missing", "church", 2) == 1 && got_of(raw, "missing", "church", 3) == 1;
        }));
        CHECK(got_of(raw, "change", "church", 2) == 0);
        CHECK(got_of(raw, "change", "church", 3) == 0);
        CHECK(church.faults->fired(unreadable) == 1);
        CHECK(church.faults->fired(vanished) == 1);
        const auto touched = church.faults->touched();
        REQUIRE(touched.size() == 1);
        CHECK(touched.front().path == file(3));
        CHECK(touched.front().fault == Fault::Vanished);
        CHECK(raw.connected());
        CHECK(church.troubles.empty());
    }
    SECTION("asked by a computer, it is not refused, and comes once the store changes")
    {
        FakeClock clock;
        Computer laptop{"laptop", "Laptop"};
        clock.use_for(laptop.link);
        join_in_step(church, laptop, founded);
        // What the laptop asks for waits unread until the church has read
        // the new file for itself.
        bool held = true;
        church.link.shared().hold_reading = [&held] { return held; };
        const auto release = qScopeGuard([&] { church.link.shared().hold_reading = nullptr; });
        church.db.exec("UPDATE songs SET key = 'A' WHERE title = 'Amazing Grace'");
        REQUIRE(church.sync().files_sent > 0);
        const auto n = church.store.sequences(Numbered::Changes, "church").back();
        REQUIRE(vouched(n));
        const int unreadable = church.faults->add({.ops = {StoreOp::Read}, .under = file(n), .times = 1,
                                                   .fault = Fault::Unreadable});
        held = false;
        REQUIRE(wait_until([&] { return church.faults->fired(unreadable) == 1; }));
        REQUIRE(wait_until([&] { return !laptop.link.busy(); }));
        CHECK(laptop.refused.empty());
        CHECK(laptop.store.sequences(Numbered::Changes, "church").back() < n);
        church.changed();
        REQUIRE(wait_until([&] { return laptop.store.sequences(Numbered::Changes, "church").back() == n; }));
        CHECK(church.faults->fired(unreadable) == 1);
        CHECK(laptop.refused.empty());
        INFO(why(church) << " / " << why(laptop));
        CHECK(laptop.closed.empty());
    }
    SECTION("asked by a computer whose own folder will not list a moment after, it is asked for again once it does")
    {
        FakeClock clock;  // not a matter of what goes unanswered
        Computer laptop{"laptop", "Laptop"};
        clock.use_for(laptop.link);
        join_in_step(church, laptop, founded);
        bool held = true;
        church.link.shared().hold_reading = [&held] { return held; };
        const auto release = qScopeGuard([&] { church.link.shared().hold_reading = nullptr; });
        church.db.exec("UPDATE songs SET key = 'A' WHERE title = 'Amazing Grace'");
        REQUIRE(church.sync().files_sent > 0);
        const auto n = church.store.sequences(Numbered::Changes, "church").back();
        REQUIRE(vouched(n));
        const int reading = church.faults->add({.ops = {StoreOp::Read}, .under = file(n), .fault = Fault::Held});
        held = false;
        REQUIRE(wait_until([&] { return church.faults->held() > 0; }));
        REQUIRE(church.link.peers().size() == 1);
        {
            const auto unlisted = laptop.faults->scoped({.ops = {StoreOp::Machines}, .fault = Fault::Unreadable});
            laptop.changed();
            // The laptop says it has nothing: what it asked for goes at the church.
            REQUIRE(wait_until([&] { return !church.link.peers().front()->told(church.uid); }));
        }
        church.faults->remove(reading);
        church.faults->let_all();
        REQUIRE(wait_until([&] { return laptop.store.sequences(Numbered::Changes, "church").back() == n; }));
        REQUIRE(settle({&church, &laptop}));
        CHECK(laptop.refused.empty());
        INFO(why(church) << " / " << why(laptop));
        CHECK(laptop.closed.empty());
    }
    SECTION("its connection closed while it is read, it is let go of, and asked for again")
    {
        church.snapshot();
        church.changed();
        REQUIRE(wait_until([&] { return church.faults->done(StoreOp::ReadSnapshot) >= 1; }));
        const int holding = church.faults->add({.ops = {StoreOp::ReadPart}, .fault = Fault::Held});
        Computer laptop{"laptop", "Laptop"};
        join_library(laptop, church, founded);
        REQUIRE(wait_until([&] { return church.faults->held() > 0; }));
        std::string sha256;
        for (const auto& call : church.faults->calls_made()) {
            if (call.op == StoreOp::ReadPart && call.rule == holding && !call.over) {
                sha256 = call.path.substr(std::string_view("snapshot_parts/").size());
            }
        }
        REQUIRE_FALSE(sha256.empty());
        // Parts are asked for on the connection that sent their index, which
        // that connection holds meanwhile.
        const auto index = church.store.inner().snapshots().front();
        const auto fetched = [&] {
            return laptop.link.shared().fetches.claimed(church.uid,
                                                        "snapshot/" + index.machine + "/" + std::to_string(index.files));
        };
        CHECK(fetched());
        CHECK(church.faults->passed(holding) == 0);
        REQUIRE(laptop.link.peers().size() == 1);
        const QPointer peer = laptop.link.peers().front();
        peer->close("the church PC was switched off");
        REQUIRE(wait_until([&] { return peer.isNull(); }));
        REQUIRE(wait_until([&] { return !laptop.link.busy(); }));
        CHECK_FALSE(fetched());
        church.faults->remove(holding);
        church.faults->let_all();
        laptop.link.connect_to("127.0.0.1", church.port(), church.key(), {{church.uid, laptop.join_entry()}});
        REQUIRE(wait_until([&] {
            const auto parts = parts_in(laptop.store.inner());
            return std::ranges::find(parts, sha256) != parts.end();
        }));
        REQUIRE(settle({&church, &laptop}));
        CHECK(laptop.refused.empty());
    }
}

namespace {

/// ``f``, and once more if it throws: as a computer's own sync is made again
/// (``LibrarySync``) when its store fails it once. Only a sync, which does again
/// what it did not finish.
template <class F>
decltype(auto) retried(F&& f)
{
    try {
        return f();
    } catch (const std::exception&) {
    }
    return f();
}

/// A call of the script's own, not a sync's, that its store failed: the
/// run stops, and is not compared, as no sync came of the fault.
struct ScriptStopped : std::runtime_error {
    using std::runtime_error::runtime_error;
};

/// ``f``, or ``ScriptStopped`` saying ``what`` and why.
template <class F>
decltype(auto) own_call(const char* what, F&& f)
{
    try {
        return f();
    } catch (const std::exception& e) {
        throw ScriptStopped(std::string(what) + ": " + e.what());
    }
}

/// What a store holds, by kind and machine: compared between two computers,
/// and, by count where names are new each run, with a run with no fault.
using Holding = std::map<std::string, std::vector<std::string>>;

Holding holding_of(seventhslide::sync::SyncStore& store)
{
    Holding out;
    for (const auto& name : store.entries()) {
        out["members/" + name.machine].push_back(std::to_string(name.sequence) + " " + name.digest);
    }
    for (const auto& [kind, folder] : {std::pair{Numbered::Changes, "changes/"}, std::pair{Numbered::Log, "log/"}}) {
        for (const auto& machine : store.machines(kind)) {
            auto& numbers = out[folder + machine];
            for (const auto n : store.sequences(kind, machine)) {
                numbers.push_back(std::to_string(n));
            }
        }
    }
    for (const auto& name : store.snapshots()) {
        out["snapshot_index/"].push_back(name.machine + "/" + std::to_string(name.files));
    }
    out["snapshot_parts/"] = parts_in(store);
    out["admin_keys/"] = store.admin_keys();
    for (auto& [_, names] : out) {
        std::ranges::sort(names);
    }
    return out;
}

/// ``h`` as runs can be compared: admin keys and each computer's member list
/// entries counted, not named, snapshots by how many files they hold, and the parts
/// left out. A snapshot replaced leaves its parts a while, and which computer wrote
/// one, and when, hangs on when files came.
Holding counted(Holding h)
{
    h["admin_keys/"] = {std::to_string(h["admin_keys/"].size())};
    for (auto& [folder, names] : h) {
        if (folder.starts_with("members/")) {
            names = {std::to_string(names.size())};
        }
    }
    for (auto& name : h["snapshot_index/"]) {
        name.erase(0, name.find('/') + 1);
    }
    h.erase("snapshot_parts/");
    return h;
}

std::string described(const Holding& h)
{
    std::string out;
    for (const auto& [folder, names] : h) {
        out += folder + ":";
        for (const auto& name : names) {
            out += " " + name.substr(0, 12);
        }
        out += "; ";
    }
    return out;
}

/// The records ``a`` and ``b`` do not hold alike (``check_same_records``),
/// named.
std::string records_differing(Database& a, Database& b)
{
    std::string out;
    for (const auto table : seventhslide::db::record_tables_in_order()) {
        auto keys = seventhslide::db::record_keys(a, table);
        auto others = seventhslide::db::record_keys(b, table);
        std::ranges::sort(keys);
        std::ranges::sort(others);
        if (keys != others) {
            out += std::string(table) + " (which), ";
            continue;
        }
        for (const auto& key : keys) {
            if (seventhslide::db::read_record(a, table, key) != seventhslide::db::read_record(b, table, key)) {
                out += std::string(table) + " " + key + ", ";
            }
        }
    }
    return out;
}

/// One call failed, at the church or the laptop.
struct FailedOnce {
    bool at_church = false;
    seventhslide::test::FaultRule rule;
};

/// What came of the script.
struct Ending {
    /// What was not as it should be at the end, a line each: none when
    /// nothing.
    std::string wrong;
    Holding held;
    /// The calls each plan saw after the library was put online, by op.
    std::map<StoreOp, int> church_calls;
    std::map<StoreOp, int> laptop_calls;
    int fired = 0;
    std::optional<seventhslide::test::Call> failed;
    /// Which of the script's own calls failed (``ScriptStopped``); empty
    /// when none.
    std::string stopped;
};

std::map<StoreOp, int> calls_by_op(const seventhslide::test::FaultPlan& plan)
{
    std::map<StoreOp, int> out;
    for (const auto& [op, name] : seventhslide::test::k_store_ops) {
        out[op] = plan.calls(op);
    }
    return out;
}

/// ``c`` syncs, and writes a snapshot when it holds ``snapshot_after`` files none
/// has; once more if its store fails it, and its link hears.
void synced(Computer& c, std::int64_t snapshot_after = 200)
{
    (void)retried([&] {
        const auto out = c.run_pass(snapshot_after);
        const auto& problem = out.problem.empty() ? out.snapshot_problem : out.problem;
        if (!problem.empty()) {
            throw std::runtime_error(problem);
        }
        return out;
    });
    c.changed();
}

void settled(Computer& church, Computer& laptop, const char* after)
{
    if (!settle({&church, &laptop})) {
        throw std::runtime_error(std::string("still busy after ") + after);
    }
}

/// ``c``'s own join entry, or a throw.
std::string own_entry(Computer& c)
{
    const auto read = seventhslide::sync::member_list(c.store, c.uid);
    if (read.now() == nullptr) {
        throw std::runtime_error("the member list could not be read");
    }
    const auto own = seventhslide::sync::own_invite(*read.now(), c.me.machine);
    if (!own) {
        throw std::runtime_error("no join entry");
    }
    return own->entry;
}

/// The church puts its library online, the laptop joins, each edits, the
/// church writes a snapshot, both sync; then what went unanswered is asked
/// for again, and all is told: with ``once`` failed, if given.
Ending run_failing(const std::optional<FailedOnce>& once)
{
    Ending out;
    FakeClock church_clock;
    FakeClock laptop_clock;
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    for (auto* c : {&church, &laptop}) {
        c->link.set_keep_alive(300, 120000);
        c->now_and_then = {};  // old files go at the next sync, not once an hour
    }
    church_clock.use_for(church.link);
    laptop_clock.use_for(laptop.link);
    const auto founded = put_online(church);
    auto church_before = calls_by_op(*church.faults);
    auto laptop_before = calls_by_op(*laptop.faults);
    auto& failing = once && once->at_church ? church : laptop;
    int rule = -1;
    // What went unanswered, or could not be kept, is asked for again, and each hears
    // of all it has.
    const auto ask_again = [&] {
        for (auto* clock : {&church_clock, &laptop_clock}) {
            clock->advance(church.link.shared().unanswered_ms);
            if (!clock->looked()) {
                out.wrong += "a connection did not look for what went unanswered\n";
            }
        }
        church.changed();
        laptop.changed(church.uid);
    };
    try {
        // Not made again: an invite or a join that failed may have written
        // its entry all the same (an invite does, then reads what files it
        // has), and a second would be a second entry.
        const auto code = own_call("the church's invite",
                                   [&] { return church.members().invite(Role::Editor, k_expires, founded.admin); });
        laptop.share(church.uid);
        own_call("the laptop's join", [&] { laptop.members().join(seventhslide::sync::read_invite(code)); });
        const auto entry = own_call("the laptop's reading of its join", [&] { return own_entry(laptop); });
        // The calls counted, and the fault put, from the first a sync makes:
        // the script's own before it are a user's, which say so.
        church_before = calls_by_op(*church.faults);
        laptop_before = calls_by_op(*laptop.faults);
        rule = once ? failing.faults->add(once->rule) : -1;
        laptop.link.connect_to("127.0.0.1", church.port(), church.key(), {{church.uid, entry}});
        settled(church, laptop, "the join");
        synced(laptop);
        settled(church, laptop, "the laptop's first sync");
        if (!laptop.last.arrived) {
            // Nobody edits a library that is not here yet.
            ask_again();
            settled(church, laptop, "asking again");
            synced(laptop);
            settled(church, laptop, "the laptop's join");
        }
        church.db.exec("UPDATE songs SET key = 'A' WHERE title = 'Amazing Grace'");
        synced(church);
        settled(church, laptop, "the church's edit");
        laptop.db.exec("INSERT INTO songs (title, lyrics) VALUES ('Be Thou My Vision', '[V1]\nline')");
        synced(laptop);
        settled(church, laptop, "the laptop's edit");
        synced(church, 1);
        settled(church, laptop, "the snapshot");
        synced(church);
        synced(laptop);
        settled(church, laptop, "both synced");
        ask_again();
        settled(church, laptop, "the end");
        for (int round = 0; round < 2; ++round) {
            // One more snapshot if a file came only now, after the last was written.
            synced(church, 1);
            synced(laptop);
            settled(church, laptop, "the end's syncs");
        }
    } catch (const ScriptStopped& e) {
        out.stopped = e.what();
    } catch (const std::exception& e) {
        out.wrong += std::string("the script stopped: ") + e.what() + "\n";
    }
    out.held = holding_of(church.store.inner());
    if (const auto there = holding_of(laptop.store.inner()); there != out.held) {
        out.wrong += "the stores are not in step: church " + described(out.held) + "/ laptop " + described(there)
                     + "\n";
    }
    if (const auto records = records_differing(church.db, laptop.db); !records.empty()) {
        out.wrong += "the records differ: " + records + "\n";
    }
    for (auto* c : {&church, &laptop}) {
        const auto who = c->me.machine;
        if (c->link.busy()) {
            out.wrong += who + " is still busy\n";
        }
        if (const auto trouble = c->link.trouble(church.uid); !trouble.empty()) {
            out.wrong += who + "'s trouble: " + trouble + "\n";
        }
        if (!c->refused.empty()) {
            out.wrong += who + " refused: " + c->refused.front().toStdString() + "\n";
        }
        if (!c->closed.empty()) {
            out.wrong += who + "'s connections closed: " + why(*c) + "\n";
        }
    }
    for (const auto& [op, n] : calls_by_op(*church.faults)) {
        out.church_calls[op] = n - church_before.at(op);
    }
    for (const auto& [op, n] : calls_by_op(*laptop.faults)) {
        out.laptop_calls[op] = n - laptop_before.at(op);
    }
    if (rule >= 0) {
        out.fired = failing.faults->fired(rule);
        for (const auto& call : failing.faults->calls_made()) {
            if (call.rule == rule) {
                out.failed = call;
                break;
            }
        }
    }
    return out;
}

/// The fault the folder gives ``op`` when it cannot be read or written.
Fault natural_fault(StoreOp op)
{
    switch (op) {
    case StoreOp::Machines:
    case StoreOp::Sequences:
    case StoreOp::Read:
    case StoreOp::DroppedThrough:
    case StoreOp::Snapshots:
    case StoreOp::ReadSnapshot:
    case StoreOp::Parts:
    case StoreOp::KeepPart:
    case StoreOp::ReadPart:
    case StoreOp::AdminKeys:
    case StoreOp::ReadAdminKey:
        return Fault::Unreadable;
    default:
        return Fault::WriteFails;
    }
}

/// Where ``call`` was made: the test's thread is the engine's and every
/// window's, the link's handlers' too, which the plan cannot tell apart; the
/// pools are the link's.
std::string made_on(const std::optional<seventhslide::test::Call>& call)
{
    if (!call) {
        return "nowhere";
    }
    return call->window_thread ? "the window's thread (the engine's or the link's)" : "a pool thread (the link's)";
}

}  // namespace

TEST_CASE("Every store call failed once, the end is the same", "[link][.faults]")
{
    // Each op of each computer's store, failed at its first, middle and last
    // call from the first a sync makes, as the folder fails it, once: the
    // computers end as with no fault. A last call may not come in a run (how
    // often a store is listed, and which computer writes a snapshot, hangs on
    // timing): it is said, not compared.
    const auto reference = run_failing(std::nullopt);
    INFO(reference.wrong);
    REQUIRE(reference.wrong.empty());
    REQUIRE(reference.stopped.empty());
    std::vector<std::string> differing;
    int runs = 0;
    int stopped = 0;
    int not_reached = 0;
    for (const bool at_church : {true, false}) {
        for (const auto& [op, n] : at_church ? reference.church_calls : reference.laptop_calls) {
            if (n == 0) {
                continue;
            }
            for (const int k : std::set<int>{1, (n + 1) / 2, n}) {
                const auto name = (at_church ? "church " : "laptop ") + seventhslide::test::op_name(op) + " "
                                  + std::to_string(k) + " of " + std::to_string(n);
                ++runs;
                const auto run = run_failing(
                    FailedOnce{at_church, {.ops = {op}, .skip = k - 1, .times = 1, .fault = natural_fault(op)}});
                if (run.fired != 1) {
                    INFO(name << "\n" << run.wrong << described(counted(run.held)));
                    if (k == 1 && n > 1) {
                        CHECK(run.fired == 1);
                    } else {
                        std::cout << name << ": not reached\n";
                        ++not_reached;
                    }
                    continue;
                }
                if (!run.stopped.empty()) {
                    // Not a sync's: the script's own call failed.
                    std::cout << name << ": the script stopped at " << run.stopped << "\n";
                    ++stopped;
                    continue;
                }
                std::string wrong = run.wrong;
                if (counted(run.held) != counted(reference.held)) {
                    wrong += "it ends otherwise than with no fault: " + described(counted(run.held)) + "/ "
                             + described(counted(reference.held)) + "\n";
                }
                if (!wrong.empty()) {
                    const auto line = name + " (" + (run.failed ? run.failed->path : std::string("?")) + "), made on "
                                      + made_on(run.failed) + ":\n" + wrong;
                    std::cout << line;
                    differing.push_back(line);
                }
            }
        }
    }
    const int compared = runs - not_reached - stopped;
    std::cout << differing.size() << " of " << compared << " runs compared end otherwise; of " << runs << " runs, "
              << not_reached << " not reached and " << stopped << " stopped at the script's own call\n";
    CHECK(differing.empty());
    // The fault is put after the script's own calls: none stops at one. And
    // most runs are compared, so a change that leaves most unreached is seen.
    CHECK(stopped == 0);
    CHECK(not_reached * 5 <= runs);
}

TEST_CASE("Three store calls failed once, the end is the same", "[link][faults]")
{
    struct Case {
        const char* what;
        FailedOnce once;
    };
    const auto which = GENERATE(0, 1, 2);
    const std::array cases{
        // Only the link keeps the church's change files on the laptop.
        Case{"the laptop cannot write the church's first change file",
             {false, {.ops = {StoreOp::Write}, .under = "changes/church/", .times = 1, .fault = Fault::WriteFails}}},
        // Only the church's Outbox reads its parts, which it wrote.
        Case{"the church cannot read a part to send",
             {true, {.ops = {StoreOp::ReadPart}, .times = 1, .fault = Fault::Unreadable}}},
        // Only the link keeps parts on the laptop.
        Case{"the laptop cannot write a part",
             {false, {.ops = {StoreOp::WritePart}, .times = 1, .fault = Fault::WriteFails}}},
    };
    const auto& c = cases.at(static_cast<std::size_t>(which));
    INFO(c.what);
    static std::optional<Ending> reference;
    if (!reference) {
        reference = run_failing(std::nullopt);
    }
    INFO(reference->wrong);
    REQUIRE(reference->wrong.empty());
    const auto run = run_failing(c.once);
    REQUIRE(run.stopped.empty());
    REQUIRE(run.fired == 1);
    REQUIRE(run.failed.has_value());
    REQUIRE_FALSE(run.failed->window_thread);
    INFO(run.wrong);
    CHECK(run.wrong.empty());
    INFO(described(counted(run.held)) << " / " << described(counted(reference->held)));
    CHECK(counted(run.held) == counted(reference->held));
}

namespace {

/// The join of the computer ``raw`` is, by a new invite of ``church``'s, and names it gives
/// itself after it: ``count`` entries, each resting on the one before.
std::vector<std::string> chain_of(const RawPeer& raw, Computer& church, const MemberLog::Founded& founded, int count)
{
    std::vector<std::string> out{
        raw.join_entry(church.uid, church.members().invite(Role::Viewer, k_expires, founded.admin))};
    while (std::ssize(out) < count) {
        out.push_back(seventhslide::sync::seal_entry(
            {{"format", seventhslide::sync::k_member_format},
             {"library", church.uid},
             {"machine", raw.me.machine},
             {"sequence", out.size() + 1},
             {"seen", {seventhslide::sync::entry_name(out.back()).digest}},
             {"time", "2026-01-01T00:00:00Z"},
             {"kind", "name"},
             {"name", "Name " + std::to_string(out.size())}},
            {{seventhslide::sync::k_signed_as_computer, &raw.me.key}}));
    }
    return out;
}

std::vector<std::string> digests_of(const std::vector<std::string>& entries)
{
    std::vector<std::string> out;
    for (const auto& text : entries) {
        out.push_back(seventhslide::sync::entry_name(text).digest);
    }
    return out;
}

/// Waits until ``church`` has the first ``count`` of ``machine``'s entries, and no other, and
/// has read them: it answers by the list it last read.
bool has_first(Computer& church, const std::string& machine, std::int64_t count)
{
    return wait_until([&] {
        const auto names = entries_of(church.store, machine);
        const auto read = church.link.files(church.uid)->view();
        return std::ssize(names) == count
               && std::ranges::all_of(names, [&](const auto& name) { return read->members.has(name.digest); });
    });
}

/// ``computer``'s library held as by the app started again: its folder read anew.
std::shared_ptr<FaultStore> start_again(Computer& computer)
{
    auto store = std::make_shared<FaultStore>(std::make_shared<FolderStore>(computer.root.path / "sync"),
                                              computer.faults);
    computer.link.remove_library(computer.uid);
    computer.share(computer.uid, store);
    return store;
}

}  // namespace

TEST_CASE("What came of a batch of entries before its connection ended is whole, and the rest alone is asked for next",
          "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    const RawPeer pew("pew");
    const auto entries = chain_of(pew, church, founded, 5);
    const auto digests = digests_of(entries);
    const auto asked = [](const RawPeer& raw) { return raw.first("want")->at("members"); };
    {
        RawPeer a("a");
        admit(a, church, founded);
        a.has_entries(church.uid, digests);
        REQUIRE(a.run_until("want"));
        CHECK(asked(a) == nlohmann::json(digests));
        a.send_entry(church.uid, entries[0]);
        a.send_entry(church.uid, entries[1]);
        REQUIRE(has_first(church, pew.me.machine, 2));
        a.socket.disconnectFromHost();
        REQUIRE(wait_until([&] { return church.link.peers().empty(); }));
    }
    CHECK(church.list().find(pew.me.machine)->name == "Name 1");
    {
        // In another order than asked: what can be taken as it comes is.
        RawPeer b("b");
        admit(b, church, founded);
        b.has_entries(church.uid, digests);
        REQUIRE(b.run_until("want"));
        CHECK(asked(b) == nlohmann::json(std::vector(digests.begin() + 2, digests.end())));
        b.send_entry(church.uid, entries[4]);
        b.send_entry(church.uid, entries[2]);
        b.send_entry(church.uid, entries[3]);
        REQUIRE(has_first(church, pew.me.machine, 4));
        CHECK(church.list().waiting.empty());
        CHECK(b.connected());
    }
    RawPeer c("c");
    admit(c, church, founded);
    c.has_entries(church.uid, digests);
    REQUIRE(c.run_until("want"));
    CHECK(asked(c) == nlohmann::json{digests[4]});
    c.send_entry(church.uid, entries[4]);
    REQUIRE(has_first(church, pew.me.machine, 5));
    CHECK(church.list().find(pew.me.machine)->name == "Name 4");
    CHECK(church.refused.empty());
}

TEST_CASE("A computer that names its entries and never sends them holds up another's for a while only",
          "[link][hardening]")
{
    FakeClock clock;
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    clock.use_for(church.link);
    church.link.set_keep_alive(300, 120000);
    const RawPeer pew("pew");
    const auto entries = chain_of(pew, church, founded, 3);
    RawPeer silent("silent");
    admit(silent, church, founded);
    RawPeer honest("honest");
    admit(honest, church, founded);
    silent.has_entries(church.uid, digests_of(entries));
    REQUIRE(silent.run_until("want"));
    honest.has_entries(church.uid, digests_of(entries));
    REQUIRE(honest.run_until("want_entries"));
    REQUIRE(clock.looked());
    honest.read();
    CHECK(honest.first("want") == nullptr);
    clock.advance(church.link.shared().unanswered_ms + 1);
    REQUIRE(honest.run_until("want"));
    for (const auto& text : entries) {
        honest.send_entry(church.uid, text);
    }
    CHECK(has_first(church, pew.me.machine, 3));
}

TEST_CASE("Entries over a slow line all come in the end, each asked for once, however long they take",
          "[link][hardening]")
{
    FakeClock clock;
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    clock.use_for(church.link);
    church.link.set_keep_alive(300, 120000);
    const RawPeer pew("pew");
    const auto entries = chain_of(pew, church, founded, 8);
    const auto digests = digests_of(entries);
    RawPeer slow("slow");
    admit(slow, church, founded);
    slow.has_entries(church.uid, digests);
    REQUIRE(slow.run_until("want"));
    // One each time after most of the wait is over: the last is long overdue.
    const auto send_next = [&](std::size_t n) {
        clock.advance(church.link.shared().unanswered_ms * 2 / 3);
        REQUIRE(clock.looked());
        slow.send_entry(church.uid, entries[n]);
    };
    const auto times_asked = [&](RawPeer& raw, std::size_t n) {
        raw.read();
        return wants_of(raw, digests[n]);
    };

    SECTION("alone")
    {
        for (std::size_t n = 0; n < entries.size(); ++n) {
            send_next(n);
            REQUIRE(has_first(church, pew.me.machine, static_cast<std::int64_t>(n + 1)));
        }
    }
    SECTION("beside another connection, which is asked for them too, and brings some")
    {
        RawPeer other("other");
        admit(other, church, founded);
        other.has_entries(church.uid, digests);
        REQUIRE(other.run_until("want_entries"));
        send_next(0);
        REQUIRE(has_first(church, pew.me.machine, 1));
        CHECK(times_asked(other, 1) == 0);
        send_next(1);
        REQUIRE(other.run_until("want"));
        for (std::size_t n = 1; n < 4; ++n) {
            other.send_entry(church.uid, entries[n]);
        }
        REQUIRE(has_first(church, pew.me.machine, 4));
        // The other goes: the rest comes over the slow line, with some of what is here.
        other.socket.disconnectFromHost();
        for (std::size_t n = 2; n < entries.size(); ++n) {
            send_next(n);
        }
        REQUIRE(has_first(church, pew.me.machine, std::ssize(entries)));
    }
    for (std::size_t n = 0; n < entries.size(); ++n) {
        CHECK(times_asked(slow, n) == 1);
    }
    CHECK(slow.connected());
    CHECK(church.refused.empty());

    // And it is asked for what is new, as any other.
    const auto next = slow.join_entry(church.uid, church.members().invite(Role::Viewer, k_expires, founded.admin));
    slow.got.clear();
    slow.has_entries(church.uid, {seventhslide::sync::entry_name(next).digest});
    CHECK(slow.run_until("want"));
}

TEST_CASE("Whoever says something now and then holds up the entries another has no longer than whoever is silent",
          "[link][hardening]")
{
    FakeClock clock;
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    clock.use_for(church.link);
    church.link.set_keep_alive(300, 120000);
    const RawPeer pew("pew");
    const auto entries = chain_of(pew, church, founded, 3);
    RawPeer talking("talking");
    admit(talking, church, founded);
    RawPeer honest("honest");
    admit(honest, church, founded);
    talking.has_entries(church.uid, digests_of(entries));
    REQUIRE(talking.run_until("want"));
    honest.has_entries(church.uid, digests_of(entries));
    REQUIRE(honest.run_until("want_entries"));
    for (int i = 0; i < 2; ++i) {
        CHECK(honest.first("want") == nullptr);
        clock.advance(church.link.shared().unanswered_ms * 2 / 3);
        talking.send({{"type", "missing"}, {"library", church.uid}, {"kind", "log"}, {"machine", "church"},
                      {"sequence", 1}});
        talking.got.clear();
        talking.want_entries(church.uid, {founding_of(church)});
        REQUIRE(talking.run_until("member"));
        REQUIRE(clock.looked());
        honest.read();
    }
    REQUIRE(honest.run_until("want"));
    for (const auto& text : entries) {
        honest.send_entry(church.uid, text);
    }
    CHECK(has_first(church, pew.me.machine, 3));
}

TEST_CASE("Entries that come after they were let go of are taken, each after those it rests on", "[link][hardening]")
{
    FakeClock clock;
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    clock.use_for(church.link);
    church.link.set_keep_alive(300, 120000);
    const RawPeer pew("pew");
    const auto entries = chain_of(pew, church, founded, 4);
    RawPeer raw("raw");
    admit(raw, church, founded);
    raw.has_entries(church.uid, digests_of(entries));
    REQUIRE(raw.run_until("want"));
    // Nothing comes for a while, as over a line that is gone and comes back.
    REQUIRE(clock.looked());
    clock.advance(church.link.shared().unanswered_ms + 1);
    REQUIRE(clock.looked());
    REQUIRE(church.link.shared().fetches.empty());
    for (const auto& text : entries) {
        raw.send_entry(church.uid, text);
    }
    CHECK(has_first(church, pew.me.machine, 4));
    CHECK(church.refused.empty());
}

TEST_CASE("An entry that none can take, and its library offered again before that is known, end the asking alone",
          "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    RawPeer raw("raw");
    admit(raw, church, founded);
    raw.has_entries(church.uid, {made_up_fingerprint(1)});
    REQUIRE(raw.run_until("want"));
    raw.send_entry(church.uid, made_up_fingerprint(1), "x");
    raw.send({{"type", "offer"}, {"library", church.uid}});
    raw.got.clear();
    raw.want_entries(church.uid, {founding_of(church)});
    CHECK(raw.run_until("member"));
    REQUIRE(settle({&church}));
    CHECK(raw.connected());
}

TEST_CASE("What a connection sent that none could take is asked of another, though the first is gone by then",
          "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    const RawPeer pew("pew");
    const auto entries = chain_of(pew, church, founded, 1);
    RawPeer bad("bad");
    admit(bad, church, founded);
    RawPeer honest("honest");
    admit(honest, church, founded);
    bad.has_entries(church.uid, digests_of(entries));
    REQUIRE(bad.run_until("want"));
    honest.has_entries(church.uid, digests_of(entries));
    REQUIRE(honest.run_until("want_entries"));
    // What it sent is still being taken in as its connection goes.
    auto held = church.faults->scoped({.ops = {StoreOp::Machines}, .under = "members/", .fault = Fault::Held});
    bad.send_entry(church.uid, digests_of(entries).front(), "x");
    bad.socket.disconnectFromHost();
    REQUIRE(wait_until([&] { return church.link.peers().size() == 1; }));
    held.end();
    church.faults->let_all();
    REQUIRE(honest.run_until("want"));
    honest.send_entry(church.uid, entries.front());
    CHECK(has_first(church, pew.me.machine, 1));
}

TEST_CASE("Of two entries, the one that rests on the other is not stored where that could not be", "[link]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    const RawPeer pew("pew");
    const auto entries = chain_of(pew, church, founded, 2);
    RawPeer raw("raw");
    admit(raw, church, founded);
    raw.has_entries(church.uid, digests_of(entries));
    REQUIRE(raw.run_until("want"));
    church.faults->add({.ops = {StoreOp::Write}, .under = "members/", .times = 1, .fault = Fault::WriteFails});
    raw.send_entry(church.uid, entries[0]);
    raw.send_entry(church.uid, entries[1]);
    REQUIRE(settle({&church}));
    CHECK(entry_numbers(church.store, pew.me.machine).empty());
    CHECK_FALSE(seventhslide::sync::member_list(church.store, church.uid).lost());
    CHECK(raw.connected());
}

TEST_CASE("Entries named in several answers are asked for from where the last one ended", "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    const RawPeer pew("pew");
    const auto entries = chain_of(pew, church, founded, 5);
    const auto digests = digests_of(entries);
    RawPeer raw("raw");
    admit(raw, church, founded);
    raw.named_at_once = 2;
    raw.has_entries(church.uid, digests);
    std::size_t sent = 0;
    REQUIRE(run_until(raw, [&] {
        for (; sent < entries.size() && wants_of(raw, digests[sent]) > 0; ++sent) {
            raw.send_entry(church.uid, entries[sent]);
        }
        return entry_numbers(church.store, pew.me.machine).size() == entries.size();
    }));
    std::vector<std::string> after;
    for (const auto& m : raw.got) {
        if (m.value("type", "") == "want_entries") {
            after.push_back(m.value("after", ""));
        }
    }
    CHECK(after == std::vector<std::string>{"", digests[1], digests[3]});

    // And so does this one name its own.
    REQUIRE(has_first(church, pew.me.machine, std::ssize(entries)));
    const auto names = [&](const nlohmann::json& question) {
        raw.got.clear();
        auto asked = question;
        asked.update({{"type", "want_entries"}, {"library", church.uid}});
        raw.send(asked);
        REQUIRE(raw.run_until("entries"));
        CHECK_FALSE(raw.first("entries")->at("more").get<bool>());
        return raw.first("entries")->at("entries").get<std::vector<std::string>>();
    };
    const auto all = names({{"have", nlohmann::json::array()}});
    CHECK(all.size() == church.store.entries().size());
    CHECK(all.front() == founding_of(church));
    CHECK(names({{"have", nlohmann::json::array()}, {"after", all[2]}}) == std::vector(all.begin() + 3, all.end()));
    CHECK(names({{"have", church.list().ends}}).empty());
}

TEST_CASE("Entries that come after many that are here are asked for all the same, and names without end are not",
          "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    church.members().rename("Hall");
    church.changed();
    const RawPeer pew("pew");
    auto digests = church.store.entries() | std::views::transform(&seventhslide::sync::EntryName::digest);
    const std::vector<std::string> here(digests.begin(), digests.end());
    REQUIRE(here.size() >= 2);
    const auto entries = chain_of(pew, church, founded, 1);
    RawPeer raw("raw");
    admit(raw, church, founded);
    raw.named_at_once = 2;
    SECTION("many that are here")
    {
        raw.has_entries(church.uid, {here[0], here[1], digests_of(entries).front()});
        REQUIRE(raw.run_until("want"));
        raw.send_entry(church.uid, entries.front());
        CHECK(has_first(church, pew.me.machine, 1));
    }
    const auto asked = [&] {
        return std::ranges::count_if(raw.got, [](const auto& m) { return m.value("type", "") == "want_entries"; });
    };
    SECTION("behind as many last ones as one message says, all of them here")
    {
        const auto says = [&](std::size_t ends) {
            raw.send({{"type", "have"}, {"library", church.uid}, {"ends", std::vector<std::string>(ends, here[0])}});
            raw.want_entries(church.uid, {here[0]});
            raw.got.clear();
            REQUIRE(raw.run_until("member"));
        };
        raw.entries = {here[0], here[1], digests_of(entries).front()};
        says(9999);
        CHECK(asked() == 0);
        says(10000);
        REQUIRE(raw.run_until("want"));
        raw.send_entry(church.uid, entries.front());
        CHECK(has_first(church, pew.me.machine, 1));
        // Once each time.
        const auto times = asked();
        raw.want_entries(church.uid, {digests_of(entries).front()});
        raw.got.clear();
        REQUIRE(raw.run_until("member"));
        CHECK(times == 2);
        CHECK(asked() == 0);
        CHECK(raw.connected());
    }
    SECTION("without end")
    {
        // After the second comes the first again.
        raw.has_entries(church.uid, {here[0], here[1], here[0], here[1], made_up_fingerprint(1)});
        REQUIRE(raw.run_until("want_entries"));
        raw.run({&church}, 1000);
        const auto times = asked();
        CHECK(times <= std::ssize(church.store.entries()));
        raw.want_entries(church.uid, {founding_of(church)});
        CHECK(raw.run_until("member"));
        CHECK(asked() == times);
        CHECK(raw.connected());
    }
}

TEST_CASE("An entry that comes while the list here cannot be read is asked for again from whoever sent it", "[link]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    const RawPeer pew("pew");
    const RawPeer zoe("zoe");
    const auto entries = chain_of(pew, church, founded, 2);
    const auto another = chain_of(zoe, church, founded, 1).front();
    RawPeer raw("raw");
    admit(raw, church, founded);
    raw.has_entries(church.uid, digests_of(entries));
    REQUIRE(raw.run_until("want"));
    raw.send_entry(church.uid, entries[0]);
    REQUIRE(has_first(church, pew.me.machine, 1));
    // Something else holds a file that came to be there.
    auto held = church.faults->scoped({.ops = {StoreOp::Read}, .under = "members/", .fault = Fault::Unreadable});
    FolderStore(church.root.path / "sync").write_entry(seventhslide::sync::entry_name(another), another);
    church.changed();
    REQUIRE(wait_until([&] { return church.link.files(church.uid)->view()->members.now() == nullptr; }));
    raw.got.clear();
    raw.send_entry(church.uid, entries[1]);
    REQUIRE(settle({&church}));
    held.end();
    church.changed();
    REQUIRE(raw.run_until("want"));
    raw.send_entry(church.uid, entries[1]);
    CHECK(has_first(church, pew.me.machine, 2));
}

TEST_CASE("What a computer lost of the member list comes again from another that has it", "[link]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    const auto founded = put_online(church);
    join_library(laptop, church, founded);
    REQUIRE(settle({&church, &laptop}));
    laptop.members().rename("Laptop at home");
    laptop.changed();
    REQUIRE(settle({&church, &laptop}));
    REQUIRE(church.store.entries() == laptop.store.entries());
    laptop.link.peers().front()->close("the day ends");
    REQUIRE(wait_until([&] { return church.link.peers().empty() && laptop.link.peers().empty(); }));

    // It waits while the list is not whole, and comes once it is.
    church.db.exec("UPDATE songs SET key = 'D' WHERE title = 'Amazing Grace'");
    REQUIRE(church.sync().sent.size() == 1);

    auto* loser = &church;
    auto lost = entries_of(church.store, "church", 1).front();
    std::string left;
    SECTION("the founding, damaged at the computer that founded it") { left = "{"; }
    SECTION("the founding, gone there") {}
    SECTION("its signatures alone")
    {
        const auto text = church.store.read_entry(lost);
        left = std::string(text.find('\n'), ' ') + text.substr(text.find('\n'));
    }
    SECTION("the join of the computer itself")
    {
        loser = &laptop;
        lost = entries_of(laptop.store, laptop.me.machine, 1).front();
        left = "{";
    }
    const auto file = loser->root.path / "sync" / "members" / lost.machine
                      / seventhslide::test::entry_file_name(lost.sequence, lost.digest);
    REQUIRE(std::filesystem::remove(file));
    if (!left.empty()) {
        std::ofstream(file, std::ios::binary) << left;
    }
    const auto store = start_again(*loser);
    REQUIRE(seventhslide::sync::member_list(*store, church.uid).lost());
    laptop.link.connect_to("127.0.0.1", church.port(), church.key());
    REQUIRE(wait_until([&] { return seventhslide::sync::member_list(*store, church.uid).now() != nullptr; }));
    REQUIRE(settle({&church, &laptop}));
    CHECK(store->read_entry(lost).size() > 2);
    CHECK(church.store.entries() == laptop.store.entries());
    CHECK(laptop.store.sequences(Numbered::Changes, "church") == church.store.sequences(Numbered::Changes, "church"));
    CHECK(church.refused.empty());
    CHECK(laptop.refused.empty());
}

TEST_CASE("A computer whose own founding goes while another's join is still to be kept has both of that other at once",
          "[link]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    const auto founded = put_online(church);
    // What could not be kept is asked for again once the clock moves.
    FakeClock clock;
    clock.use_for(church.link);
    church.link.set_keep_alive(300, 120000);
    const auto founding = entries_of(church.store, "church", 1).front();
    auto full = std::make_optional(church.faults->scoped(
        {.ops = {StoreOp::Write}, .under = "members/" + laptop.me.machine + "/", .fault = Fault::WriteFails}));
    const auto code = church.members().invite(Role::Editor, k_expires, founded.admin);
    laptop.share(church.uid);
    laptop.members().join(seventhslide::sync::read_invite(code));
    const auto join = own_entry(laptop);
    laptop.link.connect_to("127.0.0.1", church.port(), church.key(), {{church.uid, join}});
    REQUIRE(wait_until([&] { return !church.link.trouble(church.uid).empty(); }));
    REQUIRE(wait_until([&] { return !entry_numbers(laptop.store, "church").empty(); }));
    REQUIRE(entry_numbers(church.store, laptop.me.machine).empty());
    const QPointer peer = church.link.peers().front();

    church.store.set_aside_entry(founding);
    SECTION("found out as the join comes again") {}
    SECTION("found out before") { church.changed(); }
    full.reset();
    clock.advance(church.link.shared().unanswered_ms);
    REQUIRE(wait_until([&] { return church.store.entries() == laptop.store.entries(); }));
    REQUIRE(settle({&church, &laptop}));
    CHECK(seventhslide::sync::member_list(church.store, church.uid).now() != nullptr);
    CHECK(church.list().find(laptop.me.machine) != nullptr);
    CHECK(laptop.store.sequences(Numbered::Changes, "church") == church.store.sequences(Numbered::Changes, "church"));
    CHECK(church.refused.empty());
    CHECK(laptop.refused.empty());
    // All of it over the connection there was.
    CHECK(church.link.peers().size() == 1);
    CHECK_FALSE(peer.isNull());
}

TEST_CASE("A computer whose list lost an entry asks no more of one that sends a wrong one, or names not all",
          "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    RawPeer raw("raw");
    const auto code = admit(raw, church, founded);
    RawPeer pew("pew");
    const auto join = pew.join_entry(church.uid, code);
    const auto wrong = name_after(pew, "another library", join, "Pew");
    // Rests on a join its sender never names.
    const auto not_all = name_after(pew, church.uid, join, "Pew");
    const bool is_wrong = GENERATE(true, false);
    CAPTURE(is_wrong);
    const auto& sent = is_wrong ? wrong : not_all;
    const auto count = [&](const std::string& type, const std::string& field) {
        return std::ranges::count_if(raw.got, [&](const nlohmann::json& m) {
            return m.value("type", "") == type && !m.value(field, nlohmann::json::array()).empty();
        });
    };
    const auto wants = [&] { return count("want", "members"); };

    raw.got.clear();
    raw.has_entries(church.uid, {seventhslide::sync::entry_name(sent).digest});
    REQUIRE(run_until(raw, [&] { return wants() == 1; }));
    church.store.set_aside_entry(entries_of(church.store, "church", 1).front());
    church.changed();
    REQUIRE(seventhslide::sync::member_list(church.store, church.uid).lost());
    raw.send_entry(church.uid, sent);
    if (is_wrong) {
        REQUIRE(wait_until([&] { return church.refused.size() == 1; }));
    } else {
        // Asked anew once, as the first asking was before the loss.
        REQUIRE(run_until(raw, [&] { return wants() == 2; }));
        raw.send_entry(church.uid, sent);
    }
    const auto asked = count("want_entries", "have");
    // Whatever it says it has after that.
    for (int n = 1; n <= 3; ++n) {
        REQUIRE(settle({&church}));
        raw.has_entries(church.uid, {made_up_fingerprint(n)});
        church.changed();
    }
    raw.want_entries(church.uid, {made_up_fingerprint(4)});
    REQUIRE(raw.run_until("missing"));
    CHECK(wants() == (is_wrong ? 1 : 2));
    CHECK(count("want_entries", "have") == asked);
    CHECK(church.refused.size() == (is_wrong ? 1 : 0));
    CHECK(raw.connected());
}

TEST_CASE("Both entries a computer gave one number, its disk put back between them, are at every computer", "[link]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    const auto founded = put_online(church);
    join_library(laptop, church, founded);
    REQUIRE(settle({&church, &laptop}));
    laptop.members().rename("Laptop at home");
    laptop.changed();
    REQUIRE(settle({&church, &laptop}));
    REQUIRE(entry_numbers(church.store, laptop.me.machine) == std::vector<std::int64_t>{1, 2});
    laptop.link.peers().front()->close("the day ends");
    REQUIRE(wait_until([&] { return church.link.peers().empty() && laptop.link.peers().empty(); }));

    set_entry_aside(laptop.store, laptop.me.machine, 2);
    laptop.members().rename("Laptop at work");
    laptop.changed();
    laptop.link.connect_to("127.0.0.1", church.port(), church.key());
    REQUIRE(wait_until([&] { return church.store.entries() == laptop.store.entries(); }));
    REQUIRE(settle({&church, &laptop}));
    CHECK(entry_numbers(church.store, laptop.me.machine) == std::vector<std::int64_t>{1, 2, 2});
    CHECK(church.list().refused.empty());
    CHECK(church.list().members == laptop.list().members);
    // What it writes next has seen both.
    laptop.members().rename("Laptop");
    laptop.changed();
    REQUIRE(settle({&church, &laptop}));
    CHECK(church.list().find(laptop.me.machine)->name == "Laptop");
    CHECK(church.refused.empty());
    CHECK(laptop.refused.empty());
}

TEST_CASE("A computer that has not what it named is asked for its other files all the same, and for no more entries "
          "until it next says what it has",
          "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    RawPeer raw("raw");
    join_raw(raw, church, founded);
    std::vector<std::string> made_up;
    for (unsigned n = 0; n < 1000; ++n) {
        made_up.push_back(made_up_fingerprint(n));
    }
    raw.got.clear();
    raw.entries = made_up;
    raw.send({{"type", "have"},
              {"library", church.uid},
              {"ends", {made_up.back()}},
              {"changes", {{raw.me.machine, 1}}}});
    std::size_t asked = 0;
    std::size_t read = 0;
    const auto its_file = [&] {
        for (; read < raw.got.size(); ++read) {
            const auto& m = raw.got[read];
            if (m.value("type", "") != "want") {
                continue;
            }
            for (const auto& digest : m.at("members")) {
                ++asked;
                raw.send({{"type", "missing"}, {"library", church.uid}, {"kind", "member"}, {"digest", digest}});
            }
            if (!m.at("changes").empty()) {
                return true;
            }
        }
        return false;
    };
    CHECK(run_until(raw, its_file));
    CHECK(asked <= 200);
    CHECK(raw.connected());
}

TEST_CASE("A list with more last entries than one entry names goes to a computer joining, and each has what the other "
          "wrote apart",
          "[link]")
{
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    const auto founded = put_online(church);
    // A code that a great many used, none having heard of another.
    const auto invite =
        seventhslide::sync::read_invite(church.members().invite(Role::Viewer, k_expires, founded.admin));
    const auto ends = church.list().ends;
    for (int n = 0; n < 1100; ++n) {
        const auto one = seventhslide::test::joining({"", "Pew", SigningKey::generate()}, invite);
        seventhslide::test::write_member_entry(church.store, church.uid, one, 1, ends, "join",
                                               seventhslide::test::join_fields(one, invite),
                                               {{seventhslide::sync::k_signed_as_invite, &*invite.secret}});
    }
    REQUIRE(church.list().ends.size() == 1100);
    church.changed();
    // Over a thousand entries checked and written: more than 20 seconds on a slow Mac.
    const int long_enough = seventhslide::test::scaled(60000);
    join_library(laptop, church, founded);
    REQUIRE(wait_until([&] { return church.store.entries() == laptop.store.entries(); }, long_enough));
    laptop.link.peers().front()->close("the day ends");
    REQUIRE(wait_until([&] { return church.link.peers().empty() && laptop.link.peers().empty(); }));

    // One that nothing here rests on is gone at the church, and not missed there.
    const auto one = church.list().ends.front();
    const auto here = church.store.entries();
    const auto lost = *std::ranges::find(here, one, &seventhslide::sync::EntryName::digest);
    REQUIRE(lost.machine != laptop.me.machine);
    church.store.set_aside_entry(lost);
    church.members().rename("Church office");
    church.changed();
    laptop.members().rename("Laptop at home");
    laptop.changed();
    laptop.link.connect_to("127.0.0.1", church.port(), church.key());
    REQUIRE(wait_until([&] { return church.store.entries() == laptop.store.entries(); }, long_enough));
    REQUIRE(settle({&church, &laptop}));
    CHECK(church.list().members == laptop.list().members);
    CHECK(church.list().refused.empty());
    CHECK(church.refused.empty());
    CHECK(laptop.refused.empty());
}

namespace {

/// ``raw`` comes to ``church`` with the join it has by ``code``, and is let in for its
/// member list alone, whatever it says it has and asks for.
void let_in_for_the_list(RawPeer& raw, Computer& church, const std::string& code)
{
    REQUIRE(raw.connect_to(church.port()));
    raw.hello(church.uid, code);
    REQUIRE(raw.run_until("have"));
    const auto have = *raw.first("have");
    for (const auto& [field, says] : have.items()) {
        INFO(field << ": " << says.dump());
        CHECK((field == "type" || field == "library" || field == "ends" || field == "yours" || says.empty()));
    }
    raw.send({{"type", "have"},
              {"library", church.uid},
              {"changes", {{raw.me.machine, 1}}},
              {"log", {{raw.me.machine, 1}}},
              {"admin_keys", {std::string(64, 'a')}}});
    const auto first = nlohmann::json::array({nlohmann::json::array({"church", 1})});
    raw.send({{"type", "want"},
              {"library", church.uid},
              {"changes", first},
              {"log", first},
              {"snapshots", first},
              {"admin_keys", church.store.admin_keys()},
              {"media", {{{"path", "images/ab12.png"}, {"offset", 0}}}}});
    raw.want_entries(church.uid, {founding_of(church)});
    REQUIRE(raw.run_until("member"));
    raw.run({&church});
    const std::set<std::string> may{"hello", "offer", "have", "introduce", "want_entries", "want", "member"};
    for (const auto& m : raw.got) {
        INFO(m.dump());
        CHECK(may.contains(m.at("type")));
        if (m.at("type") == "want") {
            CHECK((m.at("changes").empty() && m.at("log").empty() && m.at("snapshots").empty()
                   && m.at("parts").empty() && m.at("admin_keys").empty() && !m.contains("media")));
        }
    }
    CHECK(raw.bytes.empty());
}

/// Whether ``church`` has told ``raw`` what else than its member list it has.
bool told_of_files(const RawPeer& raw)
{
    return std::ranges::any_of(raw.got, [](const nlohmann::json& m) {
        return m.at("type") == "have" && !m.value("changes", nlohmann::json::object()).empty();
    });
}

/// ``raw`` gives ``church`` the entry ``text``, which it lacks.
void give_entry(RawPeer& raw, Computer& church, const std::string& text)
{
    raw.got.clear();
    raw.has_entries(church.uid, {seventhslide::sync::entry_name(text).digest});
    REQUIRE(run_until(raw, [&] {
        const auto* want = raw.first("want");
        return want != nullptr && !want->at("members").empty();
    }));
    raw.send_entry(church.uid, text);
}

}  // namespace

TEST_CASE("A list that lost an entry lets in for itself alone who joins by an invite, and says who stays once whole",
          "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    seventhslide::sync::LogBook(church.store, church.me, church.uid).post_message("Service at ten");
    const auto code = church.members().invite(Role::Editor, k_expires, founded.admin);
    const auto invite = seventhslide::sync::read_invite(code).invite.id;
    const auto last = [&] { return entries_of(church.store, "church").back(); };
    const auto whole = [&](const auto& store) {
        return seventhslide::sync::member_list(*store, church.uid).now() != nullptr;
    };
    const auto shared = [&] {
        const auto peers = church.link.peers();
        return !peers.empty() && peers.front()->libraries().contains(church.uid);
    };
    RawPeer raw("raw");
    SECTION("the invite stands")
    {
        church.members().set_size_limit(10, founded.admin);
        const auto lost = last();
        const auto text = church.store.read_entry(lost);
        church.members().rename("Church office");
        church.changed();
        church.store.set_aside_entry(lost);
        const auto store = start_again(church);
        REQUIRE_FALSE(whole(store));
        let_in_for_the_list(raw, church, code);
        // Nor what a signage machine says, nor a Send.
        auto* peer = church.link.peers().front();
        const auto signage = [&] {
            peer->pass_on_status(church.uid, {.machine = machine_of("sign"), .n = 1, .sealed = "said"});
            const seventhslide::signage::SealedSend stop{{.uid = "stop"}, raw.me.key.public_key(), "a stop"};
            peer->offer_send(church.uid, std::make_shared<const seventhslide::link::SentSend>(
                                             seventhslide::link::SentSend{stop, nullptr, {}}));
        };
        signage();
        raw.run({&church});
        CHECK(raw.first("signage_status") == nullptr);
        CHECK(raw.first("signage_send") == nullptr);
        const QSignalSpy shared_again(peer, &seventhslide::link::Peer::library_shared);
        give_entry(raw, church, text);
        REQUIRE(run_until(raw, [&] { return told_of_files(raw); }));
        CHECK(shared_again.size() == 1);
        signage();
        CHECK(raw.run_until("signage_status"));
        CHECK(raw.run_until("signage_send"));
        ask(raw, church.uid, 1);
        CHECK(raw.run_until("change"));
    }
    SECTION("what was lost is that it was withdrawn")
    {
        church.members().withdraw_invite(invite, founded.admin);
        const auto lost = last();
        const auto text = church.store.read_entry(lost);
        church.members().rename("Church office");
        church.changed();
        church.store.set_aside_entry(lost);
        const auto store = start_again(church);
        REQUIRE_FALSE(whole(store));
        let_in_for_the_list(raw, church, code);
        REQUIRE(shared());
        if (GENERATE(false, true)) {
            // Whole, and the link was not told yet.
            keep_entry(church.store, text);
            church.link.files(church.uid)->refresh();
            REQUIRE(run_until(raw, [&] { return church.link.files(church.uid)->view()->members.now() != nullptr; }));
            raw.got.clear();
            ask(raw, church.uid, 1, {founding_of(church)});
            REQUIRE(raw.run_until("member"));
            raw.run({&church});
            CHECK(raw.first("change") == nullptr);
            CHECK_FALSE(told_of_files(raw));
            church.link.library_changed(church.uid);
        } else {
            give_entry(raw, church, text);
        }
        REQUIRE(run_until(raw, [&] { return !shared(); }));
        CHECK_FALSE(told_of_files(raw));
        listed_only(raw, church);
    }
    SECTION("the rest of the list has it withdrawn, or its computer removed")
    {
        if (GENERATE(false, true)) {
            church.members().withdraw_invite(invite, founded.admin);
        } else {
            keep_entry(church.store, raw.join_entry(church.uid, code));
            church.members().remove(raw.me.machine, founded.admin);
        }
        church.members().set_size_limit(10, founded.admin);
        const auto lost = last();
        church.members().rename("Church office");
        church.changed();
        church.store.set_aside_entry(lost);
        const auto store = start_again(church);
        REQUIRE_FALSE(whole(store));
        REQUIRE(raw.connect_to(church.port()));
        raw.hello(church.uid, code);
        CHECK(raw.run_until_closed());
        CHECK(raw.first("have") == nullptr);
        CHECK(raw.first("offer") == nullptr);
    }
}

TEST_CASE("A join that is lost is had again of the computer that wrote it, though its invite ran out since",
          "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    RawPeer raw("raw");
    const auto code = church.members().invite(Role::Editor, "2020-01-01T00:00:00Z", founded.admin);
    const auto another = church.members().invite(Role::Editor, "2020-01-02T00:00:00Z", founded.admin);
    const auto join = raw.join_entry(church.uid, code);
    keep_entry(church.store, join);
    REQUIRE(church.list().find(raw.me.machine) != nullptr);
    const auto lost = seventhslide::sync::entry_name(join);
    const bool damaged = GENERATE(false, true);
    if (damaged) {
        std::ofstream(church.root.path / "sync" / "members" / lost.machine
                          / seventhslide::test::entry_file_name(lost.sequence, lost.digest),
                      std::ios::binary)
            << "{";
    } else {
        church.members().rename("Church office");
        church.store.set_aside_entry(lost);
    }
    church.changed();
    const auto store = start_again(church);
    const auto list = [&] { return seventhslide::sync::member_list(*store, church.uid); };
    REQUIRE(list().lost());

    SECTION("from it, and then it is shared with as before")
    {
        let_in_for_the_list(raw, church, code);
        give_entry(raw, church, join);
        REQUIRE(run_until(raw, [&] { return told_of_files(raw); }));
        ask(raw, church.uid, 1);
        CHECK(raw.run_until("change"));
    }
    SECTION("the church goes on without it: it is to join by a new invite")
    {
        let_in_for_the_list(raw, church, code);
        REQUIRE(seventhslide::sync::set_aside_lost(*store, church.uid, church.me.machine));
        church.changed();
        REQUIRE(run_until(raw, [&] { return church.link.files(church.uid)->view()->members.now() != nullptr; }));
        raw.got.clear();
        ask(raw, church.uid, 1, {founding_of(church)});
        CHECK((raw.run_until("member") || !raw.connected()));
        raw.run({&church});
        CHECK(raw.first("change") == nullptr);
    }
    SECTION("not by another whose invite ran out")
    {
        RawPeer other("other");
        REQUIRE(other.connect_to(church.port()));
        other.hello(church.uid, another);
        CHECK(other.run_until_closed());
        CHECK(other.first("have") == nullptr);
    }
}

TEST_CASE("A list that is whole by the time a computer says hello shares all with it", "[link]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    RawPeer raw("raw");
    const auto code = church.members().invite(Role::Editor, k_expires, founded.admin);
    keep_entry(church.store, raw.join_entry(church.uid, code));
    church.members().set_size_limit(10, founded.admin);
    const auto lost = entries_of(church.store, "church").back();
    const auto text = church.store.read_entry(lost);
    church.members().rename("Church office");
    church.changed();
    church.store.set_aside_entry(lost);
    const auto store = start_again(church);
    REQUIRE(seventhslide::sync::member_list(*store, church.uid).lost());

    // Greeted while an entry was lost, which came before it said anything.
    REQUIRE(raw.connect_to(church.port()));
    REQUIRE(raw.run_until("hello"));
    keep_entry(church.store, text);
    church.changed();
    raw.hello(church.uid);
    CHECK(run_until(raw, [&] { return told_of_files(raw); }));
    ask(raw, church.uid, 1);
    CHECK(raw.run_until("change"));
}

TEST_CASE("A signage machine whose list lost an entry says how it is only once it has it again", "[link][signage]")
{
    Computer church{"church", "Church PC"};
    Computer sign{"sign", "Lobby screen"};
    const auto founded = put_online(church);
    join_library(sign, church, founded, Role::Signage);
    REQUIRE(settle({&church, &sign}));
    // After its join, which does not rest on it.
    church.members().set_size_limit(10, founded.admin);
    const auto lost = entries_of(church.store, "church").back();
    church.members().rename("Church office");
    church.changed();
    REQUIRE(settle({&church, &sign}));
    church.link.peers().front()->close("the day ends");
    REQUIRE(wait_until([&] { return church.link.peers().empty() && sign.link.peers().empty(); }));
    std::string status = "said";
    sign.link.shared().signage_status = [&](const std::string&) { return std::optional(status); };
    const auto view = [&] { return sign.link.files(church.uid)->view(); };

    RawPeer raw("church");
    const bool connected = GENERATE(false, true);
    if (!connected) {
        sign.store.set_aside_entry(lost);
        (void)start_again(sign);
        sign.reread();
        REQUIRE(view()->members.lost());
    }
    REQUIRE(raw.connect_to(sign.port()));
    raw.hello(church.uid);
    if (connected) {
        // As it is lost while the connection lasts, and something new is to be said.
        REQUIRE(raw.run_until("signage_status"));
        sign.store.set_aside_entry(lost);
        sign.changed();
        REQUIRE(view()->members.lost());
        raw.got.clear();
        status = "said since";
        sign.link.share_signage_status();
    } else {
        REQUIRE(raw.run_until("have"));
    }
    raw.run({&sign});
    CHECK(raw.first("signage_status") == nullptr);
    give_entry(raw, sign, church.store.read_entry(lost));
    REQUIRE(raw.run_until("signage_status"));
    CHECK(raw.first("signage_status")->at("status") == status);
}

TEST_CASE("A join offered while the list cannot be read is answered though it is found to have lost an entry",
          "[link]")
{
    SecondLibrary j;
    auto& church = j.church;
    auto& laptop = j.laptop;
    MemberLog(*j.at_church, church.me, j.school).rename("Church office");
    const auto lost = entries_of(*j.at_church, "church").back();
    MemberLog(*j.at_church, church.me, j.school).rename("Church hall");
    church.link.remove_library(j.school);
    j.at_church->set_aside_entry(lost);
    const auto store = std::make_shared<FaultStore>(j.second.path / "church" / "sync");
    auto members = seventhslide::test::unlistable(store->plan(), "members/");
    church.link.add_library({j.school, church.me.machine, store, j.second.path / "church" / "media", {}, {}, {}});
    church.reread(j.school);
    laptop.reread(j.school);
    laptop.link.connect_to("127.0.0.1", church.port(), church.key(), {{j.school, j.entry}});
    REQUIRE(settle({&church, &laptop}));
    CHECK(entry_numbers(*j.at_laptop, "church").empty());

    members.end();
    CHECK(wait_until([&] { return !entry_numbers(*j.at_laptop, "church").empty(); }));
    CHECK(seventhslide::sync::member_list(*store, j.school).lost());
}

TEST_CASE("A computer that lost a removal says nothing of who is on the list, and shares no file, until it has it "
          "again",
          "[link][hardening]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    RawPeer xan("xan");
    join_raw(xan, church, founded);
    xan.socket.disconnectFromHost();
    REQUIRE(wait_until([&] { return church.link.peers().empty(); }));
    church.members().remove(xan.me.machine, founded.admin);
    const auto removal = entries_of(church.store, "church").back();
    const auto text = church.store.read_entry(removal);
    church.members().rename("Church office");
    church.changed();
    church.store.set_aside_entry(removal);
    const auto store = start_again(church);
    REQUIRE(seventhslide::sync::member_list(*store, church.uid).lost());

    // The one removed is the first to come: it says what it has, not that one is lacking.
    RawPeer again("xan");
    again.me = xan.me;
    REQUIRE(again.connect_to(church.port()));
    again.hello(church.uid);
    again.send({{"type", "have"},
                {"library", church.uid},
                {"ends", {seventhslide::sync::entry_name(text).digest}},
                {"changes", {{xan.me.machine, 1}}}});
    REQUIRE(again.run_until("want_entries"));
    ask(again, church.uid, 1, {founding_of(church)});
    REQUIRE(again.run_until("member"));
    CHECK(again.first("change") == nullptr);
    CHECK(std::ranges::none_of(again.got, [](const nlohmann::json& m) {
        return m.value("type", "") == "want" && !m.at("changes").empty();
    }));
    CHECK(seventhslide::sync::member_list(*store, church.uid).now() == nullptr);
}
