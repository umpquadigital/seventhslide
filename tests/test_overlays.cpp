#include <catch2/catch_test_macros.hpp>

#include "fixture_files.hpp"

#include <seventhslide/layout/overlays.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/model/rich_text.hpp>
#include <seventhslide/theme/show_values.hpp>
#include <seventhslide/util/strings.hpp>

#include <nlohmann/json.hpp>

#include <map>
#include <string>
#include <string_view>
#include <vector>

using nlohmann::json;
using seventhslide::layout::OverlayBox;
using seventhslide::model::TextSpan;
using seventhslide::layout::song_template_vars;
using seventhslide::layout::build_overlay_scene;
using seventhslide::layout::fill_tokens;
using seventhslide::layout::token_key;
using seventhslide::theme::ElementContext;
using seventhslide::theme::token_names;
using seventhslide::theme::value_pool;

namespace {

using seventhslide::test::fixtures_dir;
using seventhslide::test::load_json;

TextSpan span_from_json(const json& src)
{
    return {.text = src.value("text", ""),
            .style = {.bold = src.value("bold", false),
                      .italic = src.value("italic", false),
                      .underline = src.value("underline", false),
                      .size_pct = src.value("scale", 100),
                      .color = src.value("color", "")}};
}

/// A template box in the fixture's JSON shape.
OverlayBox box_from_json(const json& j)
{
    OverlayBox b;
    b.x = j.value("x", 0.0);
    b.y = j.value("y", 0.0);
    b.w = j.value("w", 100.0);
    b.h = j.value("h", 100.0);
    b.font_family = j.value("font_family", "Helvetica");
    b.font_size = j.value("font_size", 48);
    b.font_color = j.value("font_color", "#ffffff");
    b.text_align = j.value("text_align", "center");
    b.vertical_align = j.value("vertical_align", "middle");
    b.line_height = j.value("line_height", 1.15);
    b.line_gap = j.value("line_gap", 0);
    for (const auto& lj : j.value("lines", json::array())) {
        b.lines.push_back({span_from_json(lj)});
    }
    return b;
}

/// ``text``'s lines with their tokens filled from ``values``, blank ones and all.
std::string filled_lines(std::string_view text, const std::map<std::string, std::string>& values)
{
    return seventhslide::model::plain_text_lines(
        fill_tokens(seventhslide::model::parse_markup_lines(text), values));
}

/// The same, as a title box shows them.
std::string filled(std::string_view text, const std::map<std::string, std::string>& values)
{
    OverlayBox box;
    for (const auto line : seventhslide::util::split(text, "\n")) {
        box.lines.push_back({TextSpan{std::string(line), {}}});
    }
    const auto scene = build_overlay_scene({box}, values);
    return scene.empty() ? std::string()
                         : seventhslide::model::plain_text_lines(scene.boxes[0].lines);
}

/// Every token with nothing filled in, and over them ``vars``, a fixture's, by
/// their keys.
std::map<std::string, std::string> tokens_with(const json& vars)
{
    auto out = value_pool({});
    for (const auto& [name, value] : vars.items()) {
        out[token_key(name)] = value.get<std::string>();
    }
    return out;
}

std::vector<OverlayBox> boxes_from_json(const json& boxes)
{
    std::vector<OverlayBox> out;
    for (const auto& j : boxes) {
        out.push_back(box_from_json(j));
    }
    return out;
}

}  // namespace

TEST_CASE("token_key matches the golden fixture", "[layout][overlay]")
{
    const auto doc = load_json(fixtures_dir("layout") / "overlays.expected.json");
    for (const auto& c : doc.at("token_key")) {
        REQUIRE(token_key(c.at("in").get<std::string>())
                == c.at("out").get<std::string>());
    }
}

TEST_CASE("A line's filled tokens match the golden fixture", "[layout][overlay]")
{
    const auto doc = load_json(fixtures_dir("layout") / "overlays.expected.json");
    for (const auto& c : doc.at("substitute")) {
        INFO(c.at("text").get<std::string>());
        REQUIRE(filled(c.at("text").get<std::string>(), tokens_with(c.at("song_vars")))
                == c.at("out").get<std::string>());
    }
}

TEST_CASE("A stray brace does not hide a required token", "[layout][overlay]")
{
    const std::map<std::string, std::string> values{{"key", ""}, {"songbooks", "Hymns"}};
    // Filling a token sees past the stray '{'; dropping its line must too.
    REQUIRE(filled("Key {a {-key}\n{songbooks}", values) == "Hymns");
    REQUIRE(filled("x {a {songbooks}", values) == "x {a Hymns");
    REQUIRE(filled("{unknown} and {", values) == "{unknown} and {");
}

