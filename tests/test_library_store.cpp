// One library's sync folder as everything off its own thread reads it
// (library_store.hpp): a view made once, read again on a worker of its own,
// what another computer sent put there in turn and told once the view holds
// it, and what cannot be read said, never taken for nothing there.
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <seventhslide/link/library_store.hpp>
#include <seventhslide/link/off_thread.hpp>
#include <seventhslide/sync/member_list.hpp>
#include <seventhslide/sync/shared_log.hpp>
#include <seventhslide/sync/sync_store.hpp>

#include "fault_store.hpp"
#include "link_test_helpers.hpp"
#include "store_file_helpers.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"

#include <QCoreApplication>
#include <QObject>
#include <QPointer>
#include <QThreadPool>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using Catch::Matchers::ContainsSubstring;
using seventhslide::link::LibraryStore;
using namespace seventhslide::test::link_fixture;
using seventhslide::test::FaultPlan;
using seventhslide::test::FaultStore;
using seventhslide::test::StoreOp;
using seventhslide::test::wait_until;

namespace {

/// A library's sync folder, founded, with files of every kind, read through
/// a store that fails as its plan says.
struct Folder {
    seventhslide::test::QtBootstrap qt;
    seventhslide::test::TempDir dir;
    std::shared_ptr<FaultPlan> faults{std::make_shared<FaultPlan>()};
    std::shared_ptr<FaultStore> store{std::make_shared<FaultStore>(dir.path / "sync", faults)};
    Identity me{"church", "Church PC", SigningKey::generate()};
    std::string uid{"0123456789abcdef0123456789abcdef"};

    Folder()
    {
        MemberLog(*store, me, uid).found(k_passphrase, k_quick);
        store->write(Numbered::Changes, "church", 1, "one");
        store->write(Numbered::Changes, "church", 2, "two");
        store->write(Numbered::Changes, "laptop", 1, "laptop's");
        store->drop_changes_through("laptop", 1);
        store->write(Numbered::Log, "church", 1, "said");
        store->write_snapshot({"church", 2}, "index");
    }
    Folder(const Folder&) = delete;
    Folder& operator=(const Folder&) = delete;
    /// A held call let go first: the store waits for its worker.
    ~Folder() { faults->clear(); }
};

/// ``files`` read again, and waited for: whether it was.
bool refreshed(LibraryStore& files)
{
    bool done = false;
    QObject context;
    files.refresh(&context, [&] { done = true; });
    return wait_until([&] { return done; });
}

/// Reset ``files`` while another thread lets the calls ``faults`` holds go:
/// the store waits for its worker, which a held call keeps.
void reset_while_letting_go(std::unique_ptr<LibraryStore>& files, FaultPlan& faults)
{
    std::atomic<bool> going = false;
    std::thread let_go([&] {
        while (!going.load()) {
            std::this_thread::yield();
        }
        faults.let_all();
    });
    going.store(true);
    files.reset();
    let_go.join();
}

}  // namespace

TEST_CASE("A library's store reads its folder as it is made, and its view says what is there", "[librarystore]")
{
    Folder folder;
    const LibraryStore files(folder.uid, folder.store);
    const auto view = files.view();
    REQUIRE(view->members.now() != nullptr);
    CHECK(view->members.now()->founded());
    CHECK(view->members.unreadable().empty());
    CHECK(view->members_now().find("church") != nullptr);
    CHECK(view->unlisted.empty());
    CHECK(*view->changes.at("church") == std::vector<std::int64_t>{1, 2});
    // Let go of here, and listed for that.
    CHECK(view->changes.at("laptop")->empty());
    CHECK(view->dropped.at("laptop") == 1);
    CHECK_FALSE(view->dropped.contains("church"));
    CHECK(*view->log.at("church") == std::vector<std::int64_t>{1});
    // What its files say of themselves is not read yet.
    CHECK_FALSE(view->labeled);
    CHECK(view->snapshots.empty());
    CHECK(view->admin_keys.size() == 1);
    CHECK(view->change_files() == 2);
    CHECK_FALSE(files.busy());
}

