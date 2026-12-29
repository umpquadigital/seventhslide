// SeventhSlide as a server (server.hpp): joining by an invite, holding libraries as
// libraries of its own, passing them between computers, admin work at the
// server, coming back after a restart, leaving; and the program itself run
// as a server with no window system to be had.
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <seventhslide/db/database.hpp>
#include <seventhslide/library/computer_key.hpp>
#include <seventhslide/library/library.hpp>
#include <seventhslide/link/admin.hpp>
#include <seventhslide/link/sync_node.hpp>
#include <seventhslide/server/command_line.hpp>
#include <seventhslide/server/control.hpp>
#include <seventhslide/server/data_folder.hpp>
#include <seventhslide/server/server.hpp>
#include <seventhslide/server/settings_edit.hpp>
#include <seventhslide/sync/file_bytes.hpp>
#include <seventhslide/sync/member_list.hpp>
#include <seventhslide/sync/signed_file.hpp>
#include <seventhslide/sync/sync_store.hpp>
#include <seventhslide/util/file_lock.hpp>
#include <seventhslide/link/discovery.hpp>
#include <seventhslide/link/frames.hpp>

#include "../src/server/commands.hpp"
#include "fixture_files.hpp"
#include "held_thread_helpers.hpp"
#include "link_test_helpers.hpp"
#include "server_test_helpers.hpp"
#include "store_file_helpers.hpp"
#include "sync_test_helpers.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QLocalSocket>
#include <QLockFile>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSqlQuery>

#include <QScopeGuard>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#if !defined(_WIN32)
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

using Catch::Matchers::ContainsSubstring;
using nlohmann::json;
using seventhslide::test::file_bytes;
using seventhslide::test::write_file_bytes;
using seventhslide::server::CommandLine;
using seventhslide::server::Command;
using seventhslide::server::parse_command_line;
using seventhslide::server::Server;
using seventhslide::server::ServerOptions;
using namespace seventhslide::test::link_fixture;
using namespace seventhslide::test::server_fixture;

namespace {

std::string text(Database& db, const std::string& sql)
{
    QSqlQuery q(db.handle());
    REQUIRE(q.exec(QString::fromStdString(sql)));
    REQUIRE(q.next());
    return q.value(0).toString().toStdString();
}

}  // namespace

TEST_CASE("A computer joins a second library over its connection to the server", "[server]")
{
    Computer church{"church", "Church PC"};
    Computer school{"school", "School PC"};
    Computer laptop{"laptop", "Laptop"};
    ServerHost host;
    const auto church_admin = put_online(church);
    const auto school_admin = put_online(school);
    keep_at(church, host, church_admin.admin);
    keep_at(school, host, school_admin.admin);
    REQUIRE(settle_all({&church, &school}, host));
    REQUIRE(host->library_uids().size() == 2);
    join_via(laptop, church.uid, church.members().invite(Role::Editor, k_expires, church_admin.admin), host);
    REQUIRE(settle_all({&laptop}, host));
    REQUIRE(laptop.link.peers().size() == 1);
    auto* connection = laptop.link.peers().front();

    // The school's library too, on an invite, through the same connection.
    const auto code = school.members().invite(Role::Viewer, k_expires, school_admin.admin);
    const auto second = std::make_shared<FolderStore>(laptop.root.path / "second" / "sync");
    FolderStore& second_store = *second;
    const auto second_media = laptop.root.path / "second" / "media";
    laptop.link.add_library({school.uid, machine_of("laptop"), second, second_media, {}, {}, {}});
    MemberLog(second_store, laptop.me, school.uid).join(seventhslide::sync::read_invite(code));
    laptop.reread(school.uid);
    const auto read = seventhslide::sync::member_list(second_store, school.uid);
    REQUIRE(read.now() != nullptr);
    const auto own = seventhslide::sync::own_invite(*read.now(), machine_of("laptop"));
    REQUIRE(own.has_value());
    CHECK(laptop.link.connect_to("127.0.0.1", host->port(), host.key(), {{school.uid, own->entry}}) == connection);
    REQUIRE(settle_all({&laptop, &church, &school}, host));
    INFO("laptop closed: " << why(laptop));
    CHECK(laptop.link.peers().size() == 1);
    CHECK(second_store.sequences(Numbered::Changes, machine_of("school")) == std::vector<std::int64_t>{1});
    CHECK(std::filesystem::exists(second_media / "videos" / "cd34.mp4"));
    CHECK(second_store.admin_keys().empty());  // a viewer's
    REQUIRE(host->library(school.uid) != nullptr);
    const auto held_list = seventhslide::sync::read_members(host->library(school.uid)->store(), school.uid);
    REQUIRE(held_list.find(machine_of("laptop")) != nullptr);
    CHECK(held_list.find(machine_of("laptop"))->role == Role::Viewer);
}

TEST_CASE("The server hears the SeventhSlides on its network, and says which", "[server]")
{
    Computer church{"church", "Church PC"};
    ServerHost host(true);
    const auto founded = put_online(church);
    keep_at(church, host, founded.admin);
    REQUIRE(settle_all({&church}, host));
    REQUIRE(host->discovery() != nullptr);

    seventhslide::link::Discovery::Options options;
    options.port = 0;
    options.targets = {{QHostAddress::LocalHost, host->discovery()->port()}};
    // Said again and again, as every half a minute on a network: one lost on
    // its way is not the last.
    options.interval_ms = 250;
    seventhslide::link::Discovery church_says(church.key().fingerprint(), church.port(), options);
    REQUIRE(church_says.start());
    seventhslide::link::Discovery stranger(std::string(64, 'e'), 4242, options);
    REQUIRE(stranger.start());
    REQUIRE(seventhslide::test::wait_until([&] { return host->status()["neighbours"].size() >= 2; },
                                           seventhslide::test::scaled(20000)));
    const auto status = host->status();
    REQUIRE(status["neighbours"].size() == 2);
    std::set<std::string> names;
    for (const auto& n : status["neighbours"]) {
        names.insert(n["name"].get<std::string>());
        CHECK(n["address"].get<std::string>().starts_with("127.0.0.1:"));
    }
    CHECK(names == std::set<std::string>{"Church PC", ""});
}

