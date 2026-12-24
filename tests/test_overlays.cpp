#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "fixture_files.hpp"

#include <seventhslide/layout/overlays.hpp>
#include <seventhslide/layout/word_wrap.hpp>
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
using seventhslide::layout::OverlayScene;
using seventhslide::model::RichLine;
using seventhslide::model::TextSpan;
using seventhslide::model::plain_text;
using seventhslide::layout::song_template_vars;
using seventhslide::layout::build_overlay_scene;
using seventhslide::layout::substitute_variables;
using seventhslide::layout::token_key;
using seventhslide::theme::ElementContext;
using seventhslide::theme::token_names;
using seventhslide::theme::value_pool;

namespace {

using seventhslide::test::fixtures_dir;
using seventhslide::test::load_json;

TextSpan span_from_json(const json& src)
{
    TextSpan sp;
    sp.text = src.value("text", "");
    sp.style.size_pct = src.value("scale", 100);
    sp.style.bold = src.value("bold", false);
    sp.style.italic = src.value("italic", false);
    sp.style.underline = src.value("underline", false);
    sp.style.color = src.value("color", "");
    return sp;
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
    b.letter_spacing = j.value("letter_spacing", 0.0);
    for (const auto& lj : j.value("lines", json::array())) {
        RichLine ln;
        if (lj.is_string()) {
            ln.push_back(span_from_json(json{{"text", lj.get<std::string>()}}));
        } else if (lj.value("spans", json::array()).empty()) {
            ln.push_back(span_from_json(lj));
        } else {
            for (const auto& sj : lj.at("spans")) {
                ln.push_back(span_from_json(sj));
            }
        }
        b.lines.push_back(std::move(ln));
    }
    return b;
}

/// ``text``'s lines with their tokens filled from ``values``, as a box shows them.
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

void require_scene_eq(const OverlayScene& scene, const json& expected)
{
    REQUIRE(scene.boxes.size() == expected.at("boxes").size());
    for (std::size_t i = 0; i < scene.boxes.size(); ++i) {
        const auto& b = scene.boxes[i];
        const auto& ej = expected.at("boxes")[i];
        REQUIRE(b.x == Catch::Approx(ej.at("x").get<double>()));
        REQUIRE(b.y == Catch::Approx(ej.at("y").get<double>()));
        REQUIRE(b.w == Catch::Approx(ej.at("w").get<double>()));
        REQUIRE(b.h == Catch::Approx(ej.at("h").get<double>()));
        REQUIRE(b.font_family == ej.at("font_family").get<std::string>());
        REQUIRE(b.font_size == ej.at("font_size").get<int>());
        REQUIRE(b.font_color == ej.at("font_color").get<std::string>());
        REQUIRE(b.text_align == ej.at("text_align").get<std::string>());
        REQUIRE(b.vertical_align == ej.at("vertical_align").get<std::string>());
        REQUIRE(b.line_height == Catch::Approx(ej.at("line_height").get<double>()));
        REQUIRE(b.line_gap == ej.at("line_gap").get<int>());
        REQUIRE(b.lines.size() == ej.at("lines").size());
        for (std::size_t li = 0; li < b.lines.size(); ++li) {
            const auto& ln = b.lines[li];
            const auto& el = ej.at("lines")[li];
            REQUIRE(plain_text(ln) == el.at("text").get<std::string>());
            REQUIRE_FALSE(ln.empty());
            const auto& st = ln.front().style;
            REQUIRE(st.size_pct == el.at("scale").get<int>());
            REQUIRE(st.bold == el.at("bold").get<bool>());
            REQUIRE(st.italic == el.at("italic").get<bool>());
            REQUIRE(st.underline == el.value("underline", false));
            REQUIRE(st.color == el.at("color").get<std::string>());
        }
    }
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
        REQUIRE(substitute_variables(c.at("text").get<std::string>(),
                                     tokens_with(c.at("song_vars")))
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
    seventhslide::model::Song song;
    song.title = "Amazing Grace";
    song.meter = "CM";
    song.songbooks = {{"Seventh-day Adventist Hymnal", "108", "Amazing Grace"},
                      {"The United Methodist Hymnal", "378", "New Britain"},
                      {"Seventh-day Adventist Hymnal", "999", "Wrong"},
                      {{}, {}, "Tune alone"}};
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
    seventhslide::model::Song song;
    song.title = "It Is Well";
    song.key = "C";
    song.transpose = 3;
    song.capo = 1;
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
    seventhslide::model::Song song;
    song.authors = {{"Ada", {{"words", {}}}}, {"Bob", {{"music", {}}, {"words", {}}}}, "Cy"};
    song.topics = {"Grace", "Hope"};
    const auto values = song_template_vars(song);
    CHECK(values.at("authors") == "Ada, Bob, Cy");
    CHECK(values.at("words-by") == "Ada, Bob");
    CHECK(values.at("music-by") == "Bob");
    CHECK(values.at("topics") == "Grace, Hope");
    CHECK(song_template_vars({}).at("words-by").empty());
}

TEST_CASE("A key filled into a title keeps its case", "[layout][overlay][case]")
{
    OverlayBox tpl;
    tpl.text_case = seventhslide::canvas::TextCase::Upper;
    tpl.lines.push_back({seventhslide::model::TextSpan{"{song-title} in {key}", {}}});
    const auto scene = build_overlay_scene({tpl}, {{"song-title", "It Is Well"}, {"key", "Bb"}});
    REQUIRE(scene.boxes.size() == 1);
    const auto& line = scene.boxes[0].lines.at(0);
    REQUIRE(line.size() == 2);
    CHECK(line[0].text == "It Is Well in ");
    CHECK_FALSE(line[0].style.keep_case);
    CHECK(line[1].text == "Bb");
    CHECK(line[1].style.keep_case);

    // Measured and drawn as written, while the rest of the box is in capitals.
    seventhslide::layout::FontStyle box_font;
    box_font.text_case = seventhslide::canvas::TextCase::Upper;
    CHECK(seventhslide::layout::span_font_style(box_font, line[0].style).text_case
          == seventhslide::canvas::TextCase::Upper);
    CHECK(seventhslide::layout::span_font_style(box_font, line[1].style).text_case
          == seventhslide::canvas::TextCase::None);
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
        std::vector<std::string> out;
        for (const auto& line : box.lines) {
            out.push_back(seventhslide::model::plain_text(line));
        }
        return out;
    };
    using Lines = std::vector<std::string>;
    CHECK(lines("Now: {alert-message}!", "Slow down") == Lines{"Now: Slow down!"});
    CHECK(lines("{alert-message} <b>{ Alert-Message }</b>", "Go") == Lines{"Go Go"});
    // What was typed is neither markup nor a token.
    CHECK(lines("{alert-message}", "<b>{key}</b> {-alert-message} &amp;")
          == Lines{"<b>{key}</b> {-alert-message} &amp;"});
    // With none up, a line it leaves blank goes, and a {-} one whatever else it says.
    CHECK(lines("Top\n{alert-message}\n\nEnd", "") == Lines{"Top", "", "End"});
    CHECK(lines("Top\nNow: {-alert-message}\nNow: {alert-message}", "") == Lines{"Top", "Now: "});
    // Any other token is left as it is.
    CHECK(lines("{key} {tune:Hymnal}", "Go") == Lines{"{key} {tune:Hymnal}"});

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
        "alert-message",
    };
    CHECK(token_names(ElementContext::Bible, {"Hymnal"}) == expected);
    CHECK(token_names(ElementContext::Image, {"Hymnal"})
          == std::vector<std::string>{"media-title", "slide-num", "slide-count", "output-name",
                                      "alert-message"});
    CHECK(token_names(ElementContext::Video, {"Hymnal"})
          == std::vector<std::string>{"media-title", "output-name", "alert-message"});
    // One not listed is known all the same: it fills with nothing, where a
    // token of no value at all stays as written.
    const auto pool = value_pool({});
    CHECK(substitute_variables("{ref}{shows-copyright}{no-such}", pool) == "{no-such}");
}

