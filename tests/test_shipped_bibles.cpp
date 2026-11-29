// The Bibles SeventhSlide ships, and a library's copy of them.

#include <catch2/catch_test_macros.hpp>

#include "facade_all.hpp"
#include "fixture_files.hpp"
#include "library_controller.hpp"
#include "shipped_bibles.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"

#include <seventhslide/db/bible_repository.hpp>
#include <seventhslide/db/database.hpp>
#include <seventhslide/db/schema.hpp>

#include <QElapsedTimer>
#include <QString>
#include <QTest>
#include <QScopeGuard>
#include <QTimer>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <future>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using seventhslide::app::ILibrarySwitcher;
using seventhslide::app::read_shipped_bibles;
using seventhslide::app::SessionFacade;
using seventhslide::app::shipped_bible_abbreviations;
using seventhslide::app::ShippedBiblesTake;
using seventhslide::app::take_shipped_bibles_into;
using seventhslide::db::BibleRepository;
using seventhslide::db::Database;
using seventhslide::test::wait_until;

namespace {

/// third_party/bibles in the source tree: what the program is built with.
[[nodiscard]] QString source_bibles_dir()
{
    const auto dir = seventhslide::test::fixtures_dir("..") / "third_party" / "bibles";
    return QString::fromStdString(dir.string());
}

/// A folder of two shipped Bibles: "Test OSIS" as TST and "MS" as MS.
struct ShippedFixtures {
    seventhslide::test::TempDir tmp;

    ShippedFixtures()
    {
        const auto bibles = seventhslide::test::fixtures_dir("bibles");
        std::filesystem::copy_file(bibles / "osis_sample.xml", tmp.path / "TST.xml");
        std::filesystem::copy_file(bibles / "osis_milestones.xml", tmp.path / "MS.xml");
    }

    [[nodiscard]] QString dir() const { return QString::fromStdString(tmp.path.string()); }
};

/// The library's write lock, held from a thread of its own (a connection is
/// its thread's) as a sync holds it while it applies a change, until
/// ``release`` or the time ``release_after`` sets. ``write`` runs in it
/// first. Taking it throws what its thread could not do.
class WriteLock {
public:
    explicit WriteLock(std::filesystem::path library, std::function<void(Database&)> write = {})
    {
        std::promise<void> held;
        auto holding = held.get_future();
        thread_ = std::thread([this, library = std::move(library), write = std::move(write),
                               held = std::move(held)]() mutable {
            try {
                auto db = Database::open_file(library);
                seventhslide::db::Transaction tx(db);
                if (write) {
                    write(db);
                }
                held.set_value();
                std::unique_lock lock(mutex_);
                while (!released_) {
                    if (release_at_) {
                        released_cv_.wait_until(lock, *release_at_);
                        released_ = released_ || std::chrono::steady_clock::now() >= *release_at_;
                    } else {
                        released_cv_.wait(lock);
                    }
                }
                tx.commit();
            } catch (...) {
                held.set_exception(std::current_exception());
            }
        });
        try {
            holding.get();
        } catch (...) {
            thread_.join();
            throw;
        }
    }

    WriteLock(const WriteLock&) = delete;
    WriteLock& operator=(const WriteLock&) = delete;
    WriteLock(WriteLock&&) = delete;
    WriteLock& operator=(WriteLock&&) = delete;

    ~WriteLock()
    {
        release();
        thread_.join();
    }

    void release()
    {
        {
            const std::lock_guard lock(mutex_);
            released_ = true;
        }
        released_cv_.notify_all();
    }