TEST_CASE("The server's command line", "[server]")
{
    const auto parse = [](std::vector<std::string> args) { return parse_command_line(args); };

    const auto run = parse({});
    CHECK(run.command == Command::Run);
    CHECK_FALSE(run.port.has_value());  // as its settings say
    CHECK(run.data == seventhslide::server::default_data_dir());

    const auto full = parse({"--data", "/srv/ss", "--port", "9000", "--address", "church.example.org",
                             "--address", "10.0.0.5:9001", "--name", "Church server"});
    CHECK(full.data == "/srv/ss");
    CHECK(full.port == 9000);
    CHECK(full.addresses == std::vector<std::string>{"church.example.org", "10.0.0.5:9001"});
    CHECK(full.name == "Church server");

    const auto join = parse({"join", "CODE"});
    CHECK(join.command == Command::Join);
    CHECK(join.code == "CODE");
    CHECK(parse({"sync"}).command == Command::Sync);
    CHECK(parse({"admin", "3f2a", "invite", "viewer", "--at", "far.example.org", "--at", "203.0.113.9"}).at
          == std::vector<std::string>{"far.example.org", "203.0.113.9"});
    CHECK(parse({"status", "--json"}).json);
    const auto invite = parse({"admin", "3f2a", "invite", "viewer", "--days", "3"});
    CHECK(invite.command == Command::Admin);
    CHECK(invite.library == "3f2a");
    CHECK(invite.action == std::vector<std::string>{"invite", "viewer"});
    CHECK(invite.days == 3);
    CHECK(parse({"admin", "3f2a", "password", "--recovery"}).recovery);
    const auto leave = parse({"leave", "3f2a", "--yes", "--data", "/srv/ss"});
    CHECK(leave.command == Command::Leave);
    CHECK(leave.yes);
    CHECK(leave.data == "/srv/ss");
    CHECK(parse({"--help"}).command == Command::Help);

    CHECK_THROWS_WITH(parse({"bogus"}), ContainsSubstring("no command"));
    CHECK_THROWS_WITH(parse({"status", "--port", "9000"}), ContainsSubstring("for running"));
    CHECK_THROWS_WITH(parse({"leave"}), ContainsSubstring("needs a library"));
    CHECK_THROWS_WITH(parse({"status", "extra"}), ContainsSubstring("more than it takes"));
    CHECK_THROWS_WITH(parse({"--port", "99999"}), ContainsSubstring("whole number"));
    CHECK_THROWS_WITH(parse({"admin", "x", "invite", "editor", "--days", "90"}),
                      ContainsSubstring("whole number"));
    CHECK_THROWS_WITH(parse({"--data"}), ContainsSubstring("needs a value"));
    CHECK_THROWS(parse({"--json"}));
    CHECK(parse({"join"}).command == Command::Join);
    CHECK(parse({"join"}).code.empty());  // asked for
    CHECK_THROWS_WITH(parse({"join", "CODE", "more"}), ContainsSubstring("takes the invite"));
    const auto reach_at = parse({"address", "3f2a", "Laptop", "home.example.org"});
    CHECK(reach_at.command == Command::Address);
    CHECK(reach_at.library == "3f2a");
    CHECK(reach_at.action == std::vector<std::string>{"Laptop", "home.example.org"});
    CHECK(parse({"address", "3f2a", "Laptop", "home.example.org", "203.0.113.9"}).action
          == std::vector<std::string>{"Laptop", "home.example.org", "203.0.113.9"});
    CHECK_THROWS_WITH(parse({"address", "3f2a"}), ContainsSubstring("address LIB COMPUTER"));
    CHECK_THROWS_WITH(parse({"status", "--at", "x"}), ContainsSubstring("--at goes with"));
    CHECK_THROWS_WITH(parse({"status", "--days", "3"}), ContainsSubstring("--days goes with"));
    CHECK_THROWS_WITH(parse({"leave", "3f2a", "--recovery"}), ContainsSubstring("--recovery goes with"));

    using seventhslide::server::parse_size;
    CHECK(parse_size("50GB") == 50'000'000'000);
    CHECK(parse_size("1.5 TB") == 1'500'000'000'000);
    CHECK(parse_size("500mb") == 500'000'000);
    CHECK(parse_size("1234") == 1234);
    CHECK(parse_size("none") == 0);
    CHECK_THROWS(parse_size("lots"));
    CHECK_THROWS(parse_size("-5GB"));
    CHECK_THROWS(parse_size("GB"));

    std::istringstream help(seventhslide::server::usage());
    for (std::string line; std::getline(help, line);) {
        INFO(line);
        CHECK(line.size() <= 90);
    }

    CHECK(seventhslide::server::shell_quoted("#1000") == "'#1000'");
    CHECK(seventhslide::server::shell_quoted("slides") == "slides");
    using seventhslide::server::command_again;
    CHECK(command_again({"settings", "port", "9000"}, "/srv/ss") == "settings port 9000 --data /srv/ss");
    CHECK(command_again({"settings", "name", "$HOME `id` \"x\" \\", "--data", "/srv/ss"}, "/srv/ss")
          == R"(settings name '$HOME `id` "x" \' --data /srv/ss)");
    CHECK(command_again({"settings", "name", "Pastor's; PC", ""}, "/srv/my ss")
          == R"(settings name 'Pastor'\''s; PC' '' --data '/srv/my ss')");
}

TEST_CASE("An address is one, or it is not", "[server]")
{
    using seventhslide::sync::HostPort;
    using seventhslide::sync::parse_address;
    CHECK(parse_address("church.example.org:8766") == HostPort{"church.example.org", 8766});
    CHECK(parse_address("10.0.0.5:1") == HostPort{"10.0.0.5", 1});
    CHECK(parse_address("[2001:db8::1]:8766") == HostPort{"2001:db8::1", 8766});
    CHECK_FALSE(parse_address("church.example.org"));
    CHECK_FALSE(parse_address("church:0"));
    CHECK_FALSE(parse_address("church:70000"));
    CHECK_FALSE(parse_address("::1:8766"));
    CHECK_FALSE(parse_address(":8766"));
}

TEST_CASE("A server joins by an invite, and keeps the library as a library of its own", "[server]")
{
    KeptAtServer kept;
    auto& church = kept.church;
    auto& host = kept.host;
    const auto& founded = kept.founded;
    INFO("church closed: " << why(church));
    CHECK(church.refused.empty());

    // A library of its own: the store, the media and the database.
    REQUIRE(host->library_uids() == std::vector<std::string>{church.uid});
    auto* held = host->library(church.uid);
    REQUIRE(held != nullptr);
    CHECK(held->store().sequences(Numbered::Changes, "church") == std::vector<std::int64_t>{1});
    CHECK(held->store().admin_keys().size() == 1);
    CHECK(std::filesystem::exists(host.root(church.uid) / "media" / "videos" / "cd34.mp4"));
    {
        auto db = host.database(church.uid);
        CHECK(seventhslide::db::library_uid(db) == church.uid);
        seventhslide::test::check_same_records(db, church.db);
    }

    const auto lib = host.library(church.uid);
    CHECK(lib["standing"] == "member");
    CHECK(lib["arrived"] == true);
    CHECK(lib["problem"] == "");
    CHECK(lib["missing_media"] == 0);
    CHECK(lib["change_files"] == 1);
    CHECK(host.computer(church.uid, "church")["connected"] == true);
    CHECK(host.computer(church.uid, "church")["role"] == "editor");
    CHECK(host.computer(church.uid, host.machine(church.uid))["this_computer"] == true);
    CHECK(host.computer(church.uid, host.machine(church.uid))["role"] == "viewer");
    CHECK(host.computer(church.uid, host.machine(church.uid))["holds_admin_key"] == true);

    // Joining what it holds is refused, and leaves it as it was.
    const auto again = host.join(invite_to_reach(church, founded.admin));
    CHECK(again["ok"] == false);
    CHECK_THAT(again["error"].get<std::string>(), ContainsSubstring("holds that library already"));
    CHECK(host->library_uids().size() == 1);
}

TEST_CASE("A server joins by an invite once, unless it reached no computer of the library", "[server]")
{
    Computer church{"church", "Church PC"};
    ServerHost host;
    const auto founded = put_online(church);
    const auto code = invite_to_reach(church, founded.admin);
    REQUIRE(host.join(code)["ok"] == true);
    // Nobody was there to answer: it may try again, after a restart too.
    REQUIRE(host->leave(church.uid)["ok"] == true);
    host.stop();
    host.start();
    REQUIRE(host.join(code)["ok"] == true);
    church.link.connect_to("127.0.0.1", host->port(), std::nullopt);
    REQUIRE(settle_all({&church}, host));
    REQUIRE(church.list().find(host.machine(church.uid)) != nullptr);

    const bool by_hand = GENERATE(false, true);
    CAPTURE(by_hand);
    if (by_hand) {
        host.stop();
        std::filesystem::remove_all(host.root(church.uid));
        host.start();
    }
    REQUIRE(host->leave(church.uid)["ok"] == true);
    host.stop();
    host.start();
    CHECK(host.join(code)["error"] == "This computer joined by this invite before. Ask for a new one.");
    CHECK(host->library_uids().empty());
    CHECK_FALSE(std::filesystem::exists(host.root(church.uid)));
    CHECK(host.join(invite_to_reach(church, founded.admin))["ok"] == true);
}

TEST_CASE("A server reached out to shares nothing with a computer it was not invited through",
          "[server]")
{
    Computer church{"church", "Church PC"};
    Computer other{"other", "Other PC"};
    ServerHost host;
    const auto founded = put_online(church);
    REQUIRE(host.join(invite_to_reach(church, founded.admin))["ok"] == true);
    other.share(seventhslide::db::library_uid(other.db));
    other.link.connect_to("127.0.0.1", host->port(), std::nullopt);
    REQUIRE(settle_all({&other}, host));
    CHECK(other.link.peers().empty());
    CHECK(entry_machines(other.store).empty());
}

TEST_CASE("The same settings on a server: a file, which a flag overrides for a run", "[server]")
{
    seventhslide::test::QtBootstrap qt;
    seventhslide::test::TempDir dir;
    const auto data = dir.path / "server";
    std::filesystem::create_directories(data);
    seventhslide::link::SyncSettings settings;
    settings.computer_name = "Named in the file";
    settings.addresses = {"file.example.org:9000"};
    settings.sync_automatically = false;
    REQUIRE(settings.save(data));
    CHECK(seventhslide::link::SyncSettings::load(data) == settings);

    const auto server_with = [&](std::string name, std::vector<std::string> addresses) {
        ServerOptions options;
        options.data = data;
        options.listen = QHostAddress::LocalHost;
        options.port = 0;
        options.name = std::move(name);
        options.addresses = std::move(addresses);
        options.control = false;
        options.discovery = false;
        return std::make_unique<Server>(std::move(options));
    };
    {
        const auto server = server_with({}, {});
        CHECK(server->identity().computer == "Named in the file");
        CHECK(server->addresses() == std::vector<std::string>{"file.example.org:9000"});
        CHECK_FALSE(server->node().sync_automatically());
        CHECK(server->status()["server"]["sync_automatically"] == false);
    }
    {
        const auto server = server_with("From a flag", {"flag.example.org:9001"});
        CHECK(server->identity().computer == "From a flag");
        CHECK(server->addresses() == std::vector<std::string>{"flag.example.org:9001"});
    }
    // The flags were for that run: the file is as it was.
    CHECK(seventhslide::link::SyncSettings::load(data) == settings);
}

TEST_CASE("The commands' socket is its user's alone, and a second server takes it from no one", "[server]")
{
    ServerHost host;
    const auto name = seventhslide::server::control_name(host.data());
    // Asked from this thread, which the server answers on: never waited for
    // in a way that holds it.
    const auto ask = [&](const QByteArray& frame) {
        QLocalSocket socket;
        socket.connectToServer(name);
        REQUIRE(seventhslide::test::wait_until([&] { return socket.state() == QLocalSocket::ConnectedState; }, 5000));
        socket.write(frame);
        seventhslide::link::FrameReader reader;
        std::optional<json> reply;
        REQUIRE(seventhslide::test::wait_until(
            [&] {
                reader.feed(socket.readAll());
                if (const auto got = reader.next()) {
                    reply = json::parse(got->payload.toStdString(), nullptr, false);
                }
                return reply.has_value();
            },
            10000));
        return *reply;
    };
    const auto status = seventhslide::link::encode_message({{"command", "status"}});
    CHECK(ask(status).contains("libraries"));
#if !defined(_WIN32)
    // A socket file, which only its user may open.
    if (name.startsWith(QLatin1Char('/'))) {
        struct stat st {};
        REQUIRE(::stat(name.toLocal8Bit().constData(), &st) == 0);
        CHECK((st.st_mode & 077) == 0);
    }
#endif

    // Another started on the same data stops before it touches the socket.
    ServerOptions again;
    again.data = host.data();
    again.listen = QHostAddress::LocalHost;
    again.port = 0;
    again.discovery = false;
    CHECK_THROWS_WITH(Server(std::move(again)), ContainsSubstring("Another SeventhSlide server is running"));
    CHECK(ask(status).contains("libraries"));

    // A request nested deeper than any is none.
    const std::string deep = std::string(200000, '[') + std::string(200000, ']');
    const std::string text = R"({"command":"status","more":)" + deep + "}";
    const auto reply = ask(frame_head(static_cast<std::int64_t>(text.size())) + QByteArray::fromStdString(text));
    CHECK(reply.value("ok", true) == false);
    CHECK(ask(status).contains("libraries"));
}

TEST_CASE("A server lacking what it needs says so before it starts", "[server]")
{
    using seventhslide::server::lacking_for_server;
    CHECK(lacking_for_server(true, true, {"/opt/qt/plugins"}).empty());
    CHECK_THAT(lacking_for_server(false, true, {"/opt/qt/plugins", "/usr/bin"}),
               ContainsSubstring("no SQLite driver (the sqldrivers plugin). It looked for plugins in: /opt/qt/plugins, /usr/bin."));
    const auto no_tls = lacking_for_server(true, false, {"/opt/qt/plugins"});
    CHECK_THAT(no_tls, ContainsSubstring("no TLS (the tls plugin, and OpenSSL)"));
    CHECK_THAT(no_tls, !ContainsSubstring("SQLite"));
    const auto neither = lacking_for_server(false, false, {});
    CHECK_THAT(neither, ContainsSubstring("no SQLite driver"));
    CHECK_THAT(neither, ContainsSubstring("no TLS"));
    CHECK_THAT(neither, ContainsSubstring("in: nowhere."));
}

TEST_CASE("The server's status says what media is on its way, in and out", "[server]")
{
    const auto said = [](std::int64_t coming, std::int64_t missing, std::int64_t going) {
        return seventhslide::server::describe_library_state({{"uid", std::string(32, 'a')},
                                                             {"standing", "member"},
                                                             {"problem", ""},
                                                             {"arrived", true},
                                                             {"over_limit", 0},
                                                             {"media_coming", coming},
                                                             {"missing_media", missing},
                                                             {"media_going", going}});
    };
    CHECK(said(0, 0, 0) == "Up to date.");
    CHECK(said(2, 0, 0) == "Getting 2 media file(s).");
    CHECK(said(0, 3, 0) == "Waiting for 3 media file(s).");
    CHECK(said(0, 0, 4) == "Sending 4 media file(s).");
    CHECK(said(1, 3, 4) == "Getting 1 media file(s).");

    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    ServerHost host;
    const auto founded = put_online(church);
    keep_at(church, host, founded.admin);
    join_via(laptop, church.uid, church.members().invite(Role::Viewer, k_expires, founded.admin), host);
    REQUIRE(settle_all({&church, &laptop}, host));
    CHECK(host.library(church.uid)["media_coming"] == 0);
    CHECK(host.library(church.uid)["media_going"] == 0);

    // A computer's thread for reading files through, held: what is asked of it stays
    // on its way.
    std::optional<seventhslide::test::HeldThread> held;
    const auto until = [&](const std::function<bool()>& done) {
        return settle_while([&] { return !done(); });
    };
    laptop.link.peers().front()->close(QStringLiteral("going home"));
    REQUIRE(settle_all({&church, &laptop}, host));

    // A file new at the church: on its way to the server.
    const std::set<std::string> file{"images/new1.png"};
    held.emplace(church.link.shared().checks);
    church.put_file("images/new1.png", "a new picture");
    church.db.exec("INSERT INTO image_files (filename, display_name) VALUES ('new1.png', 'New')");
    REQUIRE(church.sync().sent.size() == 1);
    REQUIRE(until([&] { return host.library(church.uid)["media_coming"] == 1; }));
    CHECK(church.link.media_going(church.uid) == file);
    CHECK(host.library(church.uid)["media_going"] == 0);
    held->release();
    REQUIRE(until([&] { return host.library(church.uid)["media_coming"] == 0; }));
    REQUIRE(settle_all({&church}, host));
    CHECK(church.link.media_going(church.uid).empty());

    // The server has it now, and the laptop back asks it of the server.
    held.emplace(host.server->link().shared().checks);
    reconnect(laptop, host);
    REQUIRE(until([&] { return host.library(church.uid)["media_going"] == 1; }));
    CHECK(laptop.link.media_coming(church.uid) == file);
    held->release();
    REQUIRE(until([&] { return host.library(church.uid)["media_going"] == 0; }));
    REQUIRE(settle_all({&church, &laptop}, host));
    CHECK(laptop.file("images/new1.png") == "a new picture");
}

TEST_CASE("The server's status says what the library waits for, and calls it a problem once it has lasted a day",
          "[server]")
{
    json lib{{"uid", "0123456789abcdef0123456789abcdef"}, {"standing", "member"}, {"problem", ""}, {"arrived", true}};
    const auto said = [&](const json& more) {
        auto now = lib;
        now.update(more);
        return seventhslide::server::describe_library_state(now);
    };
    const auto ago = [](qint64 hours) {
        return QDateTime::currentDateTimeUtc().addSecs(-hours * 3600).toString(Qt::ISODate).toStdString();
    };
    const std::string to_edit = "Waiting for another computer that can edit this library. Open SeventhSlide there.";
    // Hours, not nights: 23 hours nearly always hold a midnight.
    CHECK(said({{"waits", true}, {"waiting_since", ago(23)}}) == to_edit);
    CHECK(said({{"waits", true}, {"waiting_since", ago(25)}}) == "Problem: " + to_edit);
    // Not while a computer connected has more to give: it may be that.
    CHECK(said({{"waits", true}, {"more_comes", true}, {"waiting_since", ago(25)}}) == "Up to date.");
    CHECK(said({{"end", "waits_for_move"}, {"waiting_since", ago(1)}}) == "Waiting to hear from the other computers.");
    CHECK(said({{"waits", true}, {"only_viewer", "Stage"}, {"waiting_since", ago(1)}})
          == "Problem: some changes are only on \"Stage\", which only views this library. Make it an editor to get "
             "them.");

    // One joined and not here yet.
    lib["arrived"] = false;
    lib["end"] = "arriving";
    CHECK(said({{"waiting_since", ago(1)}})
          == "Waiting for another computer that shares this library. Open SeventhSlide there.");
    CHECK(said({{"connected", true}, {"more_comes", true}}) == "Getting the library.");
    CHECK(said({{"connected", true}, {"waiting_since", ago(1)}}) == to_edit);

    // What no wait ends.
    const std::string let_go =
        "Let it go (seventhslide --server leave 01234567), then join it again by a new invite.";
    CHECK(said({{"standing", "ran_out"}})
          == "Problem: the invite ran out before the library could be reached. " + let_go);
    CHECK(said({{"standing", "left_out"}})
          == "Problem: the other computers don't share this library with this server: they haven't heard that it "
             "joined, or it was removed. Connect every computer of the library. If that doesn't help: "
             + let_go);
    CHECK(said({{"end", "put_back"}, {"problem", "in words"}})
          == "Problem: this library was put back from an older copy. " + let_go);
    CHECK(said({{"end", "not_empty"}, {"problem", "in words"}})
          == "Problem: this library already held something, so the shared one can't be put into it. " + let_go);
    CHECK(said({{"end", "too_large"}, {"problem", "in words"}, {"too_large", "Psalm 119"}})
          == "Problem: \"Psalm 119\" is too large to sync, so this library doesn't sync on this server.");
    CHECK(said({{"end", "failed"}, {"problem", "The disk is full."}}) == "Problem: The disk is full.");
    CHECK(said({{"connected", true}, {"more_comes", true}, {"not_kept", "in words"}})
          == "Problem: this server couldn't save what the other computers sent. Make sure its disk isn't full. It "
             "keeps trying.");
}

TEST_CASE("The server's status says why no snapshot is written, below what is on its way", "[server]")
{
    const auto said = [](std::int64_t going, const std::string& why) {
        return seventhslide::server::describe_library_state({{"uid", std::string(32, 'a')},
                                                             {"standing", "member"},
                                                             {"problem", ""},
                                                             {"snapshot_problem", why},
                                                             {"arrived", true},
                                                             {"over_limit", 0},
                                                             {"media_coming", 0},
                                                             {"missing_media", 0},
                                                             {"media_going", going}});
    };
    const std::string why = "No snapshot is written while “King James” (bibles 1), changed here, is too large to sync";
    CHECK(said(0, why) == why + ". Old change files are kept until a snapshot can be written. Sync goes on.");
    CHECK(said(0, "The disk is full.") == "The disk is full. Old change files are kept until a snapshot can be "
                                          "written. Sync goes on.");
    CHECK(said(2, why) == "Sending 2 media file(s).");
    CHECK(said(0, "") == "Up to date.");
}

TEST_CASE("The server's status shows what other computers named, with no control characters", "[server]")
{
    const std::string escape = "\x1b]52;c;cm0gLXJmIH4K\x07\x1b[2J";
    const auto list = [&](const std::string& text) { return json::array({text + escape}); };
    json lib{{"uid", std::string(32, 'a')},
             {"standing", "member"},
             {"arrived", true},
             {"refused", json::array({json{{"machine", machine_of("pew")}, {"name", "Pew" + escape}, {"newer", false}}})},
             {"computers", json::array({json{{"name", "Pew" + escape},
                                             {"role", "viewer"},
                                             {"machine", machine_of("pew")},
                                             {"connected", true},
                                             {"typed_addresses", list("10.0.0.9:8766")}}})},
             {"invites", json::array({json{{"id", "1234" + escape},
                                           {"role", "editor"},
                                           {"expires", ""},
                                           {"made_by", "Office" + escape},
                                           {"addresses", list("10.0.0.4:8766")}}})}};
    const auto state = seventhslide::server::describe_library_state(lib);
    CHECK_THAT(state, ContainsSubstring("a change from \"Pew]52;c;cm0gLXJmIH4K[2J\""));
    CHECK(std::ranges::none_of(state, [](char c) { return static_cast<unsigned char>(c) < 0x20; }));

    lib["only_viewer"] = "Laptop" + escape;
    const json status{{"server", json{{"name", "Server" + escape},
                                      {"version", "1.0"},
                                      {"started", ""},
                                      {"fingerprint", "ab"},
                                      {"port", 8766},
                                      {"addresses", list("10.0.0.2:8766")},
                                      {"data", "/srv" + escape}}},
                      {"libraries", json::array({lib})},
                      {"neighbours", json::array({json{{"name", "Stage" + escape},
                                                       {"address", "10.0.0.3" + escape},
                                                       {"last_heard", ""}}})},
                      {"connections", json::array({json{{"name", "Laptop" + escape}}})}};
    const auto said = seventhslide::server::describe_status(status);
    CHECK_THAT(said, ContainsSubstring("Pew]52;c;cm0gLXJmIH4K[2J"));
    CHECK(std::ranges::none_of(said, [](char c) { return (static_cast<unsigned char>(c) < 0x20 && c != '\n') || c == '\x7f'; }));
}

TEST_CASE("What a server of another version does not say is left out, not read", "[server]")
{
    using namespace seventhslide::server;
    const json no_fields{{"ok", true}, {"server", json::object()}, {"libraries", json::array({json::object()})}};
    for (const auto& status : {json{{"ok", true}}, no_fields}) {
        const auto said = describe_status(status);
        CHECK_THAT(said, ContainsSubstring("No computers connected."));
    }
    CHECK_THAT(describe_status(no_fields), ContainsSubstring("Computers:"));

    const json flagged{{"ok", true}, {"running", true}, {"flags", json::array({"port"})}};
    for (const auto& reply : {json{{"ok", true}}, flagged, json{{"ok", true}, {"settings", json::object()}}}) {
        CHECK_THAT(describe_settings(reply), ContainsSubstring("Announce on the network  not said by the server"));
        CHECK_THAT(describe_settings(reply), ContainsSubstring("Upload speed cap         not said by the server"));
    }
    CHECK_THAT(describe_settings(flagged), ContainsSubstring("for this run: not said by the server"));
}

TEST_CASE("Computers that never meet sync through the server", "[server]")
{
    KeptAtServer kept;
    auto& church = kept.church;
    auto& host = kept.host;
    const auto& founded = kept.founded;
    Computer laptop{"laptop", "Laptop"};

    // The church goes home; the laptop joins through the server alone.
    church.link.peers().front()->close(QStringLiteral("going home"));
    REQUIRE(settle_all({&church}, host));
    const auto code = church.members().invite(Role::Editor, k_expires, founded.admin);
    REQUIRE(seventhslide::sync::read_invite(code).invite.through.size() == 1);
    join_via(laptop, church.uid, code, host);
    REQUIRE(settle_all({&laptop}, host));
    INFO("laptop closed: " << why(laptop));
    CHECK(laptop.file("images/ab12.png") == "lilies");
    CHECK(laptop.joins().files_applied == 1);
    seventhslide::test::check_same_records(laptop.db, church.db);

    // The laptop's change waits at the server for the church.
    laptop.db.exec("UPDATE songs SET key = 'A' WHERE title = 'Amazing Grace'");
    REQUIRE(laptop.sync().sent.size() == 1);
    REQUIRE(settle_all({&laptop}, host));
    {
        auto db = host.database(church.uid);
        CHECK(text(db, "SELECT key FROM songs WHERE title = 'Amazing Grace'") == "A");
    }
    reconnect(church, host);
    REQUIRE(settle_all({&church, &laptop}, host));
    CHECK(church.sync().files_applied >= 1);
    CHECK(church.text("SELECT key FROM songs WHERE title = 'Amazing Grace'") == "A");
    CHECK(host.computer(church.uid, machine_of("laptop"))["connected"] == true);
    CHECK_FALSE(host.computer(church.uid, machine_of("laptop"))["last_heard"].get<std::string>().empty());
    // It passed all of that on, and wrote none of it.
    const auto holder = host.machine(church.uid);
    CHECK(church.store.sequences(Numbered::Changes, holder).empty());
    CHECK(std::ranges::none_of(church.store.snapshots(), [&](const seventhslide::sync::SnapshotName& name) {
        return name.machine == holder;
    }));
}

TEST_CASE("The server joins from the newest snapshot, not from the first change file", "[server]")
{
    Computer church{"church", "Church PC"};
    ServerHost host;
    const auto founded = put_online(church);
    church.snapshot();
    church.db.exec("UPDATE services SET name = 'Divine Service'");
    REQUIRE(church.sync().sent.size() == 1);
    keep_at(church, host, founded.admin);
    REQUIRE(settle_all({&church}, host));
    const auto lib = host.library(church.uid);
    CHECK(lib["arrived"] == true);
    // The snapshot held the first file, which is not at the church any more.
    CHECK(lib["files_applied"] == 2);
    CHECK(church.store.sequences(Numbered::Changes, "church") == std::vector<std::int64_t>{2});
    auto db = host.database(church.uid);
    CHECK(text(db, "SELECT name FROM services") == "Divine Service");
    seventhslide::test::check_same_records(db, church.db);
}

namespace {

/// ``church`` edits a song and sends it: its file 2, its body as ``change`` makes
/// it, signed by the church. The link hears of it.
void rewrite_last(Computer& church, const std::function<void(json&)>& change)
{
    const seventhslide::sync::FileId file{"church", 2};
    church.db.exec("UPDATE songs SET key = 'A' WHERE title = 'Amazing Grace'");
    REQUIRE(church.run_pass(200).files_sent == 1);
    const auto text = church.store.read(Numbered::Changes, file.machine, file.sequence);
    auto body = json::parse(text.substr(text.find('\n') + 1));
    change(body);
    seventhslide::test::write_file_bytes(
        church.root.path / "sync" / "changes" / "church" / "0000000002.json",
        seventhslide::sync::sign_file(seventhslide::sync::change_file_name(church.uid, file), body.dump(),
                                      church.me.key));
    church.changed();
}

}  // namespace

TEST_CASE("A server older than a computer keeps and passes on its files, and says to update",
          "[server]")
{
    KeptAtServer kept;
    auto& church = kept.church;
    auto& host = kept.host;
    const auto& founded = kept.founded;
    Computer laptop{"laptop", "Laptop"};

    // The church's next file, as a newer SeventhSlide would write it: of a
    // format this one reads the label of alone.
    rewrite_last(church, [](json& body) {
        body["format"] = seventhslide::sync::k_change_file_format + 1;
        body["changes"] = "in a shape only the newer SeventhSlide knows";
    });
    REQUIRE(settle_all({&church}, host));
    INFO("church refused: " << (church.refused.empty() ? "" : church.refused.front().toStdString()));
    REQUIRE(host->library(church.uid)->store().sequences(Numbered::Changes, "church")
            == std::vector<std::int64_t>{1, 2});
    REQUIRE(seventhslide::test::wait_until([&] { return !host.library(church.uid)["refused"].empty(); }));
    CHECK(seventhslide::server::describe_library_state(host.library(church.uid))
          == "Problem: a change from \"Church PC\" was made by a newer version of SeventhSlide. Update SeventhSlide on "
             "this server.");

    // Passed on to a computer that joins through the server.
    const auto code = church.members().invite(Role::Editor, k_expires, founded.admin);
    join_via(laptop, church.uid, code, host);
    REQUIRE(settle_all({&church, &laptop}, host));
    CHECK(laptop.store.sequences(Numbered::Changes, "church") == std::vector<std::int64_t>{1, 2});
}

TEST_CASE("A change file no computer can read is kept and passed on as it is, and its writer named", "[server]")
{
    KeptAtServer kept;
    auto& church = kept.church;
    auto& host = kept.host;
    rewrite_last(church, [](json& body) { body["changes"] = "not a list"; });
    REQUIRE(settle_all({&church}, host));
    REQUIRE(seventhslide::test::wait_until([&] { return !host.library(church.uid)["refused"].empty(); }));
    CHECK(host->library(church.uid)->store().sequences(Numbered::Changes, "church")
          == std::vector<std::int64_t>{1, 2});
    CHECK(seventhslide::server::describe_library_state(host.library(church.uid))
          == "Problem: a change from \"Church PC\" can't be read. Nothing newer from it arrives here. Stop syncing "
             "there, then join again with a new invite.");
}

TEST_CASE("Admin work at the server reaches the computers", "[server]")
{
    KeptAtServer kept;
    auto& church = kept.church;
    auto& host = kept.host;
    const auto& founded = kept.founded;
    Computer laptop{"laptop", "Laptop"};
    Computer stage{"stage", "Stage display"};
    const auto& uid = church.uid;

    // An invite made at the server, with the password.
    CHECK(host.admin(uid, {{"action", "invite"}, {"role", "viewer"}, {"password", "wrong password here"}})["error"]
          == "That is not the library's admin password.");
    const auto invite = host.admin(uid, {{"action", "invite"}, {"role", "viewer"}, {"days", 2}, {"password", k_passphrase}});
    REQUIRE(invite["ok"] == true);
    const auto signed_invite = seventhslide::sync::read_invite(invite["code"].get<std::string>());
    CHECK(signed_invite.invite.role == Role::Viewer);
    CHECK(signed_invite.invite.through.front().key == host.key());
    join_via(stage, uid, invite["code"], host);
    REQUIRE(settle_all({&church, &stage}, host));
    INFO("stage closed: " << why(stage));
    REQUIRE(church.list().find(machine_of("stage")) != nullptr);
    CHECK(church.list().find(machine_of("stage"))->role == Role::Viewer);
    CHECK(stage.store.admin_keys().empty());

    const auto editor_code = church.members().invite(Role::Editor, k_expires, founded.admin);
    join_via(laptop, uid, editor_code, host);
    REQUIRE(settle_all({&church, &laptop, &stage}, host));

    // A role, a removal and the size limit, each reaching the church.
    CHECK(host.admin(uid, {{"action", "role"}, {"computer", "Laptop"}, {"role", "viewer"}, {"password", k_passphrase}})["ok"] == true);
    CHECK(host.admin(uid, {{"action", "role"}, {"computer", machine_of("laptop")}, {"role", "viewer"},
                           {"password", k_passphrase}})["error"]
          == "Laptop is a viewer already.");
    // The role and the admin key in one, as the Sync page's Edit card asks.
    CHECK(host.admin(uid, {{"action", "role"}, {"computer", machine_of("laptop")}, {"role", "viewer"}, {"holds", true},
                           {"password", k_passphrase}})["ok"]
          == true);
    // A signage machine's invite; its role, once joined, is its for good,
    // and no other computer becomes one.
    const auto for_sign = host.admin(uid, {{"action", "invite"}, {"role", "signage"}, {"password", k_passphrase}});
    REQUIRE(for_sign["ok"] == true);
    CHECK(seventhslide::sync::read_invite(for_sign["code"].get<std::string>()).invite.role == Role::Signage);
    CHECK(host.admin(uid, {{"action", "role"}, {"computer", machine_of("stage")}, {"role", "signage"},
                           {"password", k_passphrase}})
              ["error"]
              .get<std::string>()
              .starts_with("A computer that holds the library does not become a signage machine"));
    CHECK(host.admin(uid, {{"action", "role"}, {"computer", machine_of("stage")}, {"role", "projectionist"},
                           {"password", k_passphrase}})["error"]
          == "A computer is an editor, a viewer or a signage machine.");
    // An invite waiting, withdrawn by the start of its id.
    const auto unused = host.admin(uid, {{"action", "invite"}, {"role", "editor"}, {"password", k_passphrase}});
    const auto unused_id = seventhslide::sync::read_invite(unused["code"].get<std::string>()).invite.id;
    // Said to the computers here, as any entry written is.
    REQUIRE(settle_while([&] { return !church.list().invites.contains(unused_id); },
                         seventhslide::test::scaled(10000)));
    CHECK(host.admin(uid, {{"action", "withdraw"}, {"invite", "feedface"}, {"password", k_passphrase}})["error"]
              .get<std::string>()
              .starts_with("No invite of this library"));
    const auto withdrawn = host.admin(uid, {{"action", "withdraw"}, {"invite", unused_id.substr(0, 6)},
                                            {"password", k_passphrase}});
    CHECK(withdrawn["invite"] == unused_id);
    CHECK(host.admin(uid, {{"action", "remove"}, {"computer", "Nobody"}, {"password", k_passphrase}})["error"].get<std::string>().starts_with("No computer"));
    CHECK(host.admin(uid, {{"action", "remove"}, {"computer", machine_of("stage")}, {"password", k_passphrase}})["ok"]
          == true);
    CHECK(host.admin(uid, {{"action", "limit"}, {"bytes", 50'000'000'000}, {"password", k_passphrase}})["ok"] == true);
    REQUIRE(settle_all({&church, &laptop}, host));
    const auto list = church.list();
    CHECK(list.find(machine_of("laptop"))->role == Role::Viewer);
    CHECK(list.find(machine_of("laptop"))->holds_admin_key);
    CHECK(list.invites_withdrawn.contains(unused_id));
    CHECK(list.find(machine_of("stage"))->removed);
    CHECK(list.size_limit == 50'000'000'000);
    CHECK(list.refused.empty());
    // Kept on the list for what it sent, and shown no more.
    const auto status = host->status();
    REQUIRE(status["libraries"].size() == 1);
    for (const auto& c : status["libraries"][0]["computers"]) {
        CHECK(c["machine"] != machine_of("stage"));
    }
    // Among the library's computers, that is: a connection still open is
    // said apart from them.
    const auto said = seventhslide::server::describe_status(status);
    const auto computers = said.find("Computers:");
    REQUIRE(computers != std::string::npos);
    CHECK_THAT(said.substr(computers, said.find("Connected now", computers) - computers),
               !ContainsSubstring("Stage display"));

    // A new recovery code, then a new password with it: the code is spent
    // and another made; the old password no longer unlocks anything.
    const auto recovery = host.admin(uid, {{"action", "recovery"}, {"password", k_passphrase}});
    REQUIRE(recovery["ok"] == true);
    const auto by_code = host.admin(uid, {{"action", "password"},
                                          {"recovery_code", recovery["recovery_code"]},
                                          {"new_password", "consider the ravens now"}});
    REQUIRE(by_code["ok"] == true);
    CHECK_FALSE(by_code["recovery_code"].get<std::string>().empty());
    CHECK(host.admin(uid, {{"action", "password"}, {"recovery_code", recovery["recovery_code"]},
                           {"new_password", "a third password here"}})["error"]
          == "That is not the library's recovery code.");
    CHECK(host.admin(uid, {{"action", "password"}, {"password", "consider the ravens now"},
                           {"new_password", "short"}})["ok"] == false);
    const auto changed = host.admin(uid, {{"action", "password"}, {"password", "consider the ravens now"},
                                          {"new_password", "the sparrows are fed"}});
    REQUIRE(changed["ok"] == true);
    CHECK_FALSE(changed.contains("recovery_code"));  // the code stands
    REQUIRE(settle_all({&church, &laptop}, host));
    CHECK_FALSE(church.members().unlock_admin(k_passphrase).has_value());
    CHECK(church.members().unlock_admin("the sparrows are fed").has_value());
    CHECK(church.list().refused.empty());
}

TEST_CASE("Admin work at the server says how many of each computer's files the server has", "[server]")
{
    KeptAtServer kept;
    auto& church = kept.church;
    auto& host = kept.host;
    const auto& uid = church.uid;
    Computer laptop{"laptop", "Laptop"};
    join_via(laptop, uid, church.members().invite(Role::Editor, k_expires, kept.founded.admin), host);
    REQUIRE(settle_all({&church, &laptop}, host));
    laptop.joins();
    laptop.sync();
    for (const auto* key : {"A", "B"}) {
        laptop.db.exec(std::string("UPDATE songs SET key = '") + key + "' WHERE title = 'Amazing Grace'");
        laptop.sync();
        laptop.changed();
    }
    REQUIRE(settle_all({&church, &laptop}, host));
    const auto machine = machine_of("laptop");
    REQUIRE(host->library(uid)->store().sequences(Numbered::Changes, machine) == std::vector<std::int64_t>{1, 2});

    const auto invite = host.admin(uid, {{"action", "invite"}, {"role", "editor"}, {"password", k_passphrase}});
    REQUIRE(invite["ok"] == true);
    CHECK(seventhslide::sync::read_invite(invite["code"].get<std::string>()).invite.files
          == std::map<std::string, std::int64_t>{{"church", 1}, {machine, 2}});
    const auto counted = [&] { return church.list().counted(machine); };
    CHECK(counted() == seventhslide::sync::k_all_files);
    REQUIRE(host.admin(uid, {{"action", "role"}, {"computer", machine}, {"role", "viewer"},
                             {"password", k_passphrase}})["ok"]
            == true);
    REQUIRE(settle_all({&church, &laptop}, host));
    CHECK(counted() == 2);
    REQUIRE(host.admin(uid, {{"action", "remove"}, {"computer", machine}, {"password", k_passphrase}})["ok"] == true);
    REQUIRE(settle_all({&church}, host));
    CHECK(church.list().find(machine)->removed);
    CHECK(counted() == 2);
}

TEST_CASE("The server comes back as it was, and lets a library go", "[server]")
{
    KeptAtServer kept;
    auto& church = kept.church;
    auto& host = kept.host;
    const auto& founded = kept.founded;
    const auto server_machine = host.machine(church.uid);
    const auto server_key = host.key();

    // Stopped and started again: the same server, holding the same library;
    // the church reconnects as a member.
    host.stop();
    REQUIRE(settle({&church}));
    CHECK(std::filesystem::exists(host.data() / "held.json"));
    host.start();
    CHECK(host.machine(church.uid) == server_machine);
    CHECK(host.key() == server_key);
    REQUIRE(host->library_uids() == std::vector<std::string>{church.uid});
    CHECK_FALSE(host.computer(church.uid, "church")["last_heard"].get<std::string>().empty());
    church.db.exec("UPDATE services SET name = 'Divine Service'");
    church.sync();
    reconnect(church, host);
    REQUIRE(settle_all({&church}, host));
    INFO("church closed: " << why(church));
    {
        auto db = host.database(church.uid);
        CHECK(text(db, "SELECT name FROM services") == "Divine Service");
    }

    // Leaving: off the link, the copy kept aside, the list still naming it.
    const auto left = host->leave(church.uid);
    REQUIRE(left["ok"] == true);
    CHECK(left["still_listed"] == true);
    CHECK(host->library_uids().empty());
    CHECK(host->link().libraries().empty());
    CHECK_FALSE(std::filesystem::exists(host.root(church.uid)));
    CHECK(std::filesystem::exists(std::filesystem::path(left["kept_at"].get<std::string>())
                                  / "seventhslide.db"));
    host.stop();
    host.start();
    CHECK(host->library_uids().empty());

    // Joined again by a new invite: a new member, the library whole again.
    REQUIRE(host.join(invite_to_reach(church, founded.admin))["ok"] == true);
    church.link.connect_to("127.0.0.1", host->port(), std::nullopt);
    REQUIRE(settle_all({&church}, host));
    INFO("church closed: " << why(church));
    const auto again = host.machine(church.uid);
    CHECK(again != server_machine);
    const auto list = church.list();
    CHECK(list.find(server_machine)->removed);
    CHECK(list.on_list(server_key) == std::vector{list.find(again)});
    CHECK(list.refused.empty());
    {
        auto db = host.database(church.uid);
        CHECK(text(db, "SELECT name FROM services") == "Divine Service");
    }
}

TEST_CASE("A library the server has no machine id in is listed with its problem, and let go of", "[server]")
{
    KeptAtServer kept;
    auto& church = kept.church;
    auto& host = kept.host;

    // As a server whose machine.json was lost: no id of its own there.
    host.stop();
    {
        seventhslide::library::MachineStore machines(host.data());
        machines.load();
        std::ofstream(machines.file()) << json{{"version", 1}, {"machine_id", machines.machine_id()}}.dump();
    }
    host.start();
    CHECK(host->library(church.uid) == nullptr);
    REQUIRE(host->library_uids() == std::vector<std::string>{church.uid});
    const auto lib = host.library(church.uid);
    REQUIRE(lib.is_object());
    CHECK_THAT(lib["problem"].get<std::string>(), ContainsSubstring("join it again by a new invite"));
    CHECK_THAT(seventhslide::server::describe_status(host->status()),
               ContainsSubstring("Problem: this server has no place of its own"));
    // Nothing else is done in it, and why is said as the status says it.
    const auto why = ContainsSubstring(lib["problem"].get<std::string>());
    json refused;
    host->admin(church.uid, {{"action", "invite"}, {"role", "editor"}}, [&](json reply) { refused = std::move(reply); });
    CHECK(refused["ok"] == false);
    CHECK_THAT(refused["error"].get<std::string>(), why);
    CHECK_THAT(host->reach_at(church.uid, "Church PC", std::nullopt)["error"].get<std::string>(), why);
    // The command says so before it asks for a password.
    {
        seventhslide::server::CommandLine limit;
        limit.command = seventhslide::server::Command::Admin;
        limit.data = host.data();
        limit.library = church.uid;
        limit.action = {"limit", "none"};
        std::istringstream typed;
        std::ostringstream said;
        auto* const in = std::cin.rdbuf(typed.rdbuf());
        auto* const err = std::cerr.rdbuf(said.rdbuf());
        std::atomic<int> status = -1;
        std::thread command([&] { status = seventhslide::server::run_command(limit); });
        const bool ended = seventhslide::test::wait_until([&] { return status != -1; });
        command.join();
        std::cin.rdbuf(in);
        std::cerr.rdbuf(err);
        CHECK(ended);
        CHECK(status == 1);
        CHECK_THAT(said.str(), why);
        CHECK_THAT(said.str(), !ContainsSubstring("password"));
    }

    const auto left = host->leave(church.uid);
    REQUIRE(left["ok"] == true);
    CHECK(left["still_listed"] == true);
    CHECK(host->library_uids().empty());
    CHECK_FALSE(std::filesystem::exists(host.root(church.uid)));
}

TEST_CASE("A library the server joined with another key is listed with its problem, and held again with the key",
          "[server]")
{
    KeptAtServer kept;
    auto& church = kept.church;
    auto& host = kept.host;
    const auto machine = host.machine(church.uid);

    // The key lost, and a new one made.
    host.stop();
    const auto key_file = seventhslide::library::computer_key_file(host.data());
    std::filesystem::rename(key_file, host.dir.path / "kept.pem");
    host.start();
    CHECK(host->library(church.uid) == nullptr);
    REQUIRE(host->library_uids() == std::vector<std::string>{church.uid});
    CHECK_THAT(seventhslide::server::describe_status(host->status()),
               ContainsSubstring("Problem: this server's sync key is not the one it joined this library with"));

    SECTION("the key put back")
    {
        host.stop();
        std::filesystem::rename(host.dir.path / "kept.pem", key_file);
        host.start();
        REQUIRE(host->library(church.uid) != nullptr);
        CHECK(host.machine(church.uid) == machine);
    }
    SECTION("let go of")
    {
        REQUIRE(host->leave(church.uid)["ok"] == true);
        CHECK(host->library_uids().empty());
        host.stop();
        seventhslide::library::MachineStore machines(host.data());
        machines.load();
        CHECK_FALSE(machines.machine_id_in(church.uid).has_value());
    }
}

TEST_CASE("A library the server cannot read the list of is listed with its problem, and held once it can, or let go of",
          "[server]")
{
    KeptAtServer kept;
    auto& church = kept.church;
    auto& host = kept.host;
    const auto machine = host.machine(church.uid);
    host.stop();
    const auto entry =
        seventhslide::test::unread_entry(seventhslide::library::sync_root(host.root(church.uid)) / "members");
    std::filesystem::create_directories(entry);
    host.hold_again_ms = 50;
    host.start();
    CHECK(host->library(church.uid) == nullptr);
    CHECK_THAT(seventhslide::server::describe_status(host->status()),
               ContainsSubstring("Problem: this library's folder cannot all be read here"));
    SECTION("read again")
    {
        std::filesystem::remove(entry);
        REQUIRE(seventhslide::test::wait_until([&] { return host->library(church.uid) != nullptr; }));
        CHECK(host.machine(church.uid) == machine);
        CHECK(host.library(church.uid)["problem"] == "");
    }
    SECTION("let go of")
    {
        REQUIRE(host->leave(church.uid)["ok"] == true);
        CHECK(host->library_uids().empty());
    }
}

TEST_CASE("A server does not start on a file of its own it cannot read, and leaves it as it is", "[server]")
{
    ServerHost host;
    const auto data = host.data();
    seventhslide::link::SyncSettings settings;
    settings.computer_name = "Church server";
    REQUIRE(settings.save(data));
    host.stop();
    write_file_bytes(data / "held.json", json{{"format", 1}, {"libraries", json::array()}}.dump());
    const auto check_refused = [&](const std::string& name, const std::string& bytes, const std::string& why) {
        CAPTURE(name, bytes);
        const auto file = data / name;
        const auto before = file_bytes(file);
        write_file_bytes(file, bytes);
        CHECK_THROWS_WITH(host.start(), ContainsSubstring(file.string()) && ContainsSubstring(why)
                                            && !ContainsSubstring("\n"));
        CHECK(file_bytes(file) == bytes);
        std::filesystem::remove(file);
        std::filesystem::create_directories(file);
        CHECK_THROWS_WITH(host.start(), ContainsSubstring(file.string()) && ContainsSubstring("cannot be read"));
        CHECK(std::filesystem::is_directory(file));
        std::filesystem::remove(file);
        write_file_bytes(file, before);
        host.start();
        host.stop();
    };
    check_refused("computer_key.pem", "not a key", "is damaged");
    check_refused("machine.json", "{", "is damaged");
    check_refused("machine.json", json{{"version", 1}, {"machine_id", "x"}}.dump(), "its machine id is not one");
    check_refused("sync_settings.json", "{", "is damaged");
    check_refused("held.json", "{", "is damaged");
    check_refused("held.json", R"({"format": 1})", "is damaged");
    check_refused("held.json", R"({"format": 2, "libraries": []})", "is version 2");
    check_refused("held.json",
                  json{{"format", 1}, {"libraries", {{{"uid", std::string(32, 'a')}}, {{"uid", "x"}}}}}.dump(),
                  "it lists a library without its id");

    // Damaged while it runs, the settings command says so.
    host.start();
    write_file_bytes(data / "sync_settings.json", "{");
    const auto said = host->settings();
    CHECK(said["ok"] == false);
    CHECK_THAT(said["error"].get<std::string>(), ContainsSubstring("is damaged"));
    CHECK(host->set_settings({{"share_address", false}})["ok"] == false);
    CHECK(host->node().share_address());
    CHECK(file_bytes(data / "sync_settings.json") == "{");

    // With none running, the settings command says so too, shown or changed.
    host.stop();
    const auto none = [](const json&, int) -> json { throw seventhslide::server::NoServer("none"); };
    for (const auto& changes : {std::optional<json>(), std::optional<json>(json{{"share_address", false}})}) {
        const auto reply = seventhslide::server::ask_settings(data, none, changes);
        CHECK(reply["ok"] == false);
        CHECK_THAT(reply["error"].get<std::string>(), ContainsSubstring("is damaged"));
    }
    CHECK(file_bytes(data / "sync_settings.json") == "{");
}

TEST_CASE("A server given a new name goes by it on its libraries' lists", "[server]")
{
    // The sync every computer runs puts its name on each list, a server's
    // as a desktop's.
    KeptAtServer kept;
    auto& church = kept.church;
    auto& host = kept.host;
    const auto machine = host.machine(church.uid);
    REQUIRE(church.list().find(machine) != nullptr);
    CHECK(church.list().find(machine)->name == "Church server");

    host.stop();
    REQUIRE(settle({&church}));  // the church sees it go
    host.name = "Hall server";
    host.start();
    reconnect(church, host);
    REQUIRE(settle_all({&church}, host));
    INFO("church closed: " << why(church));
    CHECK(church.list().find(machine)->name == "Hall server");
    CHECK(church.list().refused.empty());
}

TEST_CASE("How a computer is reached is always what the list can keep", "[server]")
{
    seventhslide::test::QtBootstrap qt;
    seventhslide::test::TempDir dir;
    seventhslide::library::MachineStore machines(dir.path);
    const auto node_with = [&](std::vector<std::string> addresses, bool network) {
        auto options = node_options(machines, dir.path, network);
        options.addresses = std::move(addresses);
        return std::make_unique<seventhslide::link::SyncNode>(
            seventhslide::sync::Identity{"node", "Node", seventhslide::crypto::SigningKey::generate()}, options);
    };
    {
        const auto node = node_with({"slides.example.org", "slides.example.org:9001", "[::1]", "::1"}, true);
        const auto port = std::to_string(node->port());
        CHECK(node->addresses()
              == std::vector<std::string>{"slides.example.org:" + port, "slides.example.org:9001", "[::1]:" + port,
                                          "[::1]:" + port});
    }
    {
        const auto node = node_with(std::vector<std::string>(seventhslide::sync::k_most_addresses + 5, "host.example.org"),
                                    true);
        CHECK(node->addresses().size() == seventhslide::sync::k_most_addresses);
    }
    {
        // Not listening: only what names its own port.
        const auto node = node_with({"slides.example.org", "slides.example.org:9001"}, false);
        CHECK(node->addresses() == std::vector<std::string>{"slides.example.org:9001"});
        CHECK(node_with({}, false)->addresses().empty());
    }
    {
        // Listening at one address: at that one, not at the computer's others.
        const auto node = node_with({}, true);
        CHECK(node->addresses() == std::vector<std::string>{"127.0.0.1:" + std::to_string(node->port())});
    }
}

TEST_CASE("Of the IPv6 addresses a computer finds, it gives the global ones that last", "[server]")
{
    using seventhslide::link::ipv6_to_give;
    const auto entry = [](const char* ip) {
        QNetworkAddressEntry e;
        e.setIp(QHostAddress(QString::fromLatin1(ip)));
        e.setDnsEligibility(QNetworkAddressEntry::DnsEligible);
        // As a home router hands them out: an end, a week off.
        e.setAddressLifetime(QDeadlineTimer(std::chrono::hours(24 * 7)), QDeadlineTimer(std::chrono::hours(24 * 7)));
        return e;
    };
    CHECK(ipv6_to_give(entry("2a01:4f8:1:2::5")));
    CHECK_FALSE(ipv6_to_give(entry("fd05:ac4d:7313::5")));  // unique local
    CHECK_FALSE(ipv6_to_give(entry("fe80::1")));
    CHECK_FALSE(ipv6_to_give(entry("::1")));
    CHECK_FALSE(ipv6_to_give(entry("192.168.1.5")));
    auto privacy = entry("2a01:4f8:1:2:8821:f5c7:cf90:56af");
    privacy.setDnsEligibility(QNetworkAddressEntry::DnsIneligible);
    CHECK_FALSE(ipv6_to_give(privacy));
    auto unknown = entry("2a01:4f8:1:2::6");  // where Qt cannot tell (macOS)
    unknown.setDnsEligibility(QNetworkAddressEntry::DnsEligibilityUnknown);
    CHECK(ipv6_to_give(unknown));
    auto given_up = entry("2a01:4f8:1:2::7");  // its network moved on: still valid, no longer used
    given_up.setAddressLifetime(QDeadlineTimer(0), QDeadlineTimer(std::chrono::hours(1)));
    CHECK_FALSE(ipv6_to_give(given_up));
    auto by_hand = entry("2a01:4f8:1:2::8");  // set by hand
    by_hand.clearAddressLifetime();
    CHECK(ipv6_to_give(by_hand));

    // What this computer finds, each one the list takes.
    seventhslide::test::QtBootstrap qt;
    seventhslide::test::TempDir dir;
    seventhslide::library::MachineStore machines(dir.path);
    auto options = node_options(machines, dir.path, true);
    options.listen = QHostAddress::Any;
    const seventhslide::link::SyncNode node(
        seventhslide::sync::Identity{"node", "Node", seventhslide::crypto::SigningKey::generate()}, options);
    for (const auto& a : node.addresses()) {
        INFO(a);
        const auto at = seventhslide::sync::parse_address(a);
        REQUIRE(at);
        const QHostAddress ip(QString::fromStdString(at->host));
        CHECK((ip.protocol() == QAbstractSocket::IPv4Protocol || (ip.isGlobal() && !ip.isUniqueLocalUnicast())));
    }
}

TEST_CASE("An address that is not one is said, and takes no address's place", "[server]")
{
    seventhslide::test::QtBootstrap qt;
    seventhslide::test::TempDir dir;
    for (const std::string bad : {"my host.org", "[2001:db8::1", "[not v6]", "a:b:c d"}) {
        INFO(bad);
        ServerOptions options;
        options.data = dir.path / "server";
        options.listen = QHostAddress::LocalHost;
        options.port = 0;
        options.addresses = {bad};
        options.control = false;
        options.discovery = false;
        CHECK_THROWS_WITH(Server(std::move(options)), ContainsSubstring("is not an address"));
    }

    // Changed while running: what the list has stands.
    KeptAtServer kept;
    auto& church = kept.church;
    auto& host = kept.host;
    const auto machine = host.machine(church.uid);
    const auto before = church.list().find(machine)->addresses;
    REQUIRE_FALSE(before.empty());
    host->node().set_addresses({"my host.org"});
    CHECK(host->node().addresses().empty());
    REQUIRE(settle_all({&church}, host));
    CHECK(church.list().find(machine)->addresses == before);
    // One good among them: that one.
    host->node().set_addresses({"my host.org", "slides.example.org:9001"});
    CHECK(host->node().unusable_addresses() == std::vector<std::string>{"my host.org"});
    CHECK(seventhslide::test::wait_until([&] {
        const auto list = church.list();
        const auto* member = list.find(machine);
        return member != nullptr && member->addresses == std::vector<std::string>{"slides.example.org:9001"};
    }));
}

TEST_CASE("Where a server reaches a computer can be typed for it, there alone", "[server]")
{
    KeptAtServer kept;
    auto& church = kept.church;
    auto& host = kept.host;
    const auto& founded = kept.founded;
    const auto& uid = church.uid;

    using Addresses = std::vector<std::string>;
    const auto set = host->reach_at(uid, "Church PC", Addresses{"church.example.org", "203.0.113.9:9000"});
    CHECK(set["ok"] == true);
    CHECK(set["name"] == "Church PC");
    const auto both = nlohmann::json::array({"church.example.org:8766", "203.0.113.9:9000"});
    CHECK(set["addresses"] == both);
    CHECK(host.computer(uid, "church")["typed_addresses"] == both);
    CHECK_THAT(seventhslide::server::describe_status(host->status()),
               ContainsSubstring("set to be reached at church.example.org:8766, 203.0.113.9:9000"));
    // Asked, not said; and on no list.
    CHECK(host->reach_at(uid, "church", std::nullopt)["addresses"] == both);
    CHECK(church.list().find("church")->addresses.empty());

    CHECK_THAT(host->reach_at(uid, "church", Addresses{"not an address at all"})["error"].get<std::string>(),
               ContainsSubstring("is not an address"));
    CHECK_THAT(host->reach_at(uid, "Nobody", Addresses{"x.example.org"})["error"].get<std::string>(),
               ContainsSubstring("Neither a computer nor an invite"));
    CHECK_THAT(host->reach_at(uid, "Church server", Addresses{"x.example.org"})["error"].get<std::string>(),
               ContainsSubstring("this server"));

    CHECK(host->reach_at(uid, "church", Addresses{})["addresses"].empty());
    CHECK(host.computer(uid, "church")["typed_addresses"].empty());

    // An invite waiting, by the start of its id: where its computer is.
    const auto code = church.members().invite(Role::Viewer, k_expires, founded.admin);
    church.changed(uid);
    REQUIRE(settle_all({&church}, host));
    const auto id = seventhslide::sync::read_invite(code).invite.id;
    const auto at = host->reach_at(uid, id.substr(0, 6), Addresses{"far.example.org"});
    CHECK(at["invite"] == id);
    CHECK(at["addresses"] == nlohmann::json::array({"far.example.org:8766"}));
    CHECK(host->reach().invite_addresses(uid, id) == Addresses{"far.example.org:8766"});
    const auto said = seventhslide::server::describe_status(host->status());
    CHECK_THAT(said, ContainsSubstring("Invites waiting"));
    CHECK_THAT(said, ContainsSubstring("reached out to at far.example.org:8766"));
}

TEST_CASE("Joined while not syncing automatically, a server waits for the library to come", "[server]")
{
    Computer church{"church", "Church PC"};
    ServerHost host;
    const auto founded = put_online(church);
    host.stop();
    seventhslide::link::SyncSettings settings;
    settings.sync_automatically = false;
    REQUIRE(settings.save(host.data()));
    host.start();
    REQUIRE(host->node().paused());
    CHECK_THAT(seventhslide::server::describe_status(host->status()), ContainsSubstring("Syncs only when asked"));

    REQUIRE(host.join(invite_to_reach(church, founded.admin))["ok"] == true);
    // Longer than syncing would wait with nothing moving: nobody has come yet.
    run_events_for(1000);
    CHECK_FALSE(host->node().paused());

    church.link.connect_to("127.0.0.1", host->port(), std::nullopt);
    REQUIRE(settle_all({&church}, host));
    INFO("church closed: " << why(church));
    CHECK(host->library(church.uid)->store().sequences(Numbered::Changes, "church") == std::vector<std::int64_t>{1});
    // All of it here: it waits to be asked again.
    CHECK(seventhslide::test::wait_until([&] { return host->node().paused(); }, seventhslide::test::scaled(10000)));
}

TEST_CASE("A server says where it is on its libraries' lists, and invites name it there", "[server]")
{
    KeptAtServer kept;
    auto& church = kept.church;
    auto& host = kept.host;
    const auto& founded = kept.founded;
    const auto machine = host.machine(church.uid);
    REQUIRE(church.list().find(machine) != nullptr);
    // Once in, it says where it is: its join, then that.
    CHECK(church.list().find(machine)->addresses == host->addresses());
    CHECK(entry_numbers(church.store, machine) == std::vector<std::int64_t>{1, 2});

    // Back on another port: it says so, and an invite names it there.
    host.stop();
    REQUIRE(settle({&church}));
    host.start();
    reconnect(church, host);
    REQUIRE(settle_all({&church}, host));
    INFO("church closed: " << why(church));
    CHECK(church.list().find(machine)->addresses == host->addresses());
    CHECK(entry_numbers(church.store, machine) == std::vector<std::int64_t>{1, 2, 3});
    CHECK(church.list().refused.empty());
    const auto invite = seventhslide::sync::read_invite(church.members().invite(Role::Editor, k_expires, founded.admin));
    REQUIRE(invite.invite.through.size() == 1);
    CHECK(invite.invite.through.front().addresses == host->addresses());
}

TEST_CASE("A server says that a library an earlier version shared no longer syncs, and lets it go", "[server]")
{
    ServerHost host;
    host.stop();
    std::filesystem::remove_all(host.data());
    seventhslide::test::unpack_beta4("server", host.data());
    const auto uid =
        nlohmann::json::parse(file_bytes(host.data() / "held.json")).at("libraries").front().at("uid").get<std::string>();
    const auto files = seventhslide::test::files_under(host.root(uid));
    host.start();
    const auto lib = host.library(uid);
    CHECK(lib.value("standing", std::string()) == "not_synced");
    CHECK(lib.value("problem", std::string())
          == "it was shared by an earlier SeventhSlide, so it no longer syncs. Let it go (seventhslide --server leave "
                 + uid.substr(0, 8) + "), then join it again by a new invite.");
    CHECK(seventhslide::test::files_under(host.root(uid)) == files);

    // It takes the library it became by an invite, before the old one is let
    // go or after.
    Computer church("church", "Church PC");
    const auto founded = put_online(church);
    keep_at(church, host, founded.admin);
    const auto left = host->leave(uid);
    CHECK(left["ok"] == true);
    CHECK(left["still_listed"] == false);
    CHECK(seventhslide::test::files_under(left["kept_at"].get<std::string>()) == files);
    CHECK(host->status()["libraries"].size() == 1);
}

TEST_CASE("A server takes no library without a good invite", "[server]")
{
    Computer church{"church", "Church PC"};
    ServerHost host;
    const auto founded = put_online(church);
    {
        const LoggedWarnings logged;
        CHECK_THAT(host.join("not an invite")["error"].get<std::string>(), ContainsSubstring("not an invite"));
        CHECK(logged.count({"invite"}) == 0);  // mistyped, nothing is wrong
    }
    CHECK(host->library_uids().empty());

    // Expired: nothing is left behind of it.
    const auto expired = host.join(church.members().invite(Role::Viewer, "2000-01-01T00:00:00Z", founded.admin));
    CHECK(expired["ok"] == false);
    CHECK_THAT(expired["error"].get<std::string>(), ContainsSubstring("expired"));
    CHECK(host->library_uids().empty());
    CHECK_FALSE(std::filesystem::exists(host.root(church.uid)));

    // Nor one for a signage machine: a server is none.
    const auto for_sign = host.join(church.members().invite(Role::Signage, k_expires, founded.admin));
    CHECK(for_sign["ok"] == false);
    CHECK_THAT(for_sign["error"].get<std::string>(), ContainsSubstring("for a signage machine"));
    CHECK(host->library_uids().empty());

    // Nor one whose uid could name somewhere else on the disk.
    seventhslide::sync::Invite sly;
    sly.library = "../../etc";
    sly.expires = k_expires;
    sly.id = "0000000000000000";
    CHECK(host.join(seventhslide::sync::invite_code(sly, SigningKey::generate()))["ok"] == false);
    CHECK(host->library_uids().empty());
    CHECK_FALSE(std::filesystem::exists(host.data() / "etc"));
}

TEST_CASE("A server and a change to its settings made directly never have its data folder at once", "[server]")
{
    using seventhslide::util::FileLock;
    ServerHost host;
    const auto data = host.data();
    const auto none = [](const json&, int) -> json { throw seventhslide::server::NoServer("none"); };

    // A server that does not answer keeps its settings as they are.
    const auto refused = seventhslide::server::ask_settings(data, none, json{{"computer_name", "Not this"}});
    CHECK(refused["ok"] == false);
    CHECK_THAT(refused["error"].get<std::string>(), ContainsSubstring("not answering"));
    CHECK(seventhslide::link::SyncSettings::load(data).computer_name.empty());

    // None starts while they are changed: they hold the server's lock.
    host.stop();
    {
        FileLock editing;
        REQUIRE(editing.take(seventhslide::server::data_folder_lock(data)) == FileLock::Got::Taken);
        CHECK_THROWS_WITH(host.start(), ContainsSubstring("Another SeventhSlide server is running"));
    }
    const auto changed = seventhslide::server::ask_settings(data, none, json{{"computer_name", "Hall server"}});
    CHECK(changed["ok"] == true);
    CHECK(seventhslide::link::SyncSettings::load(data).computer_name == "Hall server");
    host.start();
}

TEST_CASE("A server whose lock cannot be taken does not start, nor are its settings changed", "[server]")
{
    ServerHost host;
    host.stop();
    const auto data = host.data();
    const auto lock_file = seventhslide::server::data_folder_lock(data);
    // A folder in its place, which nothing can lock.
    REQUIRE(std::filesystem::remove(lock_file));
    REQUIRE(std::filesystem::create_directory(lock_file));
    CHECK_THROWS_WITH(host.start(), ContainsSubstring("filesystem whose locks work"));
    CHECK(host.server == nullptr);

    const auto none = [](const json&, int) -> json { throw seventhslide::server::NoServer("none"); };
    const auto refused = seventhslide::server::ask_settings(data, none, json{{"computer_name", "Not this"}});
    CHECK(refused["ok"] == false);
    CHECK_THAT(refused["error"].get<std::string>(), ContainsSubstring("filesystem whose locks work"));
    CHECK(seventhslide::link::SyncSettings::load(data).computer_name.empty());

    REQUIRE(std::filesystem::remove(lock_file));
    host.start();
    CHECK(host.server != nullptr);
}

#if !defined(_WIN32)
TEST_CASE("A server that died leaves no lock behind", "[server]")
{
    ServerHost host;
    host.stop();
    const auto lock_file = seventhslide::server::data_folder_lock(host.data());
    // It names a process that is running, by its id, name, host and boot, as
    // the lock a server held before this one left it when it was process 1 in
    // a container, killed and started again as process 1.
    {
        const auto written = host.dir.path / "written.lock";
        QLockFile named(QString::fromStdString(written.string()));
        REQUIRE(named.tryLock(0));
        std::filesystem::copy_file(written, lock_file, std::filesystem::copy_options::overwrite_existing);
    }

    // Another process has the folder, as a server running would, until it is
    // killed. It says it holds it, then waits for what never comes. It takes
    // the lock as util::FileLock does, by the system's calls alone: after a
    // fork, nothing that may allocate.
    const char* const lock_name = lock_file.c_str();
    int told[2];
    int never[2];
    REQUIRE(pipe(told) == 0);
    REQUIRE(pipe(never) == 0);
    const pid_t other = fork();
    REQUIRE(other >= 0);
    if (other == 0) {
        close(told[0]);
        close(never[1]);
        const int file = open(lock_name, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
        const char got = file >= 0 && flock(file, LOCK_EX | LOCK_NB) == 0 ? 'y' : 'n';
        char nothing = 0;
        // Waits to be killed; it ends by itself only if the test does.
        ssize_t read_back = -1;
        if (write(told[1], &got, 1) == 1) {
            do {
                read_back = read(never[0], &nothing, 1);
            } while (read_back < 0 && errno == EINTR);
        }
        _exit(read_back == 0 ? 0 : 1);
    }
    close(told[1]);
    close(never[0]);
    int status = 0;
    auto reaped = false;
    const auto kill_it = [&] {
        if (!reaped) {
            if (kill(other, SIGKILL) == 0) {
                pid_t waited = -1;
                do {
                    waited = waitpid(other, &status, 0);
                } while (waited < 0 && errno == EINTR);
                reaped = waited == other;
            }
        }
    };
    const auto cleanup = qScopeGuard([&] {
        kill_it();
        close(told[0]);
        close(never[1]);
    });
    char got = 0;
    ssize_t heard = -1;
    do {
        heard = read(told[0], &got, 1);
    } while (heard < 0 && errno == EINTR);
    REQUIRE(heard == 1);
    REQUIRE(got == 'y');
    CHECK_THROWS_WITH(host.start(), ContainsSubstring("Another SeventhSlide server is running"));

    kill_it();
    REQUIRE(reaped);
    CHECK(WIFSIGNALED(status));
    CHECK(std::filesystem::exists(lock_file));
    host.start();
    CHECK(host.server != nullptr);
}
#endif

#ifdef SEVENTHSLIDE_APP_PROGRAM
namespace {

/// The program itself run as a server, in a data folder of its own, and its commands.
struct ServerProgram {
    seventhslide::test::TempDir dir;
    std::filesystem::path data{dir.path / "server"};
    QString program = QStringLiteral(SEVENTHSLIDE_APP_PROGRAM);
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    QProcess server;

    ServerProgram()
    {
        // Nothing graphical can start: a QGuiApplication would stop the program.
        env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("no-such-platform"));
        env.remove(QStringLiteral("DISPLAY"));
        env.remove(QStringLiteral("WAYLAND_DISPLAY"));
        server.setProcessEnvironment(env);
    }
    ~ServerProgram()
    {
        server.kill();
        server.waitForFinished();
    }

    std::pair<int, std::string> command(QStringList args, const QByteArray& input = {})
    {
        QProcess p;
        p.setProcessEnvironment(env);
        args.prepend(QStringLiteral("--server"));
        args << QStringLiteral("--data") << QString::fromStdString(data.string());
        p.start(program, args);
        REQUIRE(p.waitForStarted());
        if (!input.isEmpty()) {
            p.write(input);
        }
        p.closeWriteChannel();
        // The computers here answer the server meanwhile.
        QElapsedTimer timer;
        timer.start();
        while (p.state() != QProcess::NotRunning && timer.elapsed() < 30000) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            p.waitForFinished(20);
        }
        REQUIRE(p.state() == QProcess::NotRunning);
        return {p.exitCode(), p.readAllStandardOutput().toStdString() + p.readAllStandardError().toStdString()};
    }

    /// Started on ``port`` (0 for any), and its status once it answers.
    json start(quint16 port)
    {
        server.start(program, {QStringLiteral("--server"), QStringLiteral("--data"),
                               QString::fromStdString(data.string()), QStringLiteral("--port"),
                               QString::number(port), QStringLiteral("--address"), QStringLiteral("127.0.0.1"),
                               QStringLiteral("--name"), QStringLiteral("Process server"),
                               QStringLiteral("--no-discovery")});
        REQUIRE(server.waitForStarted());
        QElapsedTimer started;
        started.start();
        while (started.elapsed() < 20000) {
            const auto [code, out] = command({QStringLiteral("status"), QStringLiteral("--json")});
            if (code == 0) {
                return json::parse(out);
            }
            REQUIRE(server.state() == QProcess::Running);
            QThread::msleep(100);
        }
        FAIL("The server did not answer: " << server.readAllStandardError().toStdString());
        return {};
    }
};

}  // namespace
#endif

TEST_CASE("The program runs as a server with no window system to be had", "[server]")
{
#ifndef SEVENTHSLIDE_APP_PROGRAM
    SKIP("The program is not built here");
#else
    ServerProgram program;
    auto& server = program.server;
    const auto& data = program.data;
    const auto command = [&](QStringList args, const QByteArray& input = {}) {
        return program.command(std::move(args), input);
    };
    const auto status = program.start(0);
    CHECK(status["server"]["name"] == "Process server");
    CHECK(status["libraries"].empty());

    // Joined by the command, on an invite from a computer here, which reaches
    // out to it.
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    // Asked for, so it is in no process list; pasted with its line end.
    const auto [join_status, join_out] = command({QStringLiteral("join")},
                                                 QByteArray::fromStdString(invite_to_reach(church, founded.admin) + " \n"));
    INFO(join_out);
    REQUIRE(join_status == 0);
    church.link.connect_to("127.0.0.1", status["server"]["port"].get<quint16>(), std::nullopt);
    json lib;
    QElapsedTimer waited;
    waited.start();
    while (waited.elapsed() < 30000) {
        settle({&church}, 500);
        const auto [code, out] = command({QStringLiteral("status"), QStringLiteral("--json")});
        REQUIRE(code == 0);
        const auto now = json::parse(out);
        if (!now["libraries"].empty() && now["libraries"][0]["arrived"] == true
            && now["libraries"][0]["last_sync"] != "") {
            lib = now["libraries"][0];
            break;
        }
    }
    INFO("church closed: " << why(church));
    REQUIRE(lib.is_object());
    CHECK(lib["uid"] == church.uid);
    CHECK(lib["standing"] == "member");
    CHECK(lib["problem"] == "");
    {
        auto db = Database::open_file(seventhslide::library::database_file(data / "libraries" / church.uid));
        seventhslide::test::check_same_records(db, church.db);
    }

    // The status a person reads, admin work with the password on stdin, and
    // leaving.
    const auto [read_code, read] = command({QStringLiteral("status")});
    CHECK(read_code == 0);
    CHECK_THAT(read, ContainsSubstring("Process server"));
    CHECK_THAT(read, ContainsSubstring("Church PC"));
    CHECK_THAT(read, ContainsSubstring("connected now"));
    const auto lib_arg = QString::fromStdString(church.uid.substr(0, 6));
    // A viewer holds no admin key until given one.
    const auto [no_key_code, no_key] =
        command({QStringLiteral("admin"), lib_arg, QStringLiteral("invite"), QStringLiteral("viewer")},
                QByteArray(k_passphrase) + "\n");
    CHECK(no_key_code == 1);
    CHECK_THAT(no_key, ContainsSubstring("holds no copy of the library's admin key"));
    // Its machine id in the library.
    std::string here;
    for (const auto& c : lib["computers"]) {
        if (c["this_computer"] == true) {
            here = c["machine"].get<std::string>();
        }
    }
    church.members().set_key_holder(here, true, founded.admin);
    church.changed();
    int invite_code = 1;
    std::string invite;
    QElapsedTimer key_came;
    key_came.start();
    while (invite_code != 0 && key_came.elapsed() < 20000) {
        settle({&church}, 500);
        std::tie(invite_code, invite) =
            command({QStringLiteral("admin"), lib_arg, QStringLiteral("invite"), QStringLiteral("viewer")},
                    QByteArray(k_passphrase) + "\n");
    }
    CHECK(invite_code == 0);
    CHECK_THAT(invite, ContainsSubstring("Invite for a viewer"));
    const auto [wrong_code, wrong] =
        command({QStringLiteral("admin"), lib_arg, QStringLiteral("invite"), QStringLiteral("editor")},
                "not the password\n");
    CHECK(wrong_code == 1);
    CHECK_THAT(wrong, ContainsSubstring("not the library's admin password"));
    const auto [leave_code, leave] = command({QStringLiteral("leave"), lib_arg, QStringLiteral("--yes")});
    CHECK(leave_code == 0);
    CHECK_THAT(leave, ContainsSubstring("still lists this server"));

    server.terminate();
    REQUIRE(server.waitForFinished(10000));
    CHECK(server.exitStatus() == QProcess::NormalExit);
    CHECK(server.exitCode() == 0);
    CHECK_THAT(server.readAllStandardError().toStdString(), ContainsSubstring("The server stopped."));
#endif
}

TEST_CASE("A server killed at any moment comes back with all it had, and syncs on", "[server]")
{
#if defined(_WIN32) || !defined(SEVENTHSLIDE_APP_PROGRAM)
    SKIP("Killed as Linux and macOS do it, where the program is built");
#else
    // More by hand: SEVENTHSLIDE_SERVER_KILLS=200, and another SEVENTHSLIDE_SEED.
    bool given = false;
    int kills = qEnvironmentVariableIntValue("SEVENTHSLIDE_SERVER_KILLS", &given);
    kills = given ? kills : 8;
    const int seed = qEnvironmentVariableIntValue("SEVENTHSLIDE_SEED");
    CAPTURE(seed);
    std::mt19937 rng(static_cast<unsigned>(seed));
    const auto below = [&rng](unsigned n) { return static_cast<int>(rng() % n); };

    ServerProgram server;
    const auto port = server.start(0)["server"]["port"].get<quint16>();
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};  // it knows the server alone
    const auto founded = put_online(church);
    // Its profile names song 99, which is none: with many kills one gets that number.
    church.db.exec("UPDATE style_profiles SET data = '{}'");
    REQUIRE(server.command({QStringLiteral("join")},
                           QByteArray::fromStdString(invite_to_reach(church, founded.admin) + "\n")).first == 0);
    const auto database = seventhslide::library::database_file(server.data / "libraries" / church.uid);

    std::vector<std::string> songs;
    std::map<std::string, std::string> pictures;
    const auto add_song = [&](Database& db, const std::string& by) {
        songs.push_back("Song " + std::to_string(songs.size()) + " of " + by);
        db.exec("INSERT INTO songs (title, lyrics) VALUES ('" + songs.back() + "', 'x')");
    };
    std::string machine;  // the server's
    std::optional<seventhslide::crypto::PublicKey> key;
    // What it writes before it knows that is not kept.
    const auto knows_it_edits = [&] {
        try {
            seventhslide::sync::FolderStore store(
                seventhslide::library::sync_root(server.data / "libraries" / church.uid));
            return seventhslide::sync::read_members(store, church.uid).may_write(machine);
        } catch (const std::exception&) {
            return false;
        }
    };
    const auto turn = [&] {
        if (church.link.peers().empty()) {
            church.link.connect_to("127.0.0.1", port, std::nullopt);
        }
        run_events_for(20);
        church.sync_after(5);
        if (!key) {
            const auto list = church.list();
            for (const auto& [id, member] : list.members) {
                if (id != church.me.machine) {
                    machine = id;
                    key = *list.key_of(id);
                }
            }
            if (key) {
                // An editor, whose own files and snapshots are cut short too.
                church.members().set_role(machine, Role::Editor, founded.admin);
                church.changed();
                join_through(laptop, church.uid, church.members().invite(Role::Editor, k_expires, founded.admin),
                             *key, port);
                church.changed();
            }
            return;
        }
        if (laptop.link.peers().empty()) {
            laptop.link.connect_to("127.0.0.1", port, *key, {{church.uid, laptop.join_entry()}});
        }
        laptop.sync_after(5);
    };

    const auto server_wrote = [&songs] {
        return std::ranges::any_of(songs, [](const auto& song) { return song.ends_with("the server"); });
    };
    // On a slow machine it knows only after more of them that it edits.
    for (int i = 0; i < kills || (!given && !server_wrote() && i < 10 * kills); ++i) {
        CAPTURE(i);
        QElapsedTimer timer;
        timer.start();
        const int life = seventhslide::test::scaled(below(1500));
        while (timer.elapsed() < life) {
            if (below(3) == 0) {
                add_song(church.db, "the church");
            }
            if (below(12) == 0) {
                const auto name = "k" + std::to_string(pictures.size()) + ".png";
                church.db.exec("INSERT INTO image_files (filename, display_name) VALUES ('" + name + "', 'x')");
                church.put_file("images/" + name, std::string(400'000 + pictures.size(), 'p'));
                pictures[name] = church.file("images/" + name);
            }
            if (laptop.last.arrived && below(3) == 0) {
                add_song(laptop.db, "the laptop");
            }
            turn();
        }
        // It died by nothing but this, and what it had is a library still.
        REQUIRE(server.server.state() == QProcess::Running);
        QProcess sends;
        if (i % 2 == 1 && std::filesystem::exists(database) && knows_it_edits()) {
            {
                auto db = Database::open_file(database);
                if (seventhslide::db::library_uid(db) == church.uid) {
                    add_song(db, "the server");
                }
            }
            sends.setProcessEnvironment(server.env);
            sends.start(server.program, {QStringLiteral("--server"), QStringLiteral("sync"), QStringLiteral("--data"),
                                         QString::fromStdString(server.data.string())});
            run_events_for(below(300));
        }
        server.server.kill();
        REQUIRE(server.server.waitForFinished());
        sends.waitForFinished();
        INFO(server.server.readAllStandardError().toStdString());
        server.start(port);
    }

    const auto holds_all = [&](Database& db) {
        return db.query_int64("SELECT COUNT(*) FROM songs WHERE title LIKE 'Song % of the %'", -1)
                   == static_cast<std::int64_t>(songs.size())
               && db.query_int64("SELECT COUNT(*) FROM image_files WHERE filename LIKE 'k%'", -1)
                      == static_cast<std::int64_t>(pictures.size());
    };
    const auto media = server.data / "libraries" / church.uid / "media" / "images";
    REQUIRE(seventhslide::test::wait_until(
        [&] {
            turn();
            if (!std::filesystem::exists(database) || !laptop.last.arrived || !holds_all(church.db)
                || !holds_all(laptop.db)) {
                return false;
            }
            auto db = Database::open_file(database);
            return holds_all(db) && std::ranges::all_of(pictures, [&](const auto& picture) {
                       return std::filesystem::exists(media / picture.first);
                   });
        },
        seventhslide::test::scaled(60000)));
    INFO("church closed: " << why(church));
    auto db = Database::open_file(database);
    for (auto* other : {&laptop.db, &db}) {
        for (const auto& song : songs) {
            INFO(song);
            CHECK(other->query_int64("SELECT COUNT(*) FROM songs WHERE title = '" + song + "'", -1) == 1);
        }
        seventhslide::test::check_same_records(church.db, *other);
    }
    // It had written itself, too, before one of the kills.
    CHECK((given || server_wrote()));
    for (const auto& [name, bytes] : pictures) {
        INFO(name);
        CHECK(file_bytes(media / name) == bytes);
    }
    const auto [code, out] = server.command({QStringLiteral("status"), QStringLiteral("--json")});
    REQUIRE(code == 0);
    const auto lib = json::parse(out)["libraries"][0];
    INFO(lib.dump(1));
    CHECK(lib["standing"] == "member");
    CHECK(lib["problem"] == "");
#endif
}

TEST_CASE("A server removed while it was off is shown removed, and keeps the library", "[server]")
{
    KeptAtServer kept;
    auto& church = kept.church;
    auto& host = kept.host;
    const auto uid = church.uid;
    const auto machine = host.machine(uid);
    host.stop();
    church.members().remove(machine, kept.founded.admin);
    FolderStore store(seventhslide::library::sync_root(host.root(uid)));
    const auto have = entry_numbers(store, "church");
    for (const auto n : entry_numbers(church.store, "church")) {
        if (std::ranges::find(have, n) == have.end()) {
            keep_entry(store, entry_text(church.store, "church", n));
        }
    }
    host.start();
    REQUIRE(seventhslide::test::wait_until([&] { return host.library(uid)["end"] == "removed"; }));
    const auto lib = host.library(uid);
    CHECK(lib["standing"] == "removed");
    CHECK(host.machine(uid) == machine);
    auto db = host.database(uid);
    seventhslide::test::check_same_records(db, church.db);
}
