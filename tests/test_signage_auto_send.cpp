#include <catch2/catch_test_macros.hpp>

#include "signage_machine_test_helpers.hpp"

#include <seventhslide/link/auto_sender.hpp>

#include <QSignalSpy>

#include <string>

using seventhslide::link::AutoSender;
using seventhslide::sync::Role;
using namespace seventhslide::test::link_fixture;
using namespace seventhslide::test::server_fixture;
using namespace seventhslide::test::signage_machine;

namespace {

/// Past what the automatic sender waits, and what comes of it.
constexpr int k_quiet_ms = 2500;

/// Program ``uid`` as ``host`` has it.
seventhslide::model::SignageProgram program_at(OnNetwork& net, ServerHost& host, const std::string& uid)
{
    auto db = host.database(net.uid());
    seventhslide::db::SignageRepository repo(db);
    return repo.get_program(repo.program_id(uid)).value();
}

/// An edit on the church, synced to the server: the program renamed.
void rename_at_church(OnNetwork& net, const std::string& uid, const std::string& name)
{
    seventhslide::db::SignageRepository repo(net.church.db);
    repo.rename_program(repo.program_id(uid), name);
    net.church.sync();
    REQUIRE(settle_all({&net.church}, net.host));
}

/// Automatic sending switched for program ``uid``, on the church; synced to
/// the server.
void set_auto_send(OnNetwork& net, const std::string& uid, bool on)
{
    seventhslide::db::SignageRepository repo(net.church.db);
    repo.set_auto_send(repo.program_id(uid), on);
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
            return seventhslide::db::SignageRepository(db).program_id(uid) != 0;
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
    seventhslide::db::SignageRepository repo(db);
    repo.rename_program(repo.program_id(uid), name);
    emit host->node().library(net.uid())->edited();
}

/// What the machine plays is called ``name``, once it is.
bool plays_name(OnNetwork& net, const std::string& name)
{
    return seventhslide::test::wait_until(
        [&] { return net.machine->playing() && net.machine->playing()->name == name; }, 30000);
}

}  // namespace

TEST_CASE("An edit made on a computer the machine never reaches reaches it through sync and the automatic sender",
          "[signage][machine][auto_send]")
{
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
        [&] { return program_at(net, other, program).name == "Front lobby"; }, 30000));
    REQUIRE(seventhslide::test::wait_until([&] { return !looked.isEmpty(); }, 30000));
    CHECK(other->node().auto_sender()->caught_up(net.uid()));
    CHECK(sent.isEmpty());
    CHECK(net.machine->playing()->edition == plays);
}

TEST_CASE("Two automatic senders with edits the other lacks send once each, then settle",
          "[signage][machine][auto_send]")
{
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
        repo.set_time_zone(repo.program_id(program), "Europe/London");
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
            const auto there = program_at(net, other, program);
            return there.name == "Front lobby" && there.time_zone == "Europe/London";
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
    const auto mine = edition_of(net, server, program, net.id());
    CHECK(seventhslide::test::wait_until(
        [&] { return net.machine->playing() && net.machine->playing()->edition == mine->hash; }, 30000));
}

TEST_CASE("An edit made in a pause reaches the machine during it, though a sync is owed",
          "[signage][machine][auto_send]")
{
    OnNetwork net;
    const auto program = make_program(net, "Lobby");
    auto& server = net.host->node();
    send_by_hand(net, server, program);
    set_auto_send(net, program, true);
    REQUIRE(seventhslide::test::wait_until([&] { return server.auto_sender()->caught_up(net.uid()); }, 30000));
    auto* lib = server.library(net.uid());
    const auto settled = [&] { return server.link().heard(net.uid()).heard.settled; };
    REQUIRE(seventhslide::test::wait_until([&] { return settled() && !lib->busy(); }));

    // A sync runs while the church has a change that is still to come, which then
    // comes; the pause begins before the next.
    server.link().set_paused(true);
    {
        seventhslide::db::SignageRepository repo(net.church.db);
        repo.set_time_zone(repo.program_id(program), "Europe/London");
    }
    net.church.sync();
    REQUIRE(seventhslide::test::wait_until([&] { return !settled(); }, 30000));
    lib->sync_now();
    REQUIRE(seventhslide::test::wait_until([&] { return !lib->report().settled && !lib->busy(); }, 30000));
    lib->set_paused(true);
    server.link().set_paused(false);
    REQUIRE(seventhslide::test::wait_until(settled, 30000));
    server.set_paused(true);
    REQUIRE(lib->put_off());

    rename_here(net, net.host, program, "Front lobby");
    CHECK(plays_name(net, "Front lobby"));
    CHECK(lib->put_off());
}

TEST_CASE("The computer a change is made on sends it, and the others leave it to that one",
          "[signage][machine][auto_send]")
{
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
        [&] { return program_at(net, other, program).name == "Front lobby"; }, 30000));
    QSignalSpy looked(other->node().auto_sender(), &AutoSender::looked);
    REQUIRE(seventhslide::test::wait_until([&] { return !looked.isEmpty(); }, 30000));
    CHECK(sent_there.isEmpty());
    CHECK(sent_here.count() == 1);
}

TEST_CASE("A computer whose program did not change sends nothing over what another sent",
          "[signage][machine][auto_send]")
{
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
    auto db = other.database(net.uid());
    seventhslide::db::SignageRepository repo(db);
    const auto row = repo.program_id(program);
    repo.rename_program(row, "Back lobby");
    const auto edition = edition_of(net, other->node(), program, net.id());
    repo.rename_program(row, "Lobby");
    REQUIRE(send_from(net, other->node(), edition).empty());
    other->node().set_paused(false);
    other->node().library(net.uid())->sync_now();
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