TEST_CASE("A blank first line keeps its place", "[layout][overlay]")
{
    CHECK(substitute_variables("\n{song-title}", {{"song-title", "Hymn"}}) == "\nHymn");
    CHECK(substitute_variables("{-key}\n{song-title}", {{"key", ""}, {"song-title", "Hymn"}})
          == "Hymn");
}

TEST_CASE("A title design's scene matches the golden fixture", "[layout][overlay]")
{
    const auto doc = load_json(fixtures_dir("layout") / "overlays.expected.json");
    const auto& c = doc.at("title_scene");
    std::vector<OverlayBox> boxes;
    for (const auto& b : c.at("boxes")) {
        boxes.push_back(box_from_json(b));
    }
    const auto scene = build_overlay_scene(boxes, tokens_with(c.at("song_vars")));
    require_scene_eq(scene, c.at("scene"));
}

TEST_CASE("empty overlay when tokens missing", "[layout][overlay]")
{
    const auto doc = load_json(fixtures_dir("layout") / "overlays.expected.json");
    const auto& c = doc.at("empty_scene");
    std::vector<OverlayBox> boxes;
    for (const auto& b : c.at("boxes")) {
        boxes.push_back(box_from_json(b));
    }
    const auto scene = build_overlay_scene(boxes, value_pool({}));
    require_scene_eq(scene, c.at("scene"));
    REQUIRE(scene.empty());
}

TEST_CASE("overlay scene copies underline from lines and spans", "[layout][overlay]")
{
    OverlayBox box;
    box.w = 200;
    box.h = 80;
    RichLine whole{span_from_json(json{{"text", "All"}, {"underline", true}})};
    RichLine mixed{span_from_json(json{{"text", "Hi "}}),
                   span_from_json(json{{"text", "there"}, {"underline", true}})};
    box.lines = {std::move(whole), std::move(mixed)};

    const auto scene = build_overlay_scene({box}, {});
    REQUIRE(scene.boxes.size() == 1);
    REQUIRE(scene.boxes[0].lines.size() == 2);
    REQUIRE(scene.boxes[0].lines[0].size() == 1);
    REQUIRE(scene.boxes[0].lines[0][0].style.underline);
    REQUIRE(scene.boxes[0].lines[1].size() == 2);
    REQUIRE_FALSE(scene.boxes[0].lines[1][0].style.underline);
    REQUIRE(scene.boxes[0].lines[1][1].style.underline);
}