TEST_CASE("A song's songbook tokens name the book", "[layout][overlay]")
{
    seventhslide::model::Song song{
        .title = "Amazing Grace",
        .songbooks = {{"Seventh-day Adventist Hymnal", "108", "Amazing Grace"},
                      {"The United Methodist Hymnal", "378", "New Britain"},
                      {"Seventh-day Adventist Hymnal", "999", "Wrong"},
                      {{}, {}, "Tune alone"}},
        .meter = "CM"};
    const auto values = value_pool(song_template_vars(song));
    CHECK(values.at("songbooks")
          == "Seventh-day Adventist Hymnal #108, The United Methodist Hymnal #378, "
             "Seventh-day Adventist Hymnal #999");
    CHECK(values.at("meter") == "CM");
    // A book named twice gives the first's number and tune.
    CHECK(filled("{songbook-number:Seventh-day Adventist Hymnal} "
                 "{TUNE:the united methodist hymnal}",
                 values)
          == "108 New Britain");
    CHECK(filled("{tune:\u201cSeventh-day Adventist Hymnal\u201d}", values)
          == "Amazing Grace");
    // A book the song is not in: empty, and a line that asks for it goes.
    CHECK(filled("Hymn #{songbook-number:Psalter}", values) == "Hymn #");
    CHECK(filled("{song-title}\nHymn #{-songbook-number:Psalter}", values)
          == "Amazing Grace");

    // In no songbook: {songbooks} is there, empty, so its line can go too.
    song.songbooks.clear();
    const auto none = value_pool(song_template_vars(song));
    CHECK(none.at("songbooks").empty());
    CHECK(filled("In {-songbooks}\n{song-title}", none) == "Amazing Grace");
}

TEST_CASE("A song's key tokens say the key it is played in, as written and its capo",
          "[layout][overlay]")
{
    seventhslide::model::Song song{
        .title = "It Is Well", .key = "C", .transpose = 3, .capo = 1};
    const auto values = value_pool(song_template_vars(song));
    CHECK(values.at("key") == "E♭");
    CHECK(values.at("written-key") == "C");
    CHECK(values.at("capo") == "1");
    CHECK(filled("Key of {key} (written in {written-key})\nCapo {-capo}", values)
          == "Key of E♭ (written in C)\nCapo 1");

    // No capo: empty, so a line that asks for it goes.
    song.capo = 0;
    song.transpose = 0;
    const auto plain = value_pool(song_template_vars(song));
    CHECK(plain.at("key") == "C");
    CHECK(plain.at("capo").empty());
    CHECK(filled("{song-title}\nCapo {-capo}", plain) == "It Is Well");
}

TEST_CASE("A song's words and music are credited apart", "[layout][overlay]")
{
    const seventhslide::model::Song song{
        .authors = {{"Ada", {{"words", {}}}}, {"Bob", {{"music", {}}, {"words", {}}}}, "Cy"},
        .topics = {"Grace", "Hope"}};
    const auto values = song_template_vars(song);
    CHECK(values.at("authors") == "Ada, Bob, Cy");
    CHECK(values.at("words-by") == "Ada, Bob");
    CHECK(values.at("music-by") == "Bob");
    CHECK(values.at("topics") == "Grace, Hope");
    CHECK(song_template_vars({}).at("words-by").empty());
}

TEST_CASE("A picker lists each songbook's tokens after songbooks", "[layout][overlay]")
{
    const auto names =
        token_names(ElementContext::Song, {"Hymnal", "Odd {book}", "Psalter"});
    const std::vector<std::string> expected{
        "song-title",
        "songbooks",
        "songbook-number:Hymnal",
        "tune:Hymnal",
        "songbook-number:Psalter",
        "tune:Psalter",
        "authors",
        "words-by",
        "music-by",
        "key",
        "written-key",
        "capo",
        "meter",
        "topics",
        "copyright",
        "ccli-number",
        "ccli-license",
        "current-verse",
        "current-verse-num",
        "current-verse-type",
        "current-verse-type-s",
        "current-verse-plays",
        "next-verse",
        "next-verse-num",
        "next-verse-type",
        "next-verse-type-s",
        "slide-num",
        "slide-count",
        "output-name",
        "organization-name",
        "alert-message",
    };
    CHECK(names == expected);
    CHECK(token_names(ElementContext::Titles, {"Hymnal", "Psalter"}) == expected);
}

