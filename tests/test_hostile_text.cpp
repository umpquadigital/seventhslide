// Readers of text from a file, another computer or the network, given text made
// to be slow to read or to exhaust the stack. A reader that searches the same
// text again for every bracket takes minutes on these.

#include "test_qt_app.hpp"

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/canvas/text_link.hpp>
#include <seventhslide/crypto/sha256.hpp>
#include <seventhslide/crypto/signing.hpp>
#include <seventhslide/db/schema.hpp>
#include <seventhslide/layout/chords.hpp>
#include <seventhslide/model/rich_text.hpp>
#include <seventhslide/music/chord.hpp>
#include <seventhslide/music/transpose.hpp>
#include <seventhslide/parse/bible.hpp>
#include <seventhslide/parse/feed.hpp>
#include <seventhslide/parse/lyrics_blocks.hpp>
#include <seventhslide/parse/song_import.hpp>
#include <seventhslide/sync/file_bytes.hpp>
#include <seventhslide/sync/signed_file.hpp>
#include <seventhslide/sync/snapshot_file.hpp>
#include <seventhslide/sync/snapshot_state.hpp>
#include <seventhslide/theme/show_values.hpp>
#include <seventhslide/theme/theme_elements.hpp>
#include <seventhslide/update/releases.hpp>
#include <seventhslide/util/strings.hpp>

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

namespace layout = seventhslide::layout;
namespace model = seventhslide::model;
namespace music = seventhslide::music;
namespace parse = seventhslide::parse;
namespace theme = seventhslide::theme;
namespace update = seventhslide::update;

// A reader that reads each text in one pass takes about a second for the
// slowest of them, and under the sanitizers on a busy machine up to about a
// quarter of this.
constexpr auto k_budget = std::chrono::seconds(60);

// About a megabyte of each text.
constexpr std::size_t k_bytes = std::size_t{1} << 20;

[[nodiscard]] std::string repeated(std::string_view piece, std::size_t bytes = k_bytes)
{
    std::string out;
    out.reserve(bytes + piece.size());
    while (out.size() < bytes) {
        out += piece;
    }
    return out;
}

struct Hostile {
    std::string_view name;
    std::string text;
};

[[nodiscard]] const std::vector<Hostile>& hostile_texts()
{
    static const std::vector<Hostile> texts{
        {"brackets that never close", repeated("[")},
        {"angle brackets that never close", repeated("<")},
        {"verse headers that never close", repeated("---[")},
        {"empty verse headers, then one real one", repeated("---[]\n") + "---[Verse:1]---\nx"},
        {"formatting tags whose attribute never ends", repeated("<b x=")},
        {"formatting tags whose quoted attribute never ends", repeated("<b x=\"<i y='")},
        {"directives nested in themselves", "{meta: " + repeated("meta ") + "x y}"},
        {"links nested in links", repeated("[", k_bytes / 8) + "x" + repeated("](u)", k_bytes / 2)},
        {"pictures nested in links", repeated("[![", k_bytes / 8) + "x" + repeated("](u)", k_bytes / 2)},
        {"web links that never close", repeated("<https://")},
        {"changes of key that never end", repeated("[=", k_bytes / 4) + repeated(" ") + "]"},
        {"entities that never end", repeated("&")},
        {"chords run on with dashes", repeated(" - [")},
        {"chord names run on with digits", "[G" + repeated("1") + "] G" + repeated("1")},
        {"separators run on", repeated(" | ")},
        {"line marks run on", repeated("/n")},
    };
    return texts;
}

// What each reader returns is kept, so no call is optimised away.
volatile std::size_t g_kept = 0;

void keep(std::size_t n)
{
    g_kept = g_kept + n;
}

/// Each hostile text through ``read``, each within the budget.
void reads_each_in_time(const std::function<void(std::string_view)>& read)
{
    for (const auto& hostile : hostile_texts()) {
        INFO(hostile.name);
        const auto start = Clock::now();
        read(hostile.text);
        const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start);
        INFO("took " << took.count() << " ms");
        CHECK(took < k_budget);
    }
}

void read_song(std::string_view name, std::string_view bytes)
{
    const auto file = parse::read_song_bytes(name, bytes);
    keep(file.songs.size() + file.error.size());
}

void read_bible(const std::string& xml)
{
    try {
        keep(parse::parse_bible_bytes(xml).verses.size());
    } catch (const parse::BibleXmlError&) {
        keep(1);
    }
}

}  // namespace

TEST_CASE("Chord marks in hostile lyrics are read in time", "[hostile]")
{
    reads_each_in_time([](std::string_view text) {
        keep(layout::has_chords(text) ? 1 : 0);
        keep(layout::strip_chords(text).size());
        keep(layout::chords_in(text).size());
        keep(layout::without_key_changes(text).size());
        keep(layout::take_chord_marks(text).marks.size());
        keep(layout::parse_chord_line(text).items.size());
        keep(layout::lyric_with_chords(text).size());
        keep(layout::transpose_lyrics(text, music::Transposition{.semitones = 2}).size());
        keep(music::parse_chord(text).has_value() ? 1 : 0);
    });
}