TEST_CASE("Once read again, a library's view says how many files of each computer its snapshots hold, and whether a "
          "change file is damaged, which it leaves",
          "[librarystore]")
{
    Computer church{"church", "Church PC"};
    (void)put_online(church);
    church.snapshot();
    church.db.exec("UPDATE songs SET key = 'A' WHERE title = 'Amazing Grace'");
    REQUIRE(church.sync().files_sent == 1);
    const auto sequences = church.store.sequences(Numbered::Changes, "church");
    REQUIRE(sequences.back() == 2);
    const bool damaged = GENERATE(false, true);
    if (damaged) {
        seventhslide::test::write_file_bytes(church.root.path / "sync" / "changes" / "church" / "0000000002.json",
                                             "no change file");
    }
    LibraryStore files(church.uid, church.shared_store);
    CHECK_FALSE(files.view()->labeled);
    REQUIRE(refreshed(files));
    const auto view = files.view();
    CHECK(view->labeled);
    REQUIRE(view->snapshots.size() == 1);
    CHECK(view->snapshots.front().name == church.store.snapshots().front());
    CHECK(view->snapshots.front().files == seventhslide::sync::FileCounts{{"church", 1}});
    CHECK(view->in_snapshots == seventhslide::sync::FileCounts{{"church", 1}});
    CHECK(view->damaged == damaged);
    CHECK(church.store.sequences(Numbered::Changes, "church") == sequences);
}

TEST_CASE("A library's store reads its folder again on its worker alone, and says when its view holds a write",
          "[librarystore]")
{
    Folder folder;
    LibraryStore files(folder.uid, folder.store);
    // Made on this thread: the one read here.
    REQUIRE(folder.faults->on_window_thread(StoreOp::Machines) > 0);

    folder.store->write(Numbered::Changes, "church", 3, "three");
    MemberLog(*folder.store, folder.me, folder.uid).rename("Church office");
    // What this thread listed, for the store and for the writes: no more once
    // the store reads again.
    const int here = folder.faults->on_window_thread(StoreOp::Machines);
    const int numbers_here = folder.faults->on_window_thread(StoreOp::Sequences);
    bool done = false;
    QObject context;
    files.refresh(&context, [&] { done = true; });
    CHECK(files.busy());
    REQUIRE(wait_until([&] { return done; }));
    const auto view = files.view();
    CHECK(*view->changes.at("church") == std::vector<std::int64_t>{1, 2, 3});
    CHECK(view->members_now().find("church")->name == "Church office");
    CHECK_FALSE(files.busy());
    CHECK(folder.faults->on_window_thread(StoreOp::Machines) == here);
    CHECK(folder.faults->on_window_thread(StoreOp::Sequences) == numbers_here);
}

TEST_CASE("A read held on a library's worker holds up neither its view nor the thread that asks", "[librarystore]")
{
    Folder folder;
    LibraryStore files(folder.uid, folder.store);
    const auto before = files.view();
    const auto rule = folder.faults->add({.ops = {StoreOp::Machines}, .under = "changes/", .times = 1, .fault = seventhslide::test::Fault::Held});
    files.refresh();
    REQUIRE(wait_until([&] { return folder.faults->held() > 0; }));
    // Held there, it is the view read before that is read here.
    CHECK(files.busy());
    CHECK(files.view() == before);
    folder.faults->let_all();
    REQUIRE(wait_until([&] { return !files.busy(); }));
    CHECK(files.view() != before);
    CHECK(folder.faults->passed(rule) == 0);
}

TEST_CASE("Reads asked while one waits to begin are one read", "[librarystore]")
{
    Folder folder;
    LibraryStore files(folder.uid, folder.store);
    const int calls = folder.faults->calls(StoreOp::Machines, "members/");
    // The first is held once begun; the rest wait behind it.
    folder.faults->add(
        {.ops = {StoreOp::Machines}, .under = "members/", .times = 1, .fault = seventhslide::test::Fault::Held});
    QObject context;
    int told = 0;
    files.refresh(&context, [&] { ++told; });
    REQUIRE(wait_until([&] { return folder.faults->held() > 0; }));
    for (int i = 0; i < 5; ++i) {
        files.refresh(&context, [&] { ++told; });
    }
    folder.faults->let_all();
    REQUIRE(wait_until([&] { return told == 6; }));
    CHECK_FALSE(files.busy());
    CHECK(folder.faults->calls(StoreOp::Machines, "members/") == calls + 2);
}

