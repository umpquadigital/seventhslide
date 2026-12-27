// Resolving what an operator typed into an actual passage, for the console and
// the remote alike: the single-chapter-book convention, clamping a range, the
// wording of each refusal.

#include <catch2/catch_test_macros.hpp>

#include "db_test_helpers.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"

#include <seventhslide/db/bible_lookup.hpp>
#include <seventhslide/db/bible_repository.hpp>
#include <seventhslide/db/database.hpp>
#include <seventhslide/db/schema.hpp>

#include <string>
#include <utility>
#include <vector>

using seventhslide::db::BibleRepository;
using seventhslide::db::Database;
using seventhslide::db::resolve_reference;
using seventhslide::model::BibleVerse;

namespace {

struct Fixture {
    Database db;
    BibleRepository bibles;
    std::int64_t id = 0;

    Fixture() : db(seventhslide::test::memory_library()), bibles(db)
    {
        std::vector<BibleVerse> verses;
        const auto add = [&verses](const std::string& book, int chapter, int count) {
            for (int v = 1; v <= count; ++v) {
                verses.push_back({.book = book, .chapter = chapter, .verse_num = v,
                                  .text = book + ' ' + std::to_string(chapter) + ':'
                                          + std::to_string(v)});
            }
        };
        add("John", 3, 36);
        add("John", 4, 6);
        // Jude has exactly one chapter, which is what makes "Jude 4" a verse.
        add("Jude", 1, 25);
        id = bibles.import_bible("KJV", "Public domain", verses);
        REQUIRE(id > 0);
    }
};

} // namespace

TEST_CASE("a verse, a range and a whole chapter each resolve", "[bible][lookup]")
{
    Fixture f;

    const auto one = resolve_reference(f.bibles, f.id, "John 3:16");
    REQUIRE(one.ok);
    REQUIRE(one.book == "John");
    REQUIRE(one.chapter == 3);
    REQUIRE(one.verse_start == 16);
    REQUIRE(one.verse_end == 16);
    REQUIRE(one.ref == "John 3:16");
    REQUIRE(one.verses.size() == 1);
    REQUIRE(one.verses.front().text == "John 3:16");

    const auto range = resolve_reference(f.bibles, f.id, "John 3:16-18");
    REQUIRE(range.ok);
    REQUIRE(range.ref == "John 3:16-18");
    REQUIRE(range.verses.size() == 3);

    // No verse means the whole chapter, and the reference shows no verse.
    const auto chapter = resolve_reference(f.bibles, f.id, "John 3");
    REQUIRE(chapter.ok);
    REQUIRE(chapter.ref == "John 3");
    REQUIRE(chapter.verse_start == 1);
    REQUIRE(chapter.verse_end == 36);
    REQUIRE(chapter.verses.size() == 36);
}

TEST_CASE("half-typed references still resolve", "[bible][lookup]")
{
    Fixture f;

    // Trailing punctuation is what a reference looks like mid-keystroke.
    for (const auto* typed : {"John 3:16", "  John 3:16  ", "John 3:16:", "John 3:16-",
                              "John 3:16."}) {
        const auto got = resolve_reference(f.bibles, f.id, typed);
        INFO(typed);
        REQUIRE(got.ok);
        REQUIRE(got.ref == "John 3:16");
    }

    const auto bare = resolve_reference(f.bibles, f.id, "John 3:");
    REQUIRE(bare.ok);
    REQUIRE(bare.ref == "John 3");
}

TEST_CASE("in a single-chapter book a bare number is the verse", "[bible][lookup]")
{
    Fixture f;

    const auto jude = resolve_reference(f.bibles, f.id, "Jude 4");
    REQUIRE(jude.ok);
    REQUIRE(jude.chapter == 1);
    REQUIRE(jude.verse_start == 4);
    REQUIRE(jude.verse_end == 4);
    REQUIRE(jude.ref == "Jude 1:4");

    // A book with more than one chapter keeps reading it as a chapter.
    const auto john = resolve_reference(f.bibles, f.id, "John 4");
    REQUIRE(john.ok);
    REQUIRE(john.chapter == 4);
    REQUIRE(john.ref == "John 4");
}

TEST_CASE("a range past the end of the chapter is clamped, not refused", "[bible][lookup]")
{
    Fixture f;

    const auto got = resolve_reference(f.bibles, f.id, "John 4:3-99");
    REQUIRE(got.ok);
    REQUIRE(got.verse_start == 3);
    REQUIRE(got.verse_end == 6);
    REQUIRE(got.ref == "John 4:3-6");
    REQUIRE(got.verses.size() == 4);
}

TEST_CASE("refusals say what is wrong", "[bible][lookup]")
{
    Fixture f;

    REQUIRE(resolve_reference(f.bibles, 99999, "John 3:16").message
            == "Select a bible first.");
    for (const auto& [typed, message] : {
             std::pair{"   ", "Enter a scripture reference such as John 3:16."},
             std::pair{"Habakkuk 1:1", "Could not find \"Habakkuk 1:1\" in this bible."},
             std::pair{"John 9", "John has no chapter 9."},
             std::pair{"John 3:99", "John 3 has no verse 99."}}) {
        INFO(typed);
        const auto got = resolve_reference(f.bibles, f.id, typed);
        REQUIRE_FALSE(got.ok);
        REQUIRE(got.message == message);
        REQUIRE(got.verses.empty());
    }
}

TEST_CASE("A bible's books written by another connection are seen, however they were asked before",
          "[bible][lookup][sync]")
{
    seventhslide::test::ensure_qt_application();
    seventhslide::test::TempDir dir;
    auto window = Database::open_file(dir.path / "library.db");
    seventhslide::db::ensure_schema(window);
    BibleRepository bibles(window);
    // Asked about before it is here (a remote holding an id), and seen empty.
    CHECK(bibles.list_books(1).empty());

    // The sync writes on a connection of its own.
    auto sync = Database::open_file(dir.path / "library.db");
    sync.exec("INSERT INTO bibles (id, name, copyright) VALUES (1, 'KJV', '')");
    sync.exec("INSERT INTO verses (bible_id, book, chapter, verse_num, text) VALUES (1, 'Ruth', 1, 1, 'r')");
    sync.exec("INSERT INTO verses (bible_id, book, chapter, verse_num, text) VALUES (1, 'Jude', 1, 1, 'j')");
    CHECK(bibles.list_books(1) == std::vector<std::string>{"Ruth", "Jude"});
    CHECK(resolve_reference(bibles, 1, "Jude 1").ok);
}