TEST_CASE("Verses of hostile lyrics are read in time", "[hostile]")
{
    reads_each_in_time([](std::string_view text) {
        keep(parse::parse_verses(text, "v1 c1 t1").verses.size());
        keep(parse::labelled_verses(text).size());
        keep(parse::validate_verse_order("v1", text).has_value() ? 1 : 0);
        keep(parse::validate_no_blank_lines_in_verse(text).has_value() ? 1 : 0);
    });
}

TEST_CASE("Hostile markup is read and imported in time", "[hostile]")
{
    reads_each_in_time([](std::string_view text) {
        keep(model::normalize_imported_markup(text).size());
        keep(model::parse_markup_lines(text).size());
        keep(model::escape_markup_text(text).size());
    });
}

TEST_CASE("Hostile ChordPro and text song files are read in time", "[hostile]")
{
    reads_each_in_time([](std::string_view text) {
        const std::string line(text);
        read_song("hostile.cho", "{title: Hostile}\n" + line + "\n[G]Words\n");
        read_song("hostile.cho", line + "\n");
        read_song("hostile.txt", "Hostile\n\n" + line + "\n");
        read_song("hostile.usr",
                  "[File]\nType=SongSelect Import File\nTitle=Hostile\nCopyright=" + line + "\nThemes=" + line
                      + "\nFields=Verse 1\nWords=" + line + "\n");
    });
}

TEST_CASE("Hostile OpenLyrics and OpenSong song files are read in time", "[hostile]")
{
    reads_each_in_time([](std::string_view text) {
        const auto escaped = seventhslide::util::xml_escape(text);
        read_song("hostile.xml",
                  "<song xmlns=\"http://openlyrics.info/namespace/2009/song\" version=\"0.8\"><properties><titles>"
                  "<title>Hostile</title></titles></properties><lyrics><verse name=\"v1\"><lines>"
                      + escaped + "</lines></verse></lyrics></song>");
        read_song("hostile.xml", "<song><title>Hostile</title><lyrics>[V1]\n " + escaped + "\n</lyrics></song>");
    });
}

TEST_CASE("Song files of very many verses are read and played in time", "[hostile]")
{
    std::string openlyrics = "<song><lyrics>";
    std::string text = "Hostile\n\n";
    for (int i = 1; i <= 40000; ++i) {
        const auto n = std::to_string(i);
        openlyrics += "<verse name=\"v" + n + "\"><lines>Words " + n + "</lines></verse>";
        text += "Words " + n + "\n\n";
    }
    openlyrics += "</lyrics></song>";
    const auto start = Clock::now();
    for (const auto& [name, bytes] : {std::pair{"hostile.xml", openlyrics}, std::pair{"hostile.txt", text}}) {
        INFO(name);
        const auto file = parse::read_song_bytes(name, bytes);
        REQUIRE(file.songs.size() == 1);
        const auto& song = file.songs[0].song;
        const auto played = parse::parse_verses(song.lyrics, song.verse_order).verses;
        REQUIRE(played.size() == 99);
        CHECK(played.front() == "Words 1");
        CHECK(played.back().ends_with("Words 40000"));
    }
    CHECK(Clock::now() - start < k_budget);
}

TEST_CASE("Hostile Bibles are read in time", "[hostile]")
{
    reads_each_in_time([](std::string_view text) {
        const auto escaped = seventhslide::util::xml_escape(text);
        read_bible("<XMLBIBLE biblename=\"Hostile\"><BIBLEBOOK bnumber=\"1\"><CHAPTER cnumber=\"1\">"
                   "<VERS vnumber=\"1\">" + escaped + "</VERS></CHAPTER></BIBLEBOOK></XMLBIBLE>");
        read_bible("<bible name=\"Hostile\"><b n=\"Genesis\"><c n=\"1\"><v n=\"1\">" + escaped
                   + "</v></c></b></bible>");
        read_bible("<osis><osisText osisIDWork=\"Hostile\"><div type=\"book\" osisID=\"Gen\">"
                   "<chapter osisID=\"Gen.1\"><verse osisID=\"Gen.1.1\">" + escaped
                   + "</verse></chapter></div></osisText></osis>");
    });
}

TEST_CASE("Hostile feeds and linked files are read in time", "[hostile]")
{
    reads_each_in_time([](std::string_view text) {
        const auto escaped = seventhslide::util::xml_escape(text);
        keep(parse::parse_feed("<rss><channel><item><title>" + escaped + "</title><description>" + escaped
                                   + "</description></item></channel></rss>",
                               50)
                 .size());
        keep(seventhslide::canvas::text_file_items(text).size());
    });
}

