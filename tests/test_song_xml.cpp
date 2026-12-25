#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_exception.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "file_test_helpers.hpp"
#include "fixture_files.hpp"

#include "../src/core/parse/song_readers.hpp"

#include <seventhslide/parse/song_xml.hpp>
#include <seventhslide/util/text_encoding.hpp>

#include <nlohmann/json.hpp>

#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::MessageMatches;
using seventhslide::model::AuthorRole;
using seventhslide::model::Song;
using seventhslide::parse::SongXmlError;

namespace {

using seventhslide::test::fixtures_dir;
using seventhslide::test::load_json;

/// The songs the OpenLyrics reader finds in ``xml``.
std::vector<Song> songs_in_xml(std::string_view xml, std::string_view fallback_title = "Untitled")
{
    std::vector<Song> out;
    for (auto& imported : seventhslide::parse::read_openlyrics(xml, fallback_title)) {
        out.push_back(std::move(imported.song));
    }
    return out;
}

/// ``songs_in_xml`` of the file at ``path``, named by its stem.
std::vector<Song> songs_in_file(const std::filesystem::path& path)
{
    return songs_in_xml(seventhslide::util::decode_text(seventhslide::test::read_file(path)), path.stem().string());
}

nlohmann::json song_to_cmp(const Song& s)
{
    return nlohmann::json{
        {"title", s.title},
        {"lyrics", s.lyrics},
        {"verse_order", s.verse_order.empty() ? nlohmann::json(nullptr)
                                              : nlohmann::json(s.verse_order)},
        {"authors", seventhslide::model::authors_to_json(s.authors)},
        {"songbooks", seventhslide::model::songbooks_to_json(s.songbooks)},
        {"key", s.key},
        {"copyright", s.copyright},
        {"ccli_song_number", s.ccli_song_number},
    };
}

void require_matches_golden(const std::string& stem)
{
    const auto dir = fixtures_dir("songs");
    const auto songs = songs_in_file(dir / (stem + ".xml"));
    const auto expected = load_json(dir / (stem + ".expected.json"));
    REQUIRE(expected.is_array());
    REQUIRE(songs.size() == expected.size());
    for (std::size_t i = 0; i < songs.size(); ++i) {
        REQUIRE(song_to_cmp(songs[i]) == expected[i]);
    }
}

} // namespace

TEST_CASE("The OpenLyrics reader matches the golden files", "[parse][song_xml]")
{
    const char* name = GENERATE("openlyrics_basic", "opensong_shaped", "openlyrics_multi",
                                "openlyrics_flat_lines", "fallback_lines_only");
    CAPTURE(name);
    require_matches_golden(name);
}

TEST_CASE("The OpenLyrics reader: chords and markup (local-name strip)", "[parse][song_xml]")
{
    const auto songs = songs_in_file(fixtures_dir("songs") / "openlyrics_chords_markup.xml");
    REQUIRE(songs.size() == 1);
    REQUIRE(songs[0].title == "Chorded Song");
    const std::string expect =
        "---[Verse:1]---\n"
        "[G]Amazing <b>grace</b> [C]how <size=80>sweet</size>\n"
        "the <i>sound</i>\n"
        "\n"
        "---[Other:1]---\n"
        "Other block\n"
        "\n"
        "---[Misc]---\n"
        "Misc block";
    REQUIRE(songs[0].lyrics == expect);
}

TEST_CASE("The OpenLyrics reader merges OpenLyrics verse parts", "[parse][song_xml]")
{
    constexpr std::string_view xml = R"(<?xml version="1.0"?>
<song>
  <properties><titles><title>Parts</title></titles></properties>
  <lyrics>
    <verse name="v1a"><lines>A</lines></verse>
    <verse name="v1b"><lines>B</lines></verse>
    <verse name="c1"><lines>C</lines></verse>
  </lyrics>
</song>
)";
    const auto songs = songs_in_xml(xml);
    REQUIRE(songs.size() == 1);
    REQUIRE(songs[0].title == "Parts");
    REQUIRE(songs[0].lyrics == "---[Verse:1]---\nA\n[---][---]\nB\n\n---[Chorus:1]---\nC");
}

TEST_CASE("The OpenLyrics reader keeps OpenLyrics author types", "[parse][song_xml]")
{
    constexpr std::string_view xml = R"(<?xml version="1.0"?>
<song>
  <properties>
    <titles><title>Credited</title></titles>
    <authors>
      <author type="words">Ada</author>
      <author type="music">Ada</author>
      <author type="translation" lang="es">Bo</author>
      <author type="arrangement">Cy</author>
      <author type="paraphrase">Di</author>
      <author>Ed</author>
    </authors>
  </properties>
  <lyrics><verse name="v1"><lines>L</lines></verse></lyrics>
</song>
)";
    const auto songs = songs_in_xml(xml);
    REQUIRE(songs.size() == 1);
    CHECK(songs[0].authors
          == std::vector<seventhslide::model::Author>{
              // Ada is credited twice in the file - one author, both roles.
              {"Ada", {AuthorRole{"words", {}}, AuthorRole{"music", {}}}},
              {"Bo", {AuthorRole{"translation", "es"}}},
              {"Cy", {AuthorRole{"arrangement", {}}}},
              // A type this app has no slug for is still a credit: Other.
              {"Di", {AuthorRole{"other", {}}}},
              {"Ed"},
          });
}