    /// Let go by itself after ``ms``, from now: for while the window's
    /// thread is busy with something that waits for it.
    void release_after(std::chrono::milliseconds ms)
    {
        {
            const std::lock_guard lock(mutex_);
            release_at_ = std::chrono::steady_clock::now() + ms;
        }
        released_cv_.notify_all();
    }

private:
    std::mutex mutex_;
    std::condition_variable released_cv_;
    bool released_ = false;
    std::optional<std::chrono::steady_clock::time_point> release_at_;
    std::thread thread_;
};

/// A library's database at ``path``, made, as the app makes one.
void make_library(const std::filesystem::path& path)
{
    auto db = Database::open_file(path);
    (void)seventhslide::db::ensure_schema(db);
}

/// What the library at ``path`` holds: its Bibles, and whether it has had
/// its copy of the shipped ones. Read through a connection of its own.
struct Held {
    std::vector<seventhslide::model::Bible> bibles;
    bool taken = false;
};

[[nodiscard]] Held held_in(const std::filesystem::path& path)
{
    auto db = Database::open_file(path);
    BibleRepository repo(db);
    return {.bibles = repo.list_all(), .taken = repo.bundled_taken()};
}

[[nodiscard]] seventhslide::model::BibleVerse our_verse()
{
    seventhslide::model::BibleVerse verse;
    verse.book = "Genesis";
    verse.chapter = 1;
    verse.verse_num = 1;
    verse.text = "Our own.";
    return verse;
}

[[nodiscard]] const seventhslide::model::Bible* named(const std::vector<seventhslide::model::Bible>& all,
                                                     std::string_view name)
{
    const auto it = std::ranges::find(all, name, &seventhslide::model::Bible::name);
    return it == all.end() ? nullptr : &*it;
}

}  // namespace

TEST_CASE("Every shipped Bible reads in full, named for its abbreviation", "[bible][app]")
{
    const auto dir = source_bibles_dir();
    CHECK(shipped_bible_abbreviations(dir) == std::vector<std::string>{"ASV", "BSB", "KJV"});
    const auto bibles = read_shipped_bibles(dir);
    REQUIRE(bibles.size() == 3);
    const std::vector<std::pair<std::string, std::string>> names{
        {"ASV", "American Standard Version"},
        {"BSB", "Berean Standard Bible"},
        {"KJV", "King James Version"},
    };
    for (std::size_t i = 0; i < bibles.size(); ++i) {
        const auto& shipped = bibles[i];
        INFO(shipped.abbreviation);
        CHECK(shipped.abbreviation == names[i].first);
        CHECK(shipped.bible.name == names[i].second);
        CHECK_FALSE(shipped.bible.copyright.empty());
        std::set<std::string> books;
        for (const auto& verse : shipped.bible.verses) {
            books.insert(verse.book);
        }
        CHECK(books.size() == 66);
        // The BSB leaves out the verses most modern translations do (Matthew
        // 17:21 and the like).
        CHECK(shipped.bible.verses.size() >= 31080);
        const auto john = std::ranges::find_if(shipped.bible.verses, [](const auto& verse) {
            return verse.book == "John" && verse.chapter == 3 && verse.verse_num == 16;
        });
        REQUIRE(john != shipped.bible.verses.end());
        CHECK(john->text.starts_with("For God so loved the world"));
    }
}

TEST_CASE("A library takes a copy of the shipped Bibles once, and its own stay", "[bible][app]")
{
    seventhslide::test::ensure_qt_application();
    const ShippedFixtures shipped;
    const seventhslide::test::TempDir tmp;
    SessionFacade facade;
    REQUIRE(facade.open_database(tmp.path / "library.db"));
    BibleRepository bibles(*facade.open_library().database());
    // This program ships none: the library opened takes nothing, and has not
    // had its copy.
    QTest::qWait(50);
    CHECK(bibles.list_all().empty());
    CHECK_FALSE(bibles.bundled_taken());

    // The library's own Bible of a shipped name is not touched.
    const auto own = bibles.import_bible("MS", "", {our_verse()});

    auto& library = *facade.library();
    library.set_shipped_bibles_dir(shipped.dir());
    library.take_shipped_bibles();
    REQUIRE(wait_until([&] { return bibles.bundled_taken(); }));
    const auto all = bibles.list_all();
    REQUIRE(all.size() == 2);
    const auto* ms = named(all, "MS");
    REQUIRE(ms != nullptr);
    CHECK(ms->id == own);
    CHECK(bibles.get_chapter(own, "Genesis", 1).size() == 1);
    const auto* taken = named(all, "Test OSIS");
    REQUIRE(taken != nullptr);
    CHECK(taken->abbreviation == "TST");
    CHECK(taken->copyright == "Public Domain");
    // The lists follow, once the window's thread hears of it.
    CHECK(wait_until([&library] { return library.bibles()->rowCount() == 2; }));

    // Removed, it stays removed: once this copy is over, the next is asked for.
    REQUIRE(wait_until([&library] { return !library.taking_bibles(); }));
    REQUIRE(taken->id);
    REQUIRE(bibles.remove(*taken->id));
    library.take_shipped_bibles();
    QTest::qWait(100);
    CHECK(bibles.list_all().size() == 1);
}