TEST_CASE("What waits for a read is not told once what it was asked for is gone", "[librarystore]")
{
    Folder folder;
    LibraryStore files(folder.uid, folder.store);
    bool told = false;
    {
        QObject gone;
        files.refresh(&gone, [&] { told = true; });
    }
    REQUIRE(wait_until([&] { return !files.busy(); }));
    CHECK_FALSE(told);
}

TEST_CASE("A member list that cannot be read is said as such, and the rest of the folder is listed", "[librarystore]")
{
    Folder folder;
    LibraryStore files(folder.uid, folder.store);
    auto unlistable = seventhslide::test::unlistable(*folder.faults, "members/");
    folder.store->inner().write(Numbered::Changes, "church", 3, "three");
    REQUIRE(refreshed(files));
    auto view = files.view();
    CHECK(view->members.now() == nullptr);
    CHECK_THAT(view->members.unreadable(), ContainsSubstring((folder.dir.path / "sync" / "members").string()));
    CHECK_THROWS_AS(view->members_now(), seventhslide::sync::StoreUnreadable);
    // Shown as last known.
    CHECK(view->members.known().founded());
    CHECK(view->unlisted.empty());
    CHECK(*view->changes.at("church") == std::vector<std::int64_t>{1, 2, 3});

    unlistable.end();
    REQUIRE(refreshed(files));
    view = files.view();
    CHECK(view->members.now() != nullptr);
    CHECK(view->members.unreadable().empty());
}

TEST_CASE("A folder that will not list is said as such, and the member list is read", "[librarystore]")
{
    Folder folder;
    LibraryStore files(folder.uid, folder.store);
    auto unlistable = seventhslide::test::unlistable(*folder.faults, "changes/");
    REQUIRE(refreshed(files));
    auto view = files.view();
    CHECK_THAT(view->unlisted, ContainsSubstring((folder.dir.path / "sync" / "changes").string()));
    CHECK_THROWS_AS(view->change_files(), seventhslide::sync::StoreUnreadable);
    // As listed last.
    CHECK(*view->changes.at("church") == std::vector<std::int64_t>{1, 2});
    CHECK(view->members.now() != nullptr);

    unlistable.end();
    REQUIRE(refreshed(files));
    CHECK(files.view()->unlisted.empty());
    CHECK(files.view()->change_files() == 2);
}

TEST_CASE("A fault reading a library's folder is said, and ends nothing", "[librarystore]")
{
    Folder folder;
    LibraryStore files(folder.uid, folder.store);
    LoggedWarnings warnings;
    folder.faults->add({.ops = {StoreOp::Snapshots},
                        .times = 1,
                        .before = [](StoreOp, const std::string&) { throw std::logic_error("a fault in the code"); }});
    REQUIRE(refreshed(files));
    const auto view = files.view();
    CHECK(view->unlisted == "a fault in the code");
    CHECK(view->members.now() != nullptr);
    CHECK(warnings.count({"could not be read", "a fault in the code"}) == 1);
    REQUIRE(refreshed(files));
    CHECK(files.view()->unlisted.empty());
}

TEST_CASE("A fault reading a library's member list is said as a list that cannot be read", "[librarystore]")
{
    Folder folder;
    LibraryStore files(folder.uid, folder.store);
    LoggedWarnings warnings;
    folder.faults->add({.ops = {StoreOp::Machines},
                        .under = "members/",
                        .times = 1,
                        .before = [](StoreOp, const std::string&) { throw std::logic_error("a fault in the code"); }});
    REQUIRE(refreshed(files));
    const auto view = files.view();
    CHECK(view->members.now() == nullptr);
    CHECK(view->members.unreadable() == "a fault in the code");
    // Shown as last known; the rest of the folder listed.
    CHECK(view->members.known().founded());
    CHECK(view->unlisted.empty());
    CHECK(view->change_files() == 2);
    CHECK(warnings.count({"could not be read", "a fault in the code"}) == 1);
    REQUIRE(refreshed(files));
    CHECK(files.view()->members.now() != nullptr);
}

