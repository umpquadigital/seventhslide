// Automatic sending (link::AutoSender) over real connections: an editor keeps
// the signage machines that play a program with it on up to date with changes
// made anywhere, leaves a change to the computer it was made on, sends nothing
// a machine plays already, and never pushes an old copy before it has caught
// up.

#include <catch2/catch_test_macros.hpp>

#include "signage_machine_test_helpers.hpp"
#include "test_qt_app.hpp"

#include <seventhslide/link/auto_sender.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/model/live_source.hpp>
#include <seventhslide/signage/program.hpp>

#include <QSignalSpy>

#include <memory>
#include <optional>
#include <string>

using seventhslide::link::AutoSender;
using seventhslide::link::LibrarySync;
using seventhslide::link::SyncNode;
using seventhslide::sync::Role;
using namespace seventhslide::test::link_fixture;
using namespace seventhslide::test::server_fixture;
using namespace seventhslide::test::signage_machine;

namespace {

/// Past what the automatic sender waits, and what comes of it.
constexpr int k_quiet_ms = 2500;

/// A program of one entry, an NDI source (no file to fetch), made on the
/// church and synced to the server: its uid.
std::string make_program(OnNetwork& net, const std::string& name)
{
    seventhslide::db::SignageRepository repo(net.church.db);
    auto made = seventhslide::signage::new_program(name, "UTC");
    const seventhslide::model::SignageEntry entry{
        .item_type = std::string(seventhslide::model::k_item_type_live),
        .data = seventhslide::model::live_item_data({"ndi", "STUDIO (Camera 1)", {}})};
    made.entries = {entry};
    const auto program = repo.create_program(made);
    net.church.sync();
    REQUIRE(settle_all({&net.church}, net.host));
    return program.uid;
}

/// The row of program ``uid`` in ``db``; 0 when it is not there.
std::int64_t row_of_program(seventhslide::db::Database& db, const std::string& uid)
{
    for (const auto& row : seventhslide::db::SignageRepository(db).list_programs()) {
        if (row.uid == uid) {
            return row.id;
        }
    }
    return 0;
}

/// An edit on the church, synced to the server: the program renamed.
void rename_at_church(OnNetwork& net, const std::string& uid, const std::string& name)
{
    seventhslide::db::SignageRepository(net.church.db).rename_program(row_of_program(net.church.db, uid), name);
    net.church.sync();
    REQUIRE(settle_all({&net.church}, net.host));
}

/// Automatic sending switched for program ``uid``, on the church; synced to
/// the server.
void set_auto_send(OnNetwork& net, const std::string& uid, bool on)
{
    seventhslide::db::SignageRepository(net.church.db).set_auto_send(row_of_program(net.church.db, uid), on);
    net.church.sync();
    REQUIRE(settle_all({&net.church}, net.host));
}

/// Whether ``host`` has automatic sending on for program ``uid``.
bool has_auto_send(OnNetwork& net, ServerHost& host, const std::string& uid)
{
    auto db = host.database(net.uid());
    return seventhslide::db::SignageRepository(db).auto_send_programs().contains(uid);
}

/// Join ``host`` to the library as another editor, waited for until it has
/// program ``uid``.
void join_editor(OnNetwork& net, ServerHost& host, const std::string& uid)
{
    REQUIRE(host.join(net.church.members().invite(Role::Editor, k_expires, net.founded.admin, {},
                                                  seventhslide::sync::ComputerAddress{net.church.me.machine,
                                                                                      net.church.key(), {}}))
                ["ok"]
            == true);
    REQUIRE(settle_all({&net.church}, net.host));
    REQUIRE(seventhslide::test::wait_until(
        [&] {
            auto db = host.database(net.uid());
            return row_of_program(db, uid) != 0;
        },
        30000));
}

/// Wait until ``a`` and ``b`` have the same newest Send to the machine, and
/// have caught up, with automatic sending on for program ``uid``.
void wait_alike(OnNetwork& net, ServerHost& a, ServerHost& b, const std::string& uid)
{
    REQUIRE(seventhslide::test::wait_until(
        [&] {
            const auto here = a->node().newest_send(net.uid(), net.id());
            const auto there = b->node().newest_send(net.uid(), net.id());
            return here && there && here->send.send.uid == there->send.send.uid
                   && a->node().auto_sender()->caught_up(net.uid()) && b->node().auto_sender()->caught_up(net.uid())
                   && has_auto_send(net, a, uid) && has_auto_send(net, b, uid);
        },
        30000));
}

/// An edit made on ``host``, as a window's would be: program ``uid`` renamed.
void rename_here(OnNetwork& net, ServerHost& host, const std::string& uid, const std::string& name)
{
    auto db = host.database(net.uid());
    seventhslide::db::SignageRepository(db).rename_program(row_of_program(db, uid), name);
    emit host->node().library(net.uid())->edited();
}

/// Send the machine program ``uid`` from ``node``, as made there, by hand;
/// waited for until it plays it.
void send_by_hand(OnNetwork& net, SyncNode& node, const std::string& uid)
{
    std::shared_ptr<const seventhslide::signage::Edition> edition;
    node.library(net.uid())->make_edition(uid, net.id(), [&](const LibrarySync::MadeEdition& made) {
        REQUIRE(made.edition);
        edition = made.edition;
    });
    REQUIRE(seventhslide::test::wait_until([&] { return edition != nullptr; }, 20000));
    std::optional<std::string> refused;
    node.send(net.uid(), net.id(), uid, edition, [&](std::string why) { refused = std::move(why); });
    REQUIRE(seventhslide::test::wait_until([&] { return refused.has_value(); }, 20000));
    REQUIRE(refused->empty());
    REQUIRE(seventhslide::test::wait_until(
        [&] { return net.machine->playing() && net.machine->playing()->edition == edition->hash; }, 20000));
}

/// What the machine plays is called ``name``, once it is.
bool plays_name(OnNetwork& net, const std::string& name, int ms = 30000)
{
    return seventhslide::test::wait_until(
        [&] { return net.machine->playing() && net.machine->playing()->name == name; }, ms);
}

}  // namespace

