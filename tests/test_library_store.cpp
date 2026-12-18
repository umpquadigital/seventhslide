// One library's sync folder as everything off its own thread reads it
// (library_store.hpp): a view made once, read again on a worker of its own,
// and what cannot be read said, never taken for nothing there.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <seventhslide/link/library_store.hpp>
#include <seventhslide/link/off_thread.hpp>
#include <seventhslide/sync/member_list.hpp>
#include <seventhslide/sync/sync_store.hpp>

#include "fault_store.hpp"
#include "link_test_helpers.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"

#include <QCoreApplication>
#include <QObject>
#include <QThreadPool>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using Catch::Matchers::ContainsSubstring;
using seventhslide::link::LibraryStore;
using namespace seventhslide::test::link_fixture;
using seventhslide::test::FaultPlan;
using seventhslide::test::FaultRule;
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
    CHECK(view->snapshots == std::vector<seventhslide::sync::SnapshotName>{{"church", 2}});
    CHECK(view->admin_keys.size() == 1);
    CHECK(view->change_files() == 2);
    CHECK_FALSE(files.busy());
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
    const auto rule = folder.faults->add({.ops = {StoreOp::Machines}, .under = "changes/", .fault = seventhslide::test::Fault::Held});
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
    folder.faults->add({.ops = {StoreOp::Machines}, .under = "changes/", .fault = seventhslide::test::Fault::Held});
    QObject context;
    bool told = false;
    files->refresh(&context, [&] { told = true; });
    REQUIRE(wait_until([&] { return folder.faults->held() > 0; }));
    std::atomic<bool> going = false;
    std::thread let_go([&] {
        while (!going.load()) {
            std::this_thread::yield();
        }
        folder.faults->let_all();
    });
    going.store(true);
    files.reset();
    let_go.join();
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
        const auto on_disk = church.store.inner().machines(Numbered::Members);
        heard.emplace_back(std::ranges::find(on_disk, "laptop") != on_disk.end(),
                           files->view()->members.entries().contains("laptop"));
    });
    const auto code = church.members().invite(Role::Editor, k_expires, founded.admin);
    join_through(laptop, church.uid, code, church.key(), church.port());
    REQUIRE(settle({&church, &laptop}));
    REQUIRE(church.list().find("laptop") != nullptr);
    REQUIRE(std::ranges::any_of(heard, [](const auto& h) { return h.first; }));
    for (const auto& [written, in_view] : heard) {
        CHECK((!written || in_view));
    }
    CHECK(files->view()->members_now().find("laptop") != nullptr);
}