TEST_CASE("The OpenLyrics reader: rejects DOCTYPE", "[parse][song_xml]")
{
    REQUIRE_THROWS_MATCHES(songs_in_file(fixtures_dir("songs") / "doctype_rejected.xml"), SongXmlError,
                           MessageMatches(ContainsSubstring("DOCTYPE")));
}

TEST_CASE("The OpenLyrics reader turns chord elements into inline markers", "[parse][song_xml]")
{
    constexpr std::string_view xml = R"(<?xml version="1.0"?>
<song xmlns="http://openlyrics.info/namespace/2009/song">
  <properties><titles><title>Chords</title></titles></properties>
  <lyrics>
    <verse name="v1"><lines><chord name="G"/>Amazing <CHORD name="C">gr</CHORD>ace<br/><x:chord xmlns:x="urn:x" name="D7"/>how <b><chord name="Em"/>sweet</b></lines></verse>
  </lyrics>
</song>)";
    const auto songs = songs_in_xml(xml, "fallback");
    REQUIRE(songs.size() == 1);
    const auto& lyrics = songs[0].lyrics;
    CHECK(lyrics.find("[G]Amazing [C]grace") != std::string::npos);
    CHECK(lyrics.find("[D7]how <b>[Em]sweet</b>") != std::string::npos);
    CHECK(lyrics.find("chord") == std::string::npos);
    CHECK(lyrics.find("CHORD") == std::string::npos);
}

TEST_CASE("write_song_xml round trips a song through the OpenLyrics reader", "[parse][song_xml]")
{
    Song song;
    song.title = "Grace & Peace";
    song.lyrics =
        "---[Verse:1]---\n"
        "[G]Amazing <b>grace</b>, how <size=80>sweet</size> the [C]sound\n"
        "That saved a <i><u>wretch</u></i> like me\n"
        "[---][---]\n"
        "Lost & found <color=#ff0000>red</color> <font=Georgia>set</font> x<super>2</super>\n"
        "\n"
        "---[Chorus:1]---\n"
        "Chorus line\n"
        "\n"
        "---[Bridge:2]---\n"
        "<b>[D]All bold</b>";
    song.verse_order = "v1 c1 th1 b2 c1";
    song.authors = {
        {"Ada", {AuthorRole{"words", {}}, AuthorRole{"music", {}}}},
        {"Bo", {AuthorRole{"translation", "es"}}},
        {"Cy", {AuthorRole{"other", {}}}},
        {"Ed"},
    };
    song.copyright = "Public Domain";
    song.ccli_song_number = "22025";
    song.songbooks = {{"Hymnal", "45", "Slane"}, {"Psalter", "12a", {}}, {{}, "7", {}}};
    song.key = "G";
    song.transpose = -3;
    song.capo = 2;
    song.meter = "10.10.9.10";
    song.topics = {"Grace", "Hope"};
    song.comments = "Line one\nLine two";
    song.show_copyright = true;

    const auto xml = seventhslide::parse::write_song_xml(song, "SeventhSlide test");
    INFO(xml);
    REQUIRE(xml.find("xmlns=\"http://openlyrics.info/namespace/2009/song\"") != std::string::npos);
    REQUIRE(xml.find("createdIn=\"SeventhSlide test\"") != std::string::npos);
    // Other programs see verses, chords and formatting tags the file defines.
    REQUIRE(xml.find("<verse name=\"v1a\">") != std::string::npos);
    REQUIRE(xml.find("<verse name=\"v1b\">") != std::string::npos);
    REQUIRE(xml.find("<chord name=\"G\" />") != std::string::npos);
    REQUIRE(xml.find("<tag name=\"b\">grace</tag>") != std::string::npos);
    REQUIRE(xml.find("<open>&lt;b&gt;</open>") != std::string::npos);

    const auto songs = songs_in_xml(xml);
    REQUIRE(songs.size() == 1);
    const auto& back = songs[0];
    CHECK(back.title == song.title);
    CHECK(back.lyrics == song.lyrics);
    // A theme chip names this library's themes, which stay here.
    CHECK(back.verse_order == "v1 c1 b2 c1");
    // OpenLyrics 0.8 has no Other credit: Cy is credited plainly.
    auto authors = song.authors;
    authors[2].roles.clear();
    CHECK(back.authors == authors);
    CHECK(back.copyright == song.copyright);
    CHECK(back.ccli_song_number == song.ccli_song_number);
    // Every songbook with a name, in order. OpenLyrics has no tune or meter.
    CHECK(back.songbooks
          == std::vector<seventhslide::model::SongbookEntry>{{"Hymnal", "45", {}},
                                                             {"Psalter", "12a", {}}});
    CHECK(back.meter.empty());
    CHECK(back.key == song.key);
    // The chords as written, and how far they are moved; OpenLyrics has no capo.
    CHECK(xml.find("<transposition>-3</transposition>") != std::string::npos);
    CHECK(back.transpose == -3);
    CHECK(back.capo == 0);
    CHECK(back.topics == song.topics);
    CHECK(back.comments == song.comments);
}