TEST_CASE("A library only viewed here, or joined here, takes none of the shipped Bibles",
          "[bible][app]")
{
    seventhslide::test::ensure_qt_application();
    const ShippedFixtures shipped;
    const seventhslide::test::TempDir tmp;
    SessionFacade facade;
    REQUIRE(facade.open_database(tmp.path / "library.db"));
    BibleRepository bibles(*facade.open_library().database());
    auto& library = *facade.library();
    library.set_shipped_bibles_dir(shipped.dir());

    SECTION("viewed")
    {
        library.set_may_write([] { return false; });
    }
    SECTION("joined")
    {
        library.set_may_take_shipped([] { return false; });
    }
    library.take_shipped_bibles();
    QTest::qWait(200);
    CHECK(bibles.list_all().empty());
    CHECK_FALSE(bibles.bundled_taken());
}

TEST_CASE("Shipped Bibles read for a library that has gone are not put in the next",
          "[bible][app]")
{
    seventhslide::test::ensure_qt_application();
    const ShippedFixtures shipped;
    const seventhslide::test::TempDir tmp;
    SessionFacade facade;
    REQUIRE(facade.open_database(tmp.path / "first.db"));
    auto& library = *facade.library();
    library.set_shipped_bibles_dir(shipped.dir());
    library.take_shipped_bibles();
    // Another library opens before the read is back. It takes its own copy
    // once its open settles, and only one.
    REQUIRE(facade.open_database(tmp.path / "second.db"));
    BibleRepository bibles(*facade.open_library().database());
    REQUIRE(wait_until([&] { return bibles.bundled_taken(); }));
    QTest::qWait(100);
    CHECK(bibles.list_all().size() == 2);
    // The first took its own copy while it was open, or some of it, or none;
    // it is noted as having had it only if it has all of it.
    const auto first = held_in(tmp.path / "first.db");
    CHECK(first.taken == (first.bibles.size() == 2));
}

TEST_CASE("The shipped Bibles are copied in while the window's thread runs", "[bible][app]")
{
    seventhslide::test::ensure_qt_application();
    const ShippedFixtures shipped;
    const seventhslide::test::TempDir tmp;
    const auto file = tmp.path / "library.db";
    SessionFacade facade;
    REQUIRE(facade.open_database(file));
    BibleRepository bibles(*facade.open_library().database());
    auto& library = *facade.library();
    library.set_shipped_bibles_dir(shipped.dir());

    // Another writer (a sync applying a change) holds the library. The copy
    // waits for it; the window's thread does not. It is what lets the lock
    // go: had it been copying the Bibles in itself, it would have been
    // waiting on the lock until it gave up, and none would be taken.
    WriteLock lock(file);
    library.take_shipped_bibles();
    REQUIRE(wait_until([&library] { return library.taking_bibles(); }));
    // While the copy waits, the window's thread goes on with what it is sent.
    bool ran = false;
    QTimer::singleShot(0, &facade, [&ran] { ran = true; });
    REQUIRE(wait_until([&ran] { return ran; }));
    CHECK(library.taking_bibles());
    CHECK(bibles.list_all().empty());
    CHECK_FALSE(bibles.bundled_taken());
    lock.release();

    REQUIRE(wait_until([&] { return bibles.bundled_taken(); }));
    CHECK(bibles.list_all().size() == 2);
    CHECK(wait_until([&library] { return library.bibles()->rowCount() == 2; }));
}

TEST_CASE("A library closed while the shipped Bibles wait to go in gets none", "[bible][app]")
{
    seventhslide::test::ensure_qt_application();
    const ShippedFixtures shipped;
    const seventhslide::test::TempDir tmp;
    const auto first = tmp.path / "first.db";
    SessionFacade facade;
    REQUIRE(facade.open_database(first));
    auto& library = *facade.library();
    library.set_shipped_bibles_dir(shipped.dir());
    {
        WriteLock lock(first);
        library.take_shipped_bibles();
        REQUIRE(wait_until([&library] { return library.taking_bibles(); }));
        // It lets itself go: closing writes to the library too.
        lock.release_after(std::chrono::milliseconds(1000));
        static_cast<ILibrarySwitcher&>(facade).close_library();
        CHECK_FALSE(library.taking_bibles());
    }
    const auto old = held_in(first);
    CHECK(old.bibles.empty());
    CHECK_FALSE(old.taken);

    // The next library takes its own.
    REQUIRE(facade.open_database(tmp.path / "second.db"));
    BibleRepository bibles(*facade.open_library().database());
    REQUIRE(wait_until([&] { return bibles.bundled_taken(); }));
    CHECK(bibles.list_all().size() == 2);
}