TEST_CASE("An edit made on a computer the machine never reaches reaches it through sync and the automatic sender",
          "[signage][machine][auto_send]")
{
    seventhslide::test::ensure_qt_application();
    OnNetwork net;
    const auto program = make_program(net, "Lobby");
    auto& server = net.host->node();
    send_by_hand(net, server, program);

    // The church never reaches the machine; the server does, and sends by
    // itself.
    set_auto_send(net, program, true);
    QSignalSpy sent(server.auto_sender(), &AutoSender::sent);
    rename_at_church(net, program, "Front lobby");
    REQUIRE(plays_name(net, "Front lobby"));
    CHECK(sent.count() == 1);

    SECTION("nothing is sent again while the machine plays what it would send")
    {
        // The machine says its status again, and the library syncs: no send.
        net.machine->refresh_hardware();
        net.hardware = screens(2);
        net.machine->refresh_hardware();
        net.church.sync();
        REQUIRE(settle_all({&net.church}, net.host));
        seventhslide::test::run_events_for(k_quiet_ms);
        CHECK(sent.count() == 1);
    }
    SECTION("switched off, it sends nothing")
    {
        set_auto_send(net, program, false);
        rename_at_church(net, program, "Hall");
        seventhslide::test::run_events_for(k_quiet_ms);
        CHECK(net.machine->playing()->name == "Front lobby");
    }
}