TEST_CASE("write_song_xml writes a song without headers as verses", "[parse][song_xml]")
{
    const Song song{.title = "Plain", .lyrics = "One\nTwo\n\nThree"};
    const auto songs = songs_in_xml(seventhslide::parse::write_song_xml(song));
    REQUIRE(songs.size() == 1);
    CHECK(songs[0].lyrics == "---[Verse:1]---\nOne\nTwo\n\n---[Verse:2]---\nThree");
}

TEST_CASE("A song keeps its verses and order when a label names no verse type", "[parse][song_xml]")
{
    const Song song{.lyrics = "---[My part]---\nOne\n[---][---]\nOne more\n\n---[Tag]---\nTwo\n\n"
                              "---[Other:1]---\nThree\n\n---[Refrain]---\nFour\n[---][---]\nFour more\n\n"
                              "---[Verse:1]---\nFive",
                    .verse_order = "o1 misc v1 misc"};
    const auto xml = seventhslide::parse::write_song_xml(song);
    INFO(xml);
    const auto songs = songs_in_xml(xml);
    REQUIRE(songs.size() == 1);
    // A label of several words, or one the reader would take for a verse type
    // ("Tag"), is numbered.
    CHECK(songs[0].lyrics
          == "---[Misc1]---\nOne\n[---][---]\nOne more\n\n---[Misc2]---\nTwo\n\n"
             "---[Other:1]---\nThree\n\n---[Refrain]---\nFour\n[---][---]\nFour more\n\n"
             "---[Verse:1]---\nFive");
    CHECK(songs[0].verse_order == song.verse_order);
}

TEST_CASE("A line that ends after a lone < keeps its line break in an exported song", "[parse][song_xml]")
{
    const Song song{.lyrics = "---[Verse:1]---\nI <3 you\nmore"};
    const auto songs = songs_in_xml(seventhslide::parse::write_song_xml(song));
    REQUIRE(songs.size() == 1);
    CHECK(songs[0].lyrics == song.lyrics);
}

TEST_CASE("The OpenLyrics reader takes line breaks and formatting however they are spelled",
          "[parse][song_xml]")
{
    constexpr std::string_view xml = R"(<?xml version="1.0"?>
<song xmlns:x="urn:x">
  <properties><titles><title>Spelled</title></titles></properties>
  <lyrics>
    <verse name="v1"><lines>One<br class="soft"/>two<x:BR id="2"/>three<br>four</br></lines></verse>
    <verse name="v2"><lines>Not <b/>bold, <i></i>not italic, <b class="loud">bold</b></lines></verse>
  </lyrics>
</song>)";
    const auto songs = songs_in_xml(xml);
    REQUIRE(songs.size() == 1);
    CHECK(songs[0].lyrics
          == "---[Verse:1]---\nOne\ntwo\nthree\nfour\n\n"
             "---[Verse:2]---\nNot bold, not italic, <b>bold</b>");
}

TEST_CASE("The OpenLyrics reader takes words straight inside a verse", "[parse][song_xml]")
{
    constexpr std::string_view xml = R"(<?xml version="1.0"?>
<song>
  <properties><titles><title>Straight</title></titles></properties>
  <lyrics>
    <verse name="v1">
      Straight &amp; plain
    </verse>
    <verse name="v2"> </verse>
  </lyrics>
</song>)";
    const auto songs = songs_in_xml(xml);
    REQUIRE(songs.size() == 1);
    CHECK(songs[0].lyrics == "---[Verse:1]---\nStraight & plain");
}

TEST_CASE("The OpenLyrics reader reads formatting a file's <format> defines", "[parse][song_xml]")
{
    constexpr std::string_view xml = R"(<?xml version="1.0" encoding="UTF-8"?>
<song xmlns="http://openlyrics.info/namespace/2009/song" version="0.8">
  <properties>
    <titles><title>Formatted</title></titles>
    <verseOrder>v1 x9</verseOrder>
  </properties>
  <format>
    <tags application="OpenLP 2">
      <tag name="st"><open>&lt;strong&gt;</open><close>&lt;/strong&gt;</close></tag>
      <tag name="r"><open>&lt;span style="-webkit-text-fill-color:red"&gt;</open><close>&lt;/span&gt;</close></tag>
    </tags>
  </format>
  <lyrics>
    <verse name="v1"><lines><tag name="st">Bold</tag> and <tag name="r">red</tag> and <tag name="zz">plain</tag></lines></verse>
  </lyrics>
</song>
)";
    const auto songs = songs_in_xml(xml);
    REQUIRE(songs.size() == 1);
    // Formatting this app can show is kept; markup it cannot (or a tag the
    // file never defines) leaves the words plain.
    CHECK(songs[0].lyrics == "---[Verse:1]---\n<b>Bold</b> and red and plain");
    // An order naming a verse the song does not have is dropped.
    CHECK(songs[0].verse_order.empty());
}