TEST_CASE("A library that turns view only while the shipped Bibles wait to go in gets none",
          "[bible][app]")
{
    seventhslide::test::ensure_qt_application();
    const ShippedFixtures shipped;
    const seventhslide::test::TempDir tmp;
    const auto file = tmp.path / "library.db";
    SessionFacade facade;
    REQUIRE(facade.open_database(file));
    auto& library = *facade.library();
    library.set_shipped_bibles_dir(shipped.dir());

    WriteLock lock(file);
    library.take_shipped_bibles();
    REQUIRE(wait_until([&library] { return library.taking_bibles(); }));
    SECTION("viewed")
    {
        facade.set_read_only(true);
    }
    SECTION("joined")
    {
        library.set_may_take_shipped([] { return false; });
        library.recheck_taking_bibles();
    }
    // Told, it has let go.
    CHECK_FALSE(library.taking_bibles());
    lock.release();
    const auto held = held_in(file);
    CHECK(held.bibles.empty());
    CHECK_FALSE(held.taken);
}

TEST_CASE("A copy of the shipped Bibles under way is not started again", "[bible][app]")
{
    seventhslide::test::ensure_qt_application();
    const ShippedFixtures shipped;
    const seventhslide::test::TempDir tmp;
    const auto file = tmp.path / "library.db";
    SessionFacade facade;
    REQUIRE(facade.open_database(file));
    BibleRepository bibles(*facade.open_library().database());
    auto& library = *facade.library();
    library.set_shipped_bibles_dir(shipped.dir());
    {
        WriteLock lock(file);
        library.take_shipped_bibles();
        library.take_shipped_bibles();
        REQUIRE(wait_until([&library] { return library.taking_bibles(); }));
        // The one under way is the one stopped: nothing is left to write.
        facade.set_read_only(true);
        CHECK_FALSE(library.taking_bibles());
    }
    // A second would have waited for the first, then gone in.
    QTest::qWait(200);
    CHECK(bibles.list_all().empty());
    CHECK_FALSE(bibles.bundled_taken());
}

TEST_CASE("The app quitting while the shipped Bibles wait to go in lets the library go",
          "[bible][app]")
{
    seventhslide::test::ensure_qt_application();
    const ShippedFixtures shipped;
    const seventhslide::test::TempDir tmp;
    const auto file = tmp.path / "library.db";
    // Gone after the session: it lets itself go, as the window's thread is
    // busy closing the session meanwhile.
    std::optional<WriteLock> lock;
    {
        SessionFacade facade;
        REQUIRE(facade.open_database(file));
        auto& library = *facade.library();
        library.set_shipped_bibles_dir(shipped.dir());
        lock.emplace(file);
        library.take_shipped_bibles();
        REQUIRE(wait_until([&library] { return library.taking_bibles(); }));
        lock->release_after(std::chrono::milliseconds(1000));
    }
    lock.reset();
    const auto held = held_in(file);
    CHECK(held.bibles.empty());
    CHECK_FALSE(held.taken);
}

TEST_CASE("A library held only in memory takes none of the shipped Bibles", "[bible][app]")
{
    seventhslide::test::ensure_qt_application();
    const ShippedFixtures shipped;
    SessionFacade facade;
    REQUIRE(facade.open_memory_database());
    BibleRepository bibles(*facade.open_library().database());
    auto& library = *facade.library();
    library.set_shipped_bibles_dir(shipped.dir());
    // None is begun: the worker has no connection of its own to write it with.
    library.take_shipped_bibles();
    CHECK_FALSE(library.taking_bibles());
    CHECK(bibles.list_all().empty());
    CHECK_FALSE(bibles.bundled_taken());
}