TEST_CASE("Work off the window's thread that throws is said, and the process goes on", "[librarystore]")
{
    seventhslide::test::QtBootstrap qt;
    LoggedWarnings warnings;
    QThreadPool pool;
    // One at a time: the second is done once the first is.
    pool.setMaxThreadCount(1);
    QObject context;
    bool told = false;
    seventhslide::link::run_off_thread(
        &context, pool, []() -> int { throw std::runtime_error("a fault in the work"); }, [&](int) { told = true; });
    bool after = false;
    seventhslide::link::run_off_thread(&context, pool, [] { return 1; }, [&](int) { after = true; });
    REQUIRE(wait_until([&] { return after; }));
    CHECK_FALSE(told);
    CHECK(warnings.count({"failed", "a fault in the work"}) == 1);
}

TEST_CASE("A library's store let go of while a read is held tells nothing of it", "[librarystore]")
{
    Folder folder;
    auto files = std::make_unique<LibraryStore>(folder.uid, folder.store);
    folder.faults->add({.ops = {StoreOp::Machines}, .under = "changes/", .times = 1, .fault = seventhslide::test::Fault::Held});
    QObject context;
    bool told = false;
    files->refresh(&context, [&] { told = true; });
    REQUIRE(wait_until([&] { return folder.faults->held() > 0; }));
    reset_while_letting_go(files, *folder.faults);
    CHECK(folder.faults->done(StoreOp::Machines) == folder.faults->calls(StoreOp::Machines));
    // Its reply had nowhere to go.
    QCoreApplication::processEvents();
    CHECK_FALSE(told);
}

TEST_CASE("What a connection stores is in the library's view before the computer hears of it", "[librarystore][link]")
{
    // Outlives the link that reads through it.
    std::unique_ptr<LibraryStore> files;
    Computer church{"church", "Church PC"};
    Computer laptop{"laptop", "Laptop"};
    const auto founded = put_online(church);
    files = std::make_unique<LibraryStore>(church.uid, church.shared_store);
    church.share(church.uid, nullptr, files.get());
    // Each time the church hears something was stored: whether the laptop's
    // join entry was on the disk then, and whether its view had it. That
    // entry is the first thing it stores: once it is there, every store
    // after it is told with the view holding it.
    std::vector<std::pair<bool, bool>> heard;
    QObject::connect(&church.link, &Link::store_changed, [&](const std::string&) {
        const auto on_disk = entry_machines(church.store.inner());
        const auto& list = files->view()->members;
        heard.emplace_back(std::ranges::find(on_disk, machine_of("laptop")) != on_disk.end(),
                           seventhslide::sync::own_invite(*list.now(), machine_of("laptop")).has_value());
    });
    join_library(laptop, church, founded);
    REQUIRE(settle({&church, &laptop}));
    REQUIRE(church.list().find(machine_of("laptop")) != nullptr);
    REQUIRE(std::ranges::any_of(heard, [](const auto& h) { return h.first; }));
    for (const auto& [written, in_view] : heard) {
        CHECK((!written || in_view));
    }
    CHECK(files->view()->members_now().find(machine_of("laptop")) != nullptr);
}

TEST_CASE("What is put is in the view before it is told, in the order put", "[librarystore]")
{
    using seventhslide::link::Put;
    using seventhslide::link::Taken;
    Folder folder;
    LibraryStore files(folder.uid, folder.store);
    // The first held once begun: the others are asked meanwhile.
    folder.faults->add(
        {.ops = {StoreOp::Write}, .under = "changes/", .times = 1, .fault = seventhslide::test::Fault::Held});
    QObject context;
    std::vector<std::int64_t> told;
    std::vector<bool> in_view;
    const auto put_change = [&](std::int64_t n) {
        files.put(
            [n](seventhslide::sync::SyncStore& store) {
                store.write(Numbered::Changes, "church", n, "change");
                return Taken{};
            },
            &context,
            [&, n](const Taken& taken) {
                CHECK(taken.put == Put::Stored);
                told.push_back(n);
                const auto& here = *files.view()->changes.at("church");
                in_view.push_back(std::ranges::find(here, n) != here.end());
            });
    };
    put_change(3);
    REQUIRE(wait_until([&] { return folder.faults->held() > 0; }));
    put_change(4);
    put_change(5);
    CHECK(files.busy());
    folder.faults->let_all();
    REQUIRE(wait_until([&] { return told.size() == 3; }));
    CHECK(told == std::vector<std::int64_t>{3, 4, 5});
    CHECK(in_view == std::vector<bool>{true, true, true});
    REQUIRE(wait_until([&] { return !files.busy(); }));
}