TEST_CASE("Hostile names of Bible books and references are read in time", "[hostile]")
{
    // A book's name comes from a Bible's file or by sync, and a reference from
    // whoever types one, so either may be a run of anything.
    constexpr std::size_t k_run = 100000;
    const std::vector<std::string> john{"John"};
    const auto start = Clock::now();
    for (const auto& name :
         {"1" + repeated(".", k_run), "1" + repeated(" ", k_run) + "x", repeated("1", k_run)}) {
        const std::vector<std::string> books{name};
        CHECK_FALSE(parse::resolve_bible_book(john, name).has_value());
        CHECK_FALSE(parse::resolve_bible_book(books, "John").has_value());
        CHECK(parse::suggest_bible_books(john, name).empty());
        CHECK(parse::suggest_bible_books(books, "1") == books);
    }
    for (const auto& reference :
         {"John " + repeated("1", k_run), "John 1" + repeated(" ", k_run) + "x",
          "John 1" + repeated("\xE2\x80\x93", k_run), "John 1" + repeated(".", k_run) + "1"}) {
        CHECK_FALSE(parse::parse_bible_reference(reference, john).has_value());
    }
    CHECK(Clock::now() - start < k_budget);
}

TEST_CASE("A release nested too deep to copy is refused", "[hostile]")
{
    const auto release = [](std::size_t depth) {
        return R"({"tag_name": "v1.3.0", "html_url": "https://github.com/umpquadigital/seventhslide/releases/tag/v1.3.0",)"
               R"( "assets": )"
               + std::string(depth, '[') + std::string(depth, ']') + "}";
    };
    CHECK(update::parse_release(release(2)));
    CHECK_FALSE(update::parse_release(release(200000)));
    CHECK(update::parse_releases("[" + release(2) + "]"));
    CHECK_FALSE(update::parse_releases("[" + release(200000) + "]"));
}

TEST_CASE("Hostile release notes are read in time", "[hostile]")
{
    reads_each_in_time([](std::string_view text) {
        keep(update::notes_blocks(text).size());
        keep(update::notes_blocks("- " + std::string(text)).size());
    });
}

TEST_CASE("Hostile conditions of a theme element are read in time", "[hostile]")
{
    using nlohmann::json;
    reads_each_in_time([](std::string_view text) {
        const auto values = theme::value_pool({{"song-title", std::string(text)}});
        for (const auto& to : {std::string(text), std::string(text.substr(0, theme::k_max_condition_text))}) {
            const json one = {{"value", "song-title"}, {"compare", "contains"}, {"to", to}};
            const json stored = {{"id", "te1"}, {"conditions", {{"any", false}, {"list", json::array({one})}}}};
            keep(theme::visible_elements({stored.get<theme::Element>()}, 0, 1, values).size());
        }
    });
    const json one = {{"value", "key"}, {"compare", "is"}, {"to", ""}};
    const json stored = {{"conditions", {{"any", false}, {"list", std::vector<json>(100000, one)}}}};
    CHECK(stored.get<theme::Element>().conditions.list.size() <= theme::k_max_conditions);
}

TEST_CASE("Hostile files of a shared library are read in time", "[hostile]")
{
    namespace sync = seventhslide::sync;
    seventhslide::test::ensure_qt_application();
    const sync::FileName file{"change file", "0a1b/office/41"};
    const auto key = seventhslide::crypto::SigningKey::generate();
    reads_each_in_time([&](std::string_view text) {
        keep(sync::read_signed(file, sync::sign_file(file, text, key)).body.size());
        CHECK_THROWS_AS(sync::read_signed(file, text), sync::DamagedFile);
        CHECK_THROWS_AS(sync::read_signed(file, std::string(text) + "\n{}"), sync::DamagedFile);

        // As the body of a snapshot's index.
        const std::string library(32, 'a');
        const sync::SnapshotName snapshot{"office", 1};
        CHECK_THROWS_AS(sync::read_snapshot_index(
                            library, snapshot, key.public_key(),
                            sync::sign_file(sync::snapshot_file_name(library, snapshot), text, key)),
                        sync::RefusedFile);

        // As a line of a snapshot's part.
        const auto line = std::string(text) + "\n";
        sync::SnapshotLabel label;
        label.format = sync::k_snapshot_file_format;
        label.schema = seventhslide::db::k_schema_version;
        label.origin.library = library;
        label.machine = "office";
        label.files["office"].count = 1;
        label.parts = {{seventhslide::crypto::sha256_hex(line), static_cast<std::int64_t>(line.size())}};
        CHECK_THROWS_AS(sync::read_snapshot_state(label, [&line](const sync::SnapshotPartRef&) { return line; }),
                        sync::RefusedFile);

        // As the body of a change file, and as a text in one.
        const sync::FileId id{"office", 1};
        const auto name = sync::change_file_name(library, id);
        CHECK_THROWS_AS(sync::read_change_file(library, id, key.public_key(), sync::sign_file(name, text, key)),
                        sync::RefusedFile);
        sync::FileChanges changes;
        changes.file = id;
        changes.last = 1;
        changes.counter = 1;
        auto& page = changes.records[{"style_profiles", library}];
        page.fields["name"].value = text;
        page.fields["data"].value = text;
        const auto written = sync::write_change_file({library, "", "2026-12-25T10:00:00Z"}, changes, key).text;
        keep(sync::read_change_file(library, id, key.public_key(), written).changes->records.size());
    });
}