TEST_CASE("The stage message takes its token's place as plain text", "[layout][overlay][message]")
{
    const auto lines = [](std::string_view markup, std::string_view message) {
        OverlayBox box;
        box.lines = seventhslide::model::parse_markup_lines(markup);
        seventhslide::layout::fill_message(box, message);
        return seventhslide::model::plain_text_lines(box.lines);
    };
    CHECK(lines("Now: {alert-message}!", "Slow down") == "Now: Slow down!");
    CHECK(lines("{alert-message} <b>{ Alert-Message }</b>", "Go") == "Go Go");
    // What was typed is neither markup nor a token.
    CHECK(lines("{alert-message}", "<b>{key}</b> {-alert-message} &amp;")
          == "<b>{key}</b> {-alert-message} &amp;");
    // With none up, a line it leaves blank goes, and a {-} one whatever else it says.
    CHECK(lines("Top\n{alert-message}\n\nEnd", "") == "Top\n\nEnd");
    CHECK(lines("Top\nNow: {-alert-message}\nNow: {alert-message}", "") == "Top\nNow: ");
    // Any other token is left as it is.
    CHECK(lines("{key} {tune:Hymnal}", "Go") == "{key} {tune:Hymnal}");

    // Its words take the token's own style, and each gap stays with its line.
    OverlayBox box;
    box.lines = seventhslide::model::parse_markup_lines("One\n{-alert-message}\n<i>{alert-message}</i> Two");
    box.gaps_above = {0, 7, 9};
    seventhslide::layout::fill_message(box, "");
    CHECK(box.gaps_above == std::vector<int>{0, 9});
    box.lines = seventhslide::model::parse_markup_lines("<i>{alert-message}</i> Two");
    seventhslide::layout::fill_message(box, "Go");
    REQUIRE(box.lines.at(0).size() == 2);
    CHECK(box.lines[0][0].text == "Go");
    CHECK(box.lines[0][0].style.italic);
}

TEST_CASE("A picker lists the tokens a design's own items fill", "[layout][overlay]")
{
    const std::vector<std::string> expected{
        "reference",
        "book",
        "chapter",
        "verses",
        "verse-start",
        "verse-end",
        "version",
        "current-verse",
        "current-verse-num",
        "current-verse-type",
        "current-verse-type-s",
        "next-verse",
        "next-verse-num",
        "next-verse-type",
        "next-verse-type-s",
        "slide-num",
        "slide-count",
        "output-name",
        "organization-name",
        "alert-message",
    };
    CHECK(token_names(ElementContext::Bible, {"Hymnal"}) == expected);
    CHECK(token_names(ElementContext::Image, {"Hymnal"})
          == std::vector<std::string>{"media-title", "slide-num", "slide-count", "output-name",
                                      "organization-name", "alert-message"});
    CHECK(token_names(ElementContext::Video, {"Hymnal"})
          == std::vector<std::string>{"media-title", "output-name", "organization-name",
                                      "alert-message"});
    // One not listed is known all the same: it fills with nothing, where a
    // token of no value at all stays as written.
    const auto pool = value_pool({});
    CHECK(filled_lines("{ref}{shows-copyright}{no-such}", pool) == "{no-such}");
}

TEST_CASE("A blank line keeps its place and its paragraph's settings", "[layout][overlay]")
{
    const std::map<std::string, std::string> values{{"key", ""}, {"song-title", "Hymn"}};
    CHECK(filled_lines("\n{song-title}\n{key}\n", values) == "\nHymn\n\n");
    CHECK(filled_lines("{-key}\n{song-title}", values) == "Hymn");

    const auto lines =
        fill_tokens(seventhslide::model::parse_markup_lines("<p=line:200>{key}"), values);
    REQUIRE(lines.size() == 1);
    REQUIRE(lines[0].size() == 1);
    CHECK(lines[0][0].style.line.line_pct == 200);
}

TEST_CASE("A title design's scene matches the golden fixture, and a box left blank goes",
          "[layout][overlay]")
{
    const auto doc = load_json(fixtures_dir("layout") / "overlays.expected.json");
    for (const char* name : {"title_scene", "empty_scene"}) {
        INFO(name);
        const auto& c = doc.at(name);
        const auto vars = c.value("song_vars", json::object());
        CHECK(build_overlay_scene(boxes_from_json(c.at("boxes")), tokens_with(vars)).boxes
              == boxes_from_json(c.at("scene").at("boxes")));
    }
}