TEST_CASE("Shared log entries that wait are put together, each told of itself, and in turn with all else that is put",
          "[librarystore]")
{
    using seventhslide::link::Put;
    using seventhslide::link::Taken;
    Folder folder;
    FolderStore written(folder.dir.path / "written");
    seventhslide::sync::LogBook book(written, folder.me, folder.uid);
    LibraryStore files(folder.uid, folder.store);
    QObject context;
    std::vector<std::pair<std::string, Put>> told;
    const auto put_change = [&](std::int64_t n) {
        files.put(
            [n](seventhslide::sync::SyncStore& store) {
                store.write(Numbered::Changes, "church", n, "change");
                return Taken{};
            },
            &context, [&, n](const Taken& taken) { told.emplace_back("change " + std::to_string(n), taken.put); });
    };
    const auto put_log = [&](std::int64_t n, std::string text) {
        auto by = std::make_shared<seventhslide::sync::MemberList>();
        files.put_log({"church", n, std::make_shared<const std::string>(std::move(text)), by,
                       [&, n, by](const Taken& taken) {
                           CHECK(by->now() != nullptr);
                           const auto& here = *files.view()->log.at("church");
                           CHECK((std::ranges::find(here, n) != here.end()) == taken.kept());
                           told.emplace_back("log " + std::to_string(n), taken.put);
                       }},
                      &context);
    };
    for (int i = 0; i < 6; ++i) {
        book.post_message("Service at ten");
    }
    const auto text = [&](std::int64_t n) { return written.read(Numbered::Log, "church", n); };
    folder.faults->add({.ops = {StoreOp::Write}, .under = "log/church/5", .fault = seventhslide::test::Fault::WriteFails});
    // Held once begun: what follows is asked meanwhile.
    folder.faults->add(
        {.ops = {StoreOp::Write}, .under = "changes/", .times = 1, .fault = seventhslide::test::Fault::Held});
    put_change(3);
    REQUIRE(wait_until([&] { return folder.faults->held() > 0; }));
    put_log(1, text(1));
    put_log(2, text(3));
    put_log(4, text(4));
    put_log(5, text(5));
    put_change(4);
    put_log(6, text(6));
    folder.faults->let_all();
    REQUIRE(wait_until([&] { return !files.busy(); }));
    CHECK(told
          == std::vector<std::pair<std::string, Put>>{{"change 3", Put::Stored},
                                                      {"log 1", Put::Had},
                                                      {"log 2", Put::Bad},
                                                      {"log 4", Put::Stored},
                                                      {"log 5", Put::Ours},
                                                      {"change 4", Put::Stored},
                                                      {"log 6", Put::Stored}});
    // Entry 2 is another's text, and is not written.
    CHECK(folder.faults->log_writes() == std::vector<std::size_t>{3, 1});
}

TEST_CASE("A put that throws is this computer's trouble, said as such", "[librarystore]")
{
    using seventhslide::link::Put;
    using seventhslide::link::Taken;
    Folder folder;
    LibraryStore files(folder.uid, folder.store);
    QObject context;
    std::optional<Taken> told;
    files.put([](seventhslide::sync::SyncStore&) -> Taken { throw std::runtime_error("a fault in the code"); },
              &context, [&](const Taken& taken) { told = taken; });
    REQUIRE(wait_until([&] { return told.has_value(); }));
    CHECK(told->put == Put::Ours);
    CHECK(told->why == "a fault in the code");
    REQUIRE(wait_until([&] { return !files.busy(); }));
}

TEST_CASE("A put is told though its library's store is let go of before the view holds it", "[librarystore]")
{
    using seventhslide::link::Taken;
    Folder folder;
    auto files = std::make_unique<LibraryStore>(folder.uid, folder.store);
    QObject context;
    bool told = false;
    // The read after the put is held: the store goes while it waits.
    folder.faults->add({.ops = {StoreOp::Machines}, .under = "members/", .fault = seventhslide::test::Fault::Held});
    files->put(
        [](seventhslide::sync::SyncStore& store) {
            store.write(Numbered::Changes, "church", 3, "three");
            return Taken{};
        },
        &context, [&](const Taken&) { told = true; });
    REQUIRE(wait_until([&] { return folder.faults->held() > 0; }));
    reset_while_letting_go(files, *folder.faults);
    CHECK(wait_until([&] { return told; }));
}