TEST_CASE("Shipped Bibles go in one at a time, each checked as it goes", "[bible][app]")
{
    seventhslide::test::ensure_qt_application();
    const ShippedFixtures shipped;
    const seventhslide::test::TempDir tmp;
    const auto file = tmp.path / "library.db";
    make_library(file);
    const auto bibles = read_shipped_bibles(shipped.dir());
    REQUIRE(bibles.size() == 2);
    REQUIRE(bibles[0].bible.name == "MS");
    REQUIRE(bibles[1].bible.name == "Test OSIS");
    ShippedBiblesTake take;
    int took = 0;

    SECTION("all")
    {
        CHECK(take_shipped_bibles_into(file, bibles, take, [&took] { ++took; }));
        CHECK(took == 2);
        const auto held = held_in(file);
        CHECK(held.bibles.size() == 2);
        CHECK(held.taken);
        // Done, it reads as no longer running.
        CHECK(take.closed());
    }
    SECTION("closed before")
    {
        take.close();
        CHECK_FALSE(take_shipped_bibles_into(file, bibles, take, [&took] { ++took; }));
        CHECK(took == 0);
        const auto held = held_in(file);
        CHECK(held.bibles.empty());
        CHECK_FALSE(held.taken);
    }
    SECTION("closed between them")
    {
        CHECK_FALSE(take_shipped_bibles_into(file, bibles, take, [&] {
            ++took;
            take.close();
        }));
        CHECK(took == 1);
        // The one in stays; the note waits for the rest, at the next open.
        const auto held = held_in(file);
        REQUIRE(held.bibles.size() == 1);
        CHECK(held.bibles.front().name == "MS");
        CHECK_FALSE(held.taken);
    }
    SECTION("the note arrives between them")
    {
        // As a sync brings it, from another computer that had its copy.
        CHECK(take_shipped_bibles_into(file, bibles, take, [&] {
            ++took;
            auto db = Database::open_file(file);
            BibleRepository(db).note_bundled_taken();
        }));
        CHECK(took == 1);
        const auto held = held_in(file);
        CHECK(held.bibles.size() == 1);
        CHECK(held.taken);
    }
    SECTION("a Bible of a shipped name arrives between them")
    {
        CHECK(take_shipped_bibles_into(file, bibles, take, [&] {
            ++took;
            auto db = Database::open_file(file);
            (void)BibleRepository(db).import_bible("test osis", "", {our_verse()});
        }));
        CHECK(took == 1);
        const auto held = held_in(file);
        CHECK(held.bibles.size() == 2);
        CHECK(named(held.bibles, "test osis") != nullptr);
        CHECK(named(held.bibles, "Test OSIS") == nullptr);
        CHECK(held.taken);
    }
    SECTION("none read")
    {
        // Noted all the same: there is nothing to take again.
        CHECK(take_shipped_bibles_into(file, {}, take, [&took] { ++took; }));
        CHECK(took == 0);
        CHECK(held_in(file).taken);
    }
}

TEST_CASE("A copy of the shipped Bibles waiting on another writer stops when told", "[bible][app]")
{
    seventhslide::test::ensure_qt_application();
    const ShippedFixtures shipped;
    const seventhslide::test::TempDir tmp;
    const auto file = tmp.path / "library.db";
    make_library(file);
    const auto bibles = read_shipped_bibles(shipped.dir());
    ShippedBiblesTake take;
    WriteLock lock(file);
    std::atomic<bool> took_all{true};
    {
        // Joined however the test goes.
        const std::jthread worker([&] { took_all = take_shipped_bibles_into(file, bibles, take); });
        const auto stopped = qScopeGuard([&take] { take.close(); });
        REQUIRE(wait_until([&take] { return take.holding(); }));
        QElapsedTimer stopping;
        stopping.start();
        take.stop();
        CHECK(stopping.elapsed() < 2500);
    }
    CHECK_FALSE(took_all);
    lock.release();
}

TEST_CASE("Shipped Bibles waiting on a sync that brings the note are not taken", "[bible][app]")
{
    seventhslide::test::ensure_qt_application();
    const ShippedFixtures shipped;
    const seventhslide::test::TempDir tmp;
    const auto file = tmp.path / "library.db";
    SessionFacade facade;
    REQUIRE(facade.open_database(file));
    BibleRepository bibles(*facade.open_library().database());
    auto& library = *facade.library();
    library.set_shipped_bibles_dir(shipped.dir());
    {
        // Another computer of this library had its copy.
        WriteLock lock(file, [](Database& db) { BibleRepository(db).note_bundled_taken(); });
        library.take_shipped_bibles();
        REQUIRE(wait_until([&library] { return library.taking_bibles(); }));
    }
    REQUIRE(wait_until([&library] { return !library.taking_bibles(); }));
    CHECK(bibles.bundled_taken());
    CHECK(bibles.list_all().empty());
}