TEST_CASE("A computer switched off while a program changed does not push its old copy when it comes back",
          "[signage][machine][auto_send]")
{
    seventhslide::test::ensure_qt_application();
    OnNetwork net;
    const auto program = make_program(net, "Lobby");

    // A second editor, on the machine's network too, with the program as it
    // was, then switched off.
    ServerHost other(true);
    join_editor(net, other, program);
    set_auto_send(net, program, true);
    REQUIRE(seventhslide::test::wait_until([&] { return has_auto_send(net, other, program); }, 30000));
    other.stop();

    // Meanwhile the program changes, and the machine plays the new version.
    auto& server = net.host->node();
    rename_at_church(net, program, "Front lobby");
    send_by_hand(net, server, program);
    const auto plays = net.machine->playing()->edition;

    // Back: its library held back, so it cannot catch up. What it would send
    // now is its old copy.
    other.start();
    other->node().set_paused(true);
    QSignalSpy sent(other->node().auto_sender(), &AutoSender::sent);
    QSignalSpy looked(other->node().auto_sender(), &AutoSender::looked);
    // Past the settle: not caught up, it does not even look.
    other->node().auto_sender()->changed(net.uid());
    seventhslide::test::run_events_for(k_quiet_ms);
    CHECK_FALSE(other->node().auto_sender()->caught_up(net.uid()));
    CHECK(looked.isEmpty());
    CHECK(sent.isEmpty());

    // Let go on, it catches up first, then looks, and finds the machine was
    // sent what it would send.
    other->node().set_paused(false);
    REQUIRE(seventhslide::test::wait_until(
        [&] {
            auto db = other.database(net.uid());
            return seventhslide::db::SignageRepository(db).get_program(row_of_program(db, program))->name
                   == "Front lobby";
        },
        30000));
    REQUIRE(seventhslide::test::wait_until([&] { return !looked.isEmpty(); }, 30000));
    CHECK(other->node().auto_sender()->caught_up(net.uid()));
    CHECK(sent.isEmpty());
    CHECK(net.machine->playing()->edition == plays);
}

TEST_CASE("Two automatic senders with edits the other lacks send once each, then settle",
          "[signage][machine][auto_send]")
{
    seventhslide::test::ensure_qt_application();
    OnNetwork net;
    const auto program = make_program(net, "Lobby");
    ServerHost other(true);
    join_editor(net, other, program);
    auto& server = net.host->node();
    send_by_hand(net, server, program);
    // Both have that Send, and caught up; then their sync held back: each
    // makes an edit of its own the other has not got yet, and sends it.
    set_auto_send(net, program, true);
    wait_alike(net, net.host, other, program);
    server.set_paused(true);
    other->node().set_paused(true);
    QSignalSpy sent_here(server.auto_sender(), &AutoSender::sent);
    QSignalSpy sent_there(other->node().auto_sender(), &AutoSender::sent);
    rename_here(net, net.host, program, "Front lobby");
    {
        auto there = other.database(net.uid());
        seventhslide::db::SignageRepository repo(there);
        repo.set_time_zone(row_of_program(there, program), "Europe/London");
    }
    emit other->node().library(net.uid())->edited();
    REQUIRE(seventhslide::test::wait_until([&] { return sent_here.count() == 1 && sent_there.count() == 1; },
                                           30000));

    // Sync goes on: both edits reach both, and the machine plays them both.
    server.set_paused(false);
    other->node().set_paused(false);
    server.library(net.uid())->sync_now();
    other->node().library(net.uid())->sync_now();
    REQUIRE(seventhslide::test::wait_until(
        [&] {
            auto db = other.database(net.uid());
            const auto p = seventhslide::db::SignageRepository(db).get_program(row_of_program(db, program));
            return p->name == "Front lobby" && p->time_zone == "Europe/London";
        },
        30000));
    REQUIRE(seventhslide::test::wait_until(
        [&] { return sent_here.count() + sent_there.count() >= 3; }, 60000));
    // Then they settle. Each sends what both now make unless the newest Send
    // is it: once, or, when both look before either's Send has reached the
    // other, once each.
    seventhslide::test::run_events_for(2 * k_quiet_ms);
    const auto settled = sent_here.count() + sent_there.count();
    CHECK(settled <= 4);
    seventhslide::test::run_events_for(2 * k_quiet_ms);
    CHECK(sent_here.count() + sent_there.count() == settled);
    // What it plays is what each would send.
    std::shared_ptr<const seventhslide::signage::Edition> mine;
    server.library(net.uid())->make_edition(program, net.id(), [&](const LibrarySync::MadeEdition& made) {
        mine = made.edition;
    });
    REQUIRE(seventhslide::test::wait_until([&] { return mine != nullptr; }, 20000));
    CHECK(seventhslide::test::wait_until(
        [&] { return net.machine->playing() && net.machine->playing()->edition == mine->hash; }, 30000));
}