TEST_CASE("An entry put for a connection closed meanwhile is told all the same", "[librarystore][link]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    int heard = 0;
    QObject::connect(&church.link, &Link::store_changed, [&](const std::string&) { ++heard; });
    // The laptop's join entry, which the church writes as it comes.
    const int holding = church.faults->add(
        {.ops = {StoreOp::Write},
         .under = "members/" + machine_of("laptop") + "/",
         .fault = seventhslide::test::Fault::Held});
    Computer laptop{"laptop", "Laptop"};
    join_library(laptop, church, founded);
    REQUIRE(wait_until([&] { return church.faults->held() > 0; }));
    CHECK(church.link.busy());
    REQUIRE(church.link.peers().size() == 1);
    const QPointer peer = church.link.peers().front();
    peer->close("the laptop was switched off");
    REQUIRE(wait_until([&] { return peer.isNull(); }));
    const int before = heard;
    church.faults->remove(holding);
    church.faults->let_all();
    REQUIRE(wait_until([&] { return heard > before; }));
    CHECK(church.list().find(machine_of("laptop")) != nullptr);
    REQUIRE(wait_until([&] { return !church.link.busy(); }));
}

TEST_CASE("An entry being put as this computer pauses stays fetched by none other, and is told once put",
          "[librarystore][link]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    int heard = 0;
    QObject::connect(&church.link, &Link::store_changed, [&](const std::string&) { ++heard; });
    const int holding = church.faults->add(
        {.ops = {StoreOp::Write},
         .under = "members/" + machine_of("laptop") + "/",
         .fault = seventhslide::test::Fault::Held});
    Computer laptop{"laptop", "Laptop"};
    join_library(laptop, church, founded);
    REQUIRE(wait_until([&] { return church.faults->held() > 0; }));
    church.link.set_paused(true);
    // Let go of by the connection, it is still in hand: no other asks for it.
    const auto join = "member/" + entry_digest(laptop.store, machine_of("laptop"), 1);
    CHECK(church.link.shared().fetches.claimed(church.uid, join));
    const int before = heard;
    church.faults->remove(holding);
    church.faults->let_all();
    REQUIRE(wait_until([&] { return heard > before; }));
    CHECK(church.list().find(machine_of("laptop")) != nullptr);
    REQUIRE(wait_until([&] { return !church.link.busy(); }));
    CHECK_FALSE(church.link.shared().fetches.claimed(church.uid, join));
}

TEST_CASE("Once a library is shared, what moves between two computers touches its folder off the window's thread alone",
          "[librarystore][link]")
{
    Computer church{"church", "Church PC"};
    const auto founded = put_online(church);
    Computer laptop{"laptop", "Laptop"};
    join_library(laptop, church, founded);
    REQUIRE(settle({&church, &laptop}));
    REQUIRE(laptop.list().find(machine_of("laptop")) != nullptr);
    // A change file of the church's, written before the count.
    church.db.exec("UPDATE songs SET key = 'D' WHERE title = 'Amazing Grace'");
    REQUIRE(church.run_pass(200).files_sent == 1);
    const auto changes = [](Computer& c) { return c.store.inner().sequences(Numbered::Changes, "church"); };
    const auto laptop_had = changes(laptop);
    const auto church_before = church.faults->calls_made().size();
    const auto laptop_before = laptop.faults->calls_made().size();
    // And an entry of the church's, written past the plan: what the link
    // does with both is all the plan sees.
    const auto entries = [](Computer& c, const std::string& machine) {
        return entry_numbers(c.store.inner(), machine).size();
    };
    const auto had = entries(laptop, "church");
    MemberLog(church.store.inner(), church.me, church.uid).rename("Church office");
    church.changed();
    REQUIRE(wait_until([&] { return entries(laptop, "church") > had && changes(laptop) == changes(church); }));
    CHECK(changes(laptop).size() > laptop_had.size());
    REQUIRE(settle({&church, &laptop}));
    for (auto* c : {&church, &laptop}) {
        const auto calls = c->faults->calls_made();
        const auto from = c == &church ? church_before : laptop_before;
        for (auto i = from; i < calls.size(); ++i) {
            INFO(c->me.machine << ": " << seventhslide::test::op_name(calls[i].op) << " " << calls[i].path);
            CHECK_FALSE(calls[i].window_thread);
        }
    }
}