TEST_CASE("The computer a change is made on sends it, and the others leave it to that one",
          "[signage][machine][auto_send]")
{
    seventhslide::test::ensure_qt_application();
    const AutoSender::Waits waits{.settle_ms = 500, .stand_in_ms = 6000};
    OnNetwork net(nullptr, {}, waits);
    const auto program = make_program(net, "Lobby");
    ServerHost other(true, waits);
    join_editor(net, other, program);
    send_by_hand(net, net.host->node(), program);
    set_auto_send(net, program, true);
    wait_alike(net, net.host, other, program);

    QSignalSpy sent_here(net.host->node().auto_sender(), &AutoSender::sent);
    QSignalSpy sent_there(other->node().auto_sender(), &AutoSender::sent);
    rename_here(net, net.host, program, "Front lobby");
    net.host->node().library(net.uid())->sync_now();
    REQUIRE(plays_name(net, "Front lobby"));
    CHECK(sent_here.count() == 1);
    // The other has the change too; it looks, once its time has come, and
    // finds it sent.
    REQUIRE(seventhslide::test::wait_until(
        [&] {
            auto db = other.database(net.uid());
            return seventhslide::db::SignageRepository(db).get_program(row_of_program(db, program))->name
                   == "Front lobby";
        },
        30000));
    QSignalSpy looked(other->node().auto_sender(), &AutoSender::looked);
    REQUIRE(seventhslide::test::wait_until([&] { return !looked.isEmpty(); }, 30000));
    CHECK(sent_there.isEmpty());
    CHECK(sent_here.count() == 1);
}

TEST_CASE("A computer whose program did not change sends nothing over what another sent",
          "[signage][machine][auto_send]")
{
    seventhslide::test::ensure_qt_application();
    OnNetwork net;
    const auto program = make_program(net, "Lobby");
    ServerHost other(true);
    join_editor(net, other, program);
    send_by_hand(net, net.host->node(), program);
    QSignalSpy looked_here(net.host->node().auto_sender(), &AutoSender::looked);
    QSignalSpy looked_there(other->node().auto_sender(), &AutoSender::looked);
    set_auto_send(net, program, true);
    wait_alike(net, net.host, other, program);
    // Each has found it sent.
    REQUIRE(seventhslide::test::wait_until([&] { return !looked_here.isEmpty() && !looked_there.isEmpty(); }, 30000));

    // The other sends a version of its own by hand, of a change that never
    // reaches the rest: what they have stays as it was.
    QSignalSpy sent_here(net.host->node().auto_sender(), &AutoSender::sent);
    QSignalSpy sent_there(other->node().auto_sender(), &AutoSender::sent);
    other->node().set_paused(true);
    auto* lib = other->node().library(net.uid());
    auto db = other.database(net.uid());
    seventhslide::db::SignageRepository repo(db);
    const auto row = row_of_program(db, program);
    repo.rename_program(row, "Back lobby");
    std::shared_ptr<const seventhslide::signage::Edition> edition;
    lib->make_edition(program, net.id(), [&](const LibrarySync::MadeEdition& made) { edition = made.edition; });
    REQUIRE(seventhslide::test::wait_until([&] { return edition != nullptr; }, 20000));
    repo.rename_program(row, "Lobby");
    std::optional<std::string> refused;
    other->node().send(net.uid(), net.id(), program, edition, [&](std::string why) { refused = std::move(why); });
    REQUIRE(seventhslide::test::wait_until([&] { return refused.has_value(); }, 20000));
    REQUIRE(refused->empty());
    other->node().set_paused(false);
    lib->sync_now();
    REQUIRE(plays_name(net, "Back lobby"));
    looked_here.clear();
    looked_there.clear();
    net.host->node().auto_sender()->changed(net.uid());
    other->node().auto_sender()->changed(net.uid());
    REQUIRE(seventhslide::test::wait_until([&] { return !looked_here.isEmpty() && !looked_there.isEmpty(); }, 30000));
    CHECK(sent_here.isEmpty());
    CHECK(sent_there.isEmpty());
    CHECK(net.machine->playing()->name == "Back lobby");
}
