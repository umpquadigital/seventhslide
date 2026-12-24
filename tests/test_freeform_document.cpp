#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "freeform_test_helpers.hpp"
#include <seventhslide/freeform/document.hpp>
#include <seventhslide/freeform/doc_edit.hpp>
#include <seventhslide/freeform/limits.hpp>
#include <seventhslide/freeform/media_refs.hpp>
#include <seventhslide/geom/canvas.hpp>
#include <seventhslide/freeform/tokens.hpp>
#include <seventhslide/model/content.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <map>
#include <string>
#include <utility>
#include <vector>

using seventhslide::freeform::Document;
using seventhslide::freeform::IndicatorFallback;
using seventhslide::freeform::ListRowKind;
using seventhslide::freeform::ObjectType;
using seventhslide::freeform::SlideBackgroundKind;
using seventhslide::test::add_object;
using seventhslide::test::load_doc;
using seventhslide::freeform::can_disable_line_control;
using seventhslide::freeform::can_delete_cue;
using seventhslide::freeform::collect_field_names;
using seventhslide::freeform::collect_document_tokens;
using seventhslide::freeform::count_field_usage;
using seventhslide::freeform::make_shape_object;
using seventhslide::freeform::deck_list_rows;
using seventhslide::freeform::delete_cue;
using seventhslide::freeform::delete_slide;
using seventhslide::freeform::document_refusal;
using seventhslide::freeform::duplicate_slide;
using seventhslide::freeform::insert_cue;
using seventhslide::freeform::insert_slide;
using seventhslide::freeform::is_valid_field_name;
using seventhslide::freeform::make_document;
using seventhslide::freeform::make_clock_object;
using seventhslide::freeform::make_indicator_object;
using seventhslide::freeform::make_table_object;
using seventhslide::freeform::make_text_object;
using seventhslide::freeform::normalize;
using seventhslide::freeform::place_slide_thumb;
using seventhslide::freeform::prune_invalid_fields;
using seventhslide::freeform::substitute_fields;
using seventhslide::freeform::rewrite_field_token;
using seventhslide::freeform::reorder_slides;
using seventhslide::freeform::load_document;
using seventhslide::freeform::sanitize_field_name;
using seventhslide::freeform::set_cue_verse;
using seventhslide::freeform::set_line_control;
using seventhslide::test::validate;

TEST_CASE("field names: lowercase, no spaces, max 28", "[freeform][tokens]")
{
    REQUIRE(is_valid_field_name("title"));
    REQUIRE(is_valid_field_name("a"));
    REQUIRE(is_valid_field_name("song-title_1"));
    REQUIRE(is_valid_field_name(std::string(28, 'a')));
    REQUIRE_FALSE(is_valid_field_name(""));
    REQUIRE_FALSE(is_valid_field_name("Title"));
    REQUIRE_FALSE(is_valid_field_name("has space"));
    REQUIRE_FALSE(is_valid_field_name("1abc"));
    REQUIRE_FALSE(is_valid_field_name(std::string(29, 'a')));
}

TEST_CASE("Document tokens skip illegal braces", "[freeform][tokens]")
{
    auto doc = make_document("x", {"out-main"});
    seventhslide::freeform::Object text;
    text.text = "{title} {Title} {has space} {-subtitle} {ok}";
    doc.decks[0].slides[0].objects.push_back(text);
    const auto hits = collect_document_tokens(doc);
    REQUIRE(hits.size() == 3);
    REQUIRE(hits[0].name == "title");
    REQUIRE_FALSE(hits[0].hide_line_if_empty);
    REQUIRE(hits[1].name == "subtitle");
    REQUIRE(hits[1].hide_line_if_empty);
    REQUIRE(hits[2].name == "ok");
}

TEST_CASE("JSON round-trip is semantically equal", "[freeform][document]")
{
    const auto original = load_doc("simple_two_outputs.json");
    const auto again = Document::from_json(original.to_json());
    REQUIRE(again.name == original.name);
    REQUIRE(again.line_control == original.line_control);
    REQUIRE(again.fields.at("title") == "Sunday Worship");
    REQUIRE(again.decks.size() == 2);
    REQUIRE(again.decks[0].slides.size() == 3);
    REQUIRE(again.decks[0].slides[0].objects[0].text == "{title}");
    REQUIRE(again.decks[1].output_id == "out-lt");
    REQUIRE(again.decks[1].slides[2].objects[0].text == "LT slot 3");
}

TEST_CASE("visit_document_media names every file, in the model and in the stored JSON",
          "[freeform][document][media]")
{
    using seventhslide::canvas::MediaRefKind;
    auto doc = seventhslide::freeform::make_document("Promo", {"out-a", "out-b"});
    seventhslide::freeform::Object picture;
    picture.type = ObjectType::Image;
    picture.filename = "one.png";
    REQUIRE(add_object(doc, "out-a", 0, picture));
    // A text box's filename names nothing: only an image object places a file.
    seventhslide::freeform::Object text;
    text.type = ObjectType::Text;
    text.filename = "stray.png";
    REQUIRE(add_object(doc, "out-a", 0, text));
    doc.decks[1].slides[0].background.kind = SlideBackgroundKind::Image;
    doc.decks[1].slides[0].background.image = "/static/images/two.png";
    // A colour background's leftover image name is not a file it shows.
    doc.decks[0].slides[0].background.kind = SlideBackgroundKind::Color;
    doc.decks[0].slides[0].background.image = "old.png";

    std::vector<std::string> typed;
    seventhslide::freeform::visit_document_media(std::as_const(doc), [&](const std::string& path,
                                                                        MediaRefKind kind) {
        REQUIRE(kind == MediaRefKind::Picture);
        typed.push_back(path);
    });
    REQUIRE(typed == std::vector<std::string>{"one.png", "/static/images/two.png"});

    const nlohmann::json stored = doc.to_json();
    std::vector<std::string> json;
    seventhslide::freeform::visit_document_media(stored, [&](const nlohmann::json& path,
                                                             MediaRefKind) {
        json.push_back(path.get<std::string>());
    });
    REQUIRE(json == typed);

    // The stored walk can repoint what it finds.
    nlohmann::json rewritten = stored;
    seventhslide::freeform::visit_document_media(rewritten, [](nlohmann::json& path, MediaRefKind) {
        path = "moved/" + path.get<std::string>();
    });
    const auto again = Document::from_json(rewritten);
    REQUIRE(again.decks[0].slides[0].objects[0].filename == "moved/one.png");
    REQUIRE(again.decks[1].slides[0].background.image == "moved//static/images/two.png");
}

TEST_CASE("a slide's speaker notes are stored only when there are any", "[freeform][document][notes]")
{
    auto doc = seventhslide::freeform::make_document("x", {"out-main"});
    nlohmann::json bare = doc.to_json();
    CHECK_FALSE(bare["decks"][0]["slides"][0].contains("notes"));
    doc.decks[0].slides[0].notes = "Pause here for the offering.";
    const nlohmann::json j = doc.to_json();
    CHECK(j["decks"][0]["slides"][0]["notes"] == "Pause here for the offering.");
    const auto again = Document::from_json(j);
    CHECK(again.decks[0].slides[0].notes == "Pause here for the offering.");
    CHECK(again == doc);
}

TEST_CASE("every file field in the object table is one to_json writes", "[freeform][document][media]")
{
    // The table in canvas/media_refs.hpp is what the database walks; an
    // object part that holds a file and is not in it would be missed when a
    // file is deleted or renamed. Each row: a file set through the model is
    // found again in the object's JSON.
    for (const auto& field : seventhslide::canvas::k_object_media_fields) {
        seventhslide::freeform::Object obj;
        obj.type = seventhslide::freeform::object_type_from_string(field.type);
        if (field.key == "fill_picture") {
            obj.fill.kind = seventhslide::canvas::FillKind::Picture;
        }
        int set = 0;
        seventhslide::freeform::visit_media(obj, [&](std::string& path, seventhslide::canvas::MediaRefKind) {
            path = "file-" + std::to_string(set++);
        });
        REQUIRE(set > 0);
        nlohmann::json j;
        seventhslide::freeform::to_json(j, obj);
        std::vector<std::string> found;
        seventhslide::canvas::visit_object_media(std::as_const(j), [&](const nlohmann::json& path,
                                                                       seventhslide::canvas::MediaRefKind) {
            found.push_back(path.get<std::string>());
        });
        REQUIRE(found.size() == static_cast<std::size_t>(set));
        REQUIRE(found.front() == "file-0");
    }
}

TEST_CASE("A fill that is not a picture stores, reads and names no picture", "[freeform][document][media]")
{
    namespace cv = seventhslide::canvas;
    const auto named = [](auto& obj) {
        int n = 0;
        seventhslide::freeform::visit_media(obj, [&n](auto&, cv::MediaRefKind) { ++n; });
        return n;
    };
    const auto named_stored = [](const nlohmann::json& obj) {
        int n = 0;
        cv::visit_object_media(obj, [&n](const nlohmann::json&, cv::MediaRefKind) { ++n; });
        return n;
    };

    seventhslide::freeform::Object box;
    box.type = ObjectType::Text;
    box.fill.color = "#123456";
    box.fill.picture = {.file = "old.png", .fit = "fill"};
    CHECK(named(box) == 0);
    nlohmann::json j;
    seventhslide::freeform::to_json(j, box);
    CHECK_FALSE(j.contains("fill_picture"));

    // Stored with one, by a solid fill (its kind left out), none or a
    // gradient: read without it, and walked past.
    for (const char* kind : {"", "solid", "none", "gradient"}) {
        INFO(kind);
        nlohmann::json stored = {{"id", "o1"},
                                 {"type", "text"},
                                 {"fill", "#123456"},
                                 {"fill_picture", {{"file", "old.png"}, {"fit", "fill"}}}};
        if (*kind != '\0') {
            stored["fill_kind"] = kind;
        }
        seventhslide::freeform::Object read;
        seventhslide::freeform::from_json(stored, read);
        CHECK(read.fill.picture == cv::PictureFill{});
        CHECK(named_stored(stored) == 0);
    }

    // A picture fill keeps and names its picture.
    const nlohmann::json picture = {{"id", "o1"},
                                    {"type", "text"},
                                    {"fill_kind", "picture"},
                                    {"fill_picture", {{"file", "new.png"}, {"fit", "fill"}}}};
    seventhslide::freeform::Object read;
    seventhslide::freeform::from_json(picture, read);
    CHECK(read.fill.picture.file == "new.png");
    CHECK(read.fill.picture.fit == "fill");
    CHECK(named(read) == 1);
    CHECK(named_stored(picture) == 1);
}

TEST_CASE("an object's parts round-trip and are stored only when set", "[freeform][document][parts]")
{
    namespace cv = seventhslide::canvas;
    seventhslide::freeform::Object text;
    text.type = ObjectType::Text;
    text.id = "o1";
    nlohmann::json plain;
    seventhslide::freeform::to_json(plain, text);
    // A text box with nothing set stores the keys it always has and no part.
    for (const char* key : {"fill", "stroke", "stroke_width", "fill_kind", "gradient",
                            "fill_picture", "line_dash", "effects", "paragraph", "picture",
                            "video", "table", "link", "name"}) {
        INFO(key);
        CHECK_FALSE(plain.contains(key));
    }
    seventhslide::freeform::Object read;
    seventhslide::freeform::from_json(plain, read);
    CHECK(read.fill.color.empty());
    CHECK(read.line.color.empty());

    // A stored shape without a fill kind is solid, as every shape was.
    nlohmann::json shape_json = {{"id", "s"}, {"type", "shape"}, {"fill", "#ff0000"}};
    seventhslide::freeform::from_json(shape_json, read);
    CHECK(read.fill.kind == cv::FillKind::Solid);
    CHECK(read.fill.color == "#ff0000");

    // A name an older document gave a box is let go.
    nlohmann::json named = {{"id", "n"}, {"type", "text"}, {"name", "Title line"}};
    seventhslide::freeform::from_json(named, read);
    nlohmann::json resaved;
    seventhslide::freeform::to_json(resaved, read);
    CHECK_FALSE(resaved.contains("name"));

    text.fill.kind = cv::FillKind::Gradient;
    text.fill.gradient = {.kind = cv::GradientKind::Radial,
                          .angle = 30,
                          .stops = {{0, "#000000"}, {1, "#ffffff"}}};
    text.line = {.color = "#00ff00", .width = 3, .dash = cv::LineDash::DashDot,
                 .start = cv::LineEnd::Arrow, .end = cv::LineEnd::Dot};
    text.effects.shadow = {.on = true, .color = "#ff000000", .blur = 4, .distance = 2, .angle = 90};
    text.effects.glow = {.on = true, .color = "#ffff00ff", .size = 12};
    text.effects.soft_edge = 5;
    text.effects.text_outline = {.color = "#123456", .width = 2};
    text.effects.text_shadow.on = true;
    text.paragraph = {.bullets = cv::Bullets::Number,
                      .space_before = 4,
                      .space_after = 6,
                      .indent = 20,
                      .shrink_to_fit = true,
                      .grow_to_fit = true,
                      .margins = {.left = 1, .top = 2, .right = 3, .bottom = 4},
                      .columns = 2,
                      .column_gap = 30};
    nlohmann::json j;
    seventhslide::freeform::to_json(j, text);
    seventhslide::freeform::from_json(j, read);
    CHECK(read == text);
    CHECK(j.at("fill_kind") == "gradient");
    CHECK(j.at("line_dash") == "dash_dot");
    // A deck saved while objects could be links reads as if they never were.
    j["link"] = {{"kind", "slide"}, {"slide_id", "s7"}};
    seventhslide::freeform::from_json(j, read);
    CHECK(read == text);

    seventhslide::freeform::Object filled = text;
    filled.fill.kind = cv::FillKind::Picture;
    filled.fill.picture = {.file = "paper.png", .fit = "fill", .crop = {.left = 0.1, .bottom = 0.2}};
    seventhslide::freeform::to_json(j, filled);
    seventhslide::freeform::from_json(j, read);
    CHECK(read == filled);

    seventhslide::freeform::Object picture;
    picture.type = ObjectType::Image;
    picture.filename = "a.png";
    picture.picture = {.crop = {.top = 0.25}, .recolor = cv::Recolor::Tint, .tint = "#8040c0",
                       .transparency = 0.5};
    seventhslide::freeform::to_json(j, picture);
    seventhslide::freeform::from_json(j, read);
    CHECK(read == picture);

    seventhslide::freeform::Object video;
    video.type = ObjectType::Video;
    video.filename = "clip.mp4";
    video.video = {.start = cv::VideoStart::OnClick, .loop = true, .mute = true, .poster = "p.png"};
    seventhslide::freeform::to_json(j, video);
    CHECK(j.at("type") == "video");
    seventhslide::freeform::from_json(j, read);
    CHECK(read == video);

    seventhslide::freeform::Object table;
    table.type = ObjectType::Table;
    table.table = {.rows = 2, .columns = 2, .cells = {"a", "b", "c", "d"}, .border_color = "#888888",
                   .border_width = 2, .header = true, .banding = true};
    seventhslide::freeform::to_json(j, table);
    seventhslide::freeform::from_json(j, read);
    CHECK(read == table);

    seventhslide::freeform::Object clock;
    clock.type = ObjectType::Clock;
    clock.clock_mode = cv::ClockMode::Countdown;
    seventhslide::freeform::to_json(j, clock);
    CHECK(j.at("clock_mode") == "countdown");
    CHECK_FALSE(j.contains("clock_timer"));
    seventhslide::freeform::from_json(j, read);
    CHECK(read == clock);

    clock.clock_mode = cv::ClockMode::Timer;
    clock.clock_timer = {.follows = cv::ClockFollows::Service, .name = "Sermon", .at_end = cv::ClockEnd::Hide,
                         .over_color = "#0000ff"};
    seventhslide::freeform::to_json(j, clock);
    CHECK(j.at("clock_mode") == "timer");
    seventhslide::freeform::from_json(j, read);
    CHECK(read == clock);
}

TEST_CASE("mapping an object carries every pixel size its parts hold", "[freeform][document][parts]")
{
    namespace cv = seventhslide::canvas;
    // A table: it holds every part that has a size, the border included.
    seventhslide::freeform::Object obj;
    obj.type = ObjectType::Table;
    obj.x = 100;
    obj.w = 200;
    obj.line.color = "#ffffff";
    obj.line.width = 4;
    obj.effects.shadow.on = true;
    obj.effects.shadow.blur = 8;
    obj.effects.shadow.distance = 6;
    obj.effects.glow.on = true;
    obj.effects.glow.size = 10;
    obj.effects.soft_edge = 2;
    obj.effects.text_outline.width = 3;
    obj.paragraph.indent = 20;
    obj.paragraph.margins.right = 12;
    obj.paragraph.column_gap = 30;
    obj.table.rows = 1;
    obj.table.columns = 1;
    obj.table.cells = {""};
    obj.table.border_width = 2;
    nlohmann::json stored;
    seventhslide::freeform::to_json(stored, obj);
    // Twice the size each way: every length doubles.
    const auto mapping = seventhslide::geom::CanvasMapping::stretch({960, 540}, {1920, 1080});
    seventhslide::freeform::map_object(obj, mapping);
    CHECK(obj.x == 200);
    CHECK(obj.line.width == 8);
    CHECK(obj.effects.shadow.blur == 16);
    CHECK(obj.effects.shadow.distance == 12);
    CHECK(obj.effects.glow.size == 20);
    CHECK(obj.effects.soft_edge == 4);
    CHECK(obj.effects.text_outline.width == 6);
    CHECK(obj.paragraph.indent == 40);
    CHECK(obj.paragraph.margins.right == 24);
    CHECK(obj.paragraph.column_gap == 60);
    CHECK(obj.table.border_width == 4);
    // The stored form maps to the same object.
    seventhslide::freeform::map_object_json(stored, mapping);
    seventhslide::freeform::Object from_stored;
    seventhslide::freeform::from_json(stored, from_stored);
    CHECK(from_stored == obj);

    // A part that paints nothing keeps its sizes, as the stored form, which
    // leaves it out, cannot map them.
    seventhslide::freeform::Object quiet;
    quiet.type = ObjectType::Text;
    nlohmann::json quiet_stored;
    seventhslide::freeform::to_json(quiet_stored, quiet);
    seventhslide::freeform::map_object(quiet, mapping);
    seventhslide::freeform::map_object_json(quiet_stored, mapping);
    seventhslide::freeform::Object quiet_read;
    seventhslide::freeform::from_json(quiet_stored, quiet_read);
    CHECK(quiet_read == quiet);
    CHECK(quiet.line.width == 2.0);
    CHECK(quiet.effects.shadow.blur == 8);
}

TEST_CASE("cue verse type round-trips and insert inherits", "[freeform][document]")
{
    auto doc = make_document("x", {"out-main"});
    REQUIRE(set_line_control(doc, true));
    REQUIRE(doc.cues.size() == 1);
    REQUIRE(set_cue_verse(doc, 0, "verse", 2));
    REQUIRE(doc.cues[0].verse_type == "Verse");
    REQUIRE(doc.cues[0].verse_number == 2);
    const auto json = doc.to_json();
    REQUIRE(json.at("cues").at(0).at("verse_type") == "Verse");
    REQUIRE(json.at("cues").at(0).at("verse_number") == 2);
    const auto again = Document::from_json(json);
    REQUIRE(again.cues[0].verse_type == "Verse");
    REQUIRE(again.cues[0].verse_number == 2);

    REQUIRE(insert_cue(doc, 1, "next"));
    REQUIRE(doc.cues[1].verse_type == "Verse");
    REQUIRE(doc.cues[1].verse_number == 2);
    REQUIRE(set_cue_verse(doc, 1, "", 9));
    REQUIRE(doc.cues[1].verse_type.empty());
    REQUIRE_FALSE(doc.to_json().at("cues").at(1).contains("verse_type"));
}

namespace {

[[nodiscard]] std::vector<int> sections_of(const Document& doc)
{
    return seventhslide::freeform::cue_sections(doc.cues).cue_section;
}

/// A line-control document of one cue per ``labels`` entry (verse type and
/// number), cue ``i`` with id ``c<i+1>`` on slide ``line_to_slide[i]``.
[[nodiscard]] Document labelled(const std::vector<std::pair<std::string, int>>& labels,
                                const std::vector<int>& line_to_slide)
{
    nlohmann::json cues = nlohmann::json::array();
    for (std::size_t i = 0; i < labels.size(); ++i) {
        cues.push_back({{"id", "c" + std::to_string(i + 1)},
                        {"text", "line " + std::to_string(i + 1)},
                        {"verse_type", labels[i].first},
                        {"verse_number", labels[i].second}});
    }
    nlohmann::json slides = nlohmann::json::array();
    const int count = line_to_slide.empty() ? 0 : *std::ranges::max_element(line_to_slide) + 1;
    for (int i = 0; i < count; ++i) {
        slides.push_back({{"id", "s" + std::to_string(i + 1)}, {"objects", nlohmann::json::array()}});
    }
    auto doc = Document::from_json({
        {"schema", "seventhslide.freeform"},
        {"schema_version", seventhslide::freeform::k_schema_version},
        {"name", "Sections"},
        {"line_control", true},
        {"next_id", 100},
        {"cues", cues},
        {"decks",
         {{{"output", "out-main"},
           {"canvas", {{"width", 1920}, {"height", 1080}}},
           {"line_to_slide", line_to_slide},
           {"slides", slides}}}},
    });
    normalize(doc);
    return doc;
}

/// Verse 3 twice running, two lines a slide: c3 starts the repeat.
[[nodiscard]] Document repeated_verse()
{
    auto doc = labelled({{"Verse", 3}, {"Verse", 3}, {"Verse", 3}, {"Verse", 3}}, {0, 0, 1, 1});
    REQUIRE(seventhslide::freeform::set_cue_section_start(doc, 2, true));
    normalize(doc);
    return doc;
}

}  // namespace

TEST_CASE("A cue marked section_start parts a verse played twice running", "[freeform][document][sections]")
{
    const auto doc = repeated_verse();
    const auto sections = seventhslide::freeform::cue_sections(doc.cues);
    CHECK(sections.codes == std::vector<std::string>{"v3", "v3"});
    CHECK(sections.cue_section == std::vector<int>{0, 0, 1, 1});

    // Stored only where it is set.
    const auto json = doc.to_json();
    CHECK(json.at("cues").at(2).at("section_start") == true);
    CHECK_FALSE(json.at("cues").at(1).contains("section_start"));
    CHECK(Document::from_json(json).cues == doc.cues);

    // Without the mark the run is one section, as before.
    auto merged = doc;
    REQUIRE(seventhslide::freeform::set_cue_section_start(merged, 2, false));
    CHECK(sections_of(merged) == std::vector<int>{0, 0, 0, 0});
}

TEST_CASE("Only a cue with the label of the cue before can start a section", "[freeform][document][sections]")
{
    using seventhslide::freeform::can_start_section;
    using seventhslide::freeform::set_cue_section_start;
    auto doc = repeated_verse();
    CHECK_FALSE(can_start_section(doc.cues, 0));
    CHECK(can_start_section(doc.cues, 1));
    CHECK_FALSE(set_cue_section_start(doc, 0, true));
    REQUIRE(set_cue_section_start(doc, 1, true));
    CHECK(sections_of(doc) == std::vector<int>{0, 1, 2, 2});

    // A change of label parts the cues anyway: the mark goes.
    REQUIRE(set_cue_verse(doc, 2, "Verse", 4));
    CHECK_FALSE(doc.cues[2].section_start);
    CHECK_FALSE(set_cue_section_start(doc, 2, true));
    CHECK(sections_of(doc) == std::vector<int>{0, 1, 2, 3});

    // Unlabeled lines are never parted: the indicator shows none of them.
    REQUIRE(set_cue_verse(doc, 0, "", 1));
    REQUIRE(set_cue_verse(doc, 1, "", 1));
    CHECK_FALSE(doc.cues[1].section_start);
    CHECK_FALSE(can_start_section(doc.cues, 1));

    // A stored mark that parts nothing is dropped on load.
    auto json = repeated_verse().to_json();
    json["cues"][0]["section_start"] = true;
    json["cues"][1]["verse_number"] = 5;
    json["cues"][1]["section_start"] = true;
    auto loaded = Document::from_json(json);
    normalize(loaded);
    CHECK_FALSE(loaded.cues[0].section_start);
    CHECK_FALSE(loaded.cues[1].section_start);
    CHECK(loaded.cues[2].section_start == false);  // after Verse 5, not Verse 3
}

TEST_CASE("Deleting the first line of a section leaves the next starting it", "[freeform][document][sections]")
{
    auto doc = repeated_verse();
    REQUIRE(insert_cue(doc, 4, "three"));
    REQUIRE(delete_cue(doc, 2));
    CHECK(doc.cues[2].id == "c4");
    CHECK(doc.cues[2].section_start);
    CHECK(sections_of(doc) == std::vector<int>{0, 0, 1, 1});
}

TEST_CASE("Deleting the section between a verse and its repeat keeps them apart", "[freeform][document][sections]")
{
    // V3 C1 | V3: the chorus goes, and V3 V3 stay two.
    auto doc = labelled({{"Verse", 3}, {"Chorus", 1}, {"Verse", 3}}, {0, 0, 1});
    REQUIRE(sections_of(doc) == std::vector<int>{0, 1, 2});
    REQUIRE(delete_cue(doc, 1));
    CHECK(doc.cues[1].id == "c3");
    CHECK(doc.cues[1].section_start);
    CHECK(sections_of(doc) == std::vector<int>{0, 1});

    // V1 C1 | V2: no repeat either side, so no mark.
    auto other = labelled({{"Verse", 1}, {"Chorus", 1}, {"Verse", 2}}, {0, 0, 1});
    REQUIRE(delete_cue(other, 1));
    CHECK_FALSE(other.cues[1].section_start);
    CHECK(sections_of(other) == std::vector<int>{0, 1});
}

TEST_CASE("Reordering a verse's own slides keeps it one section", "[freeform][document][sections]")
{
    // V1 | V2 V2 over two slides: swapping V2's slides is still V1 V2.
    auto doc = labelled({{"Verse", 1}, {"Verse", 1}, {"Verse", 2}, {"Verse", 2}, {"Verse", 2}, {"Verse", 2}},
                        {0, 0, 1, 1, 2, 2});
    REQUIRE(reorder_slides(doc, 2, 1, "out-main"));
    REQUIRE(doc.cues[2].id == "c5");
    REQUIRE(doc.cues[4].id == "c3");
    CHECK(sections_of(doc) == std::vector<int>{0, 0, 1, 1, 1, 1});
    for (const auto& cue : doc.cues) {
        CHECK_FALSE(cue.section_start);
    }

    // The first verse's two slides swapped: still one V1.
    auto first = labelled({{"Verse", 1}, {"Verse", 1}, {"Chorus", 1}}, {0, 1, 2});
    REQUIRE(reorder_slides(first, 1, 0, "out-main"));
    REQUIRE(first.cues[0].id == "c2");
    CHECK(sections_of(first) == std::vector<int>{0, 0, 1});
    CHECK_FALSE(first.cues[1].section_start);
}

TEST_CASE("A verse reordered next to its repeat stays a section of its own", "[freeform][document][sections]")
{
    auto doc = repeated_verse();
    REQUIRE(reorder_slides(doc, 1, 0, "out-main"));
    REQUIRE(doc.cues[0].id == "c3");
    CHECK_FALSE(doc.cues[0].section_start);
    CHECK(doc.cues[2].id == "c1");
    CHECK(doc.cues[2].section_start);
    CHECK(sections_of(doc) == std::vector<int>{0, 0, 1, 1});
}

TEST_CASE("A new table of many rows fits on the canvas", "[freeform]")
{
    auto doc = make_document("x", {"out-main"});
    for (const int rows : {1, 8, 20}) {
        INFO(rows << " rows");
        const auto table = make_table_object(doc, rows, 3, {1920, 1080});
        CHECK(table.table.rows == rows);
        CHECK(table.h <= 1080 * 0.9 + 1e-6);
        CHECK(table.y >= 0);
        CHECK(table.y + table.h <= 1080);
    }
    // Rows still take their share up to there.
    CHECK(make_table_object(doc, 2, 3, {1920, 1080}).h
          < make_table_object(doc, 4, 3, {1920, 1080}).h);
}

TEST_CASE("New indicators and clocks start on their kind's type", "[freeform]")
{
    auto doc = make_document("x", {"out-main"});
    const auto indicator = make_indicator_object(doc, {1920, 1080});
    CHECK(indicator.font_size == 30);
    CHECK(indicator.text_align == "left");
    CHECK(indicator.vertical_align == "top");
    CHECK(indicator.font_color == "#ffffff");
    CHECK(indicator.h == Catch::Approx(30 * 1.4));
    const auto clock = make_clock_object(doc, {1920, 1080});
    CHECK(clock.font_size == 48);
    CHECK(clock.text_align == "left");
    CHECK(clock.vertical_align == "top");
    CHECK(clock.font_color == "#ffffff");
    CHECK(clock.h == Catch::Approx(48 * 1.4));

    // Both span the canvas from x = 10, one line high: the indicator along
    // the bottom, the clock along the top.
    CHECK(indicator.type == ObjectType::Indicator);
    CHECK(clock.type == ObjectType::Clock);
    CHECK(indicator.id != clock.id);
    for (const auto* o : {&indicator, &clock}) {
        CHECK(o->x == Catch::Approx(10));
        CHECK(o->w == Catch::Approx(1910));
    }
    CHECK(indicator.y == Catch::Approx(1000));
    CHECK(clock.y == Catch::Approx(10));
    CHECK(indicator.indicator_fallback == IndicatorFallback::Slide);
    CHECK_FALSE(clock.clock_24h);
    CHECK_FALSE(clock.clock_seconds);
}

TEST_CASE("Text indicator and clock objects store their typeface and only their own flags",
          "[freeform][document]")
{
    auto doc = make_document("x", {"out-main"});
    REQUIRE(add_object(doc, "out-main", 0, make_text_object(doc, {1920, 1080})));
    REQUIRE(add_object(doc, "out-main", 0, make_indicator_object(doc, {1920, 1080})));
    REQUIRE(add_object(doc, "out-main", 0, make_clock_object(doc, {1920, 1080})));
    const auto json = doc.to_json();
    const auto& objects = json.at("decks").at(0).at("slides").at(0).at("objects");
    REQUIRE(objects.size() == 3);
    for (const auto& o : objects) {
        INFO(o.at("type").get<std::string>());
        for (const char* key : {"font_family", "font_size", "font_color", "text_align",
                                "vertical_align"}) {
            CHECK(o.contains(key));
        }
    }
    const auto& text = objects.at(0);
    const auto& indicator = objects.at(1);
    const auto& clock = objects.at(2);
    for (const char* key : {"bold", "italic", "underline", "line_height", "line_gap", "letter_spacing"}) {
        CHECK(text.contains(key));
    }
    // An indicator has no weight or slant of its own; a clock paints both.
    CHECK_FALSE(indicator.contains("bold"));
    CHECK_FALSE(indicator.contains("italic"));
    CHECK(clock.contains("bold"));
    CHECK(clock.contains("italic"));
    CHECK_FALSE(clock.contains("underline"));
    CHECK(indicator.contains("indicator_fallback"));
    CHECK_FALSE(clock.contains("indicator_fallback"));
}

TEST_CASE("indicator object json round-trips without baked text", "[freeform][document]")
{
    auto doc = make_document("x", {"out-main"});
    auto obj = make_indicator_object(doc, {1920, 1080});
    obj.font_size = 36;
    obj.indicator_fallback = IndicatorFallback::Blank;
    REQUIRE(add_object(doc, "out-main", 0, std::move(obj)));
    const auto json = doc.to_json();
    const auto& jobj = json.at("decks").at(0).at("slides").at(0).at("objects").at(0);
    REQUIRE(jobj.at("type") == "indicator");
    REQUIRE(jobj.at("indicator_fallback") == "blank");
    REQUIRE_FALSE(jobj.contains("text"));
    const auto again = Document::from_json(json);
    REQUIRE(again.decks[0].slides[0].objects[0].type == ObjectType::Indicator);
    REQUIRE(again.decks[0].slides[0].objects[0].font_size == 36);
    REQUIRE(again.decks[0].slides[0].objects[0].indicator_fallback == IndicatorFallback::Blank);
    REQUIRE(again.decks[0].slides[0].objects[0].text.empty());
}

TEST_CASE("indicator gap is stored only when set and read back in range", "[freeform][document]")
{
    auto doc = make_document("x", {"out-main"});
    REQUIRE(add_object(doc, "out-main", 0, make_indicator_object(doc, {1920, 1080})));
    auto json = doc.to_json();
    const auto stored_object = [](nlohmann::json& j, std::size_t i) -> nlohmann::json& {
        return j.at("decks").at(0).at("slides").at(0).at("objects").at(i);
    };
    const auto read_gap = [](const nlohmann::json& j) {
        return Document::from_json(j).decks[0].slides[0].objects[0].indicator_gap;
    };
    // The default is how every indicator already looks; nothing to write.
    CHECK_FALSE(stored_object(json, 0).contains("indicator_gap"));
    CHECK(read_gap(json) == 1.0);

    doc.decks[0].slides[0].objects[0].indicator_gap = 0.6;
    json = doc.to_json();
    CHECK(stored_object(json, 0).at("indicator_gap") == 0.6);
    CHECK(read_gap(json) == 0.6);

    stored_object(json, 0)["indicator_gap"] = 50;
    CHECK(read_gap(json) == 4.0);
    stored_object(json, 0)["indicator_gap"] = -1;
    CHECK(read_gap(json) == 0.1);
    stored_object(json, 0)["indicator_gap"] = "wide";
    CHECK(read_gap(json) == 1.0);

    // Only an indicator carries one.
    auto text = make_text_object(doc, {1920, 1080});
    text.indicator_gap = 2.0;
    REQUIRE(add_object(doc, "out-main", 0, std::move(text)));
    json = doc.to_json();
    CHECK_FALSE(stored_object(json, 1).contains("indicator_gap"));
}

TEST_CASE("What an indicator shows is stored only when set", "[freeform][document]")
{
    using seventhslide::canvas::IndicatorLabel;
    using seventhslide::canvas::IndicatorShows;
    auto doc = make_document("x", {"out-main"});
    REQUIRE(add_object(doc, "out-main", 0, make_indicator_object(doc, {1920, 1080})));
    auto json = doc.to_json();
    auto* stored = &json.at("decks").at(0).at("slides").at(0).at("objects").at(0);
    CHECK_FALSE(stored->contains("indicator_shows"));
    CHECK_FALSE(stored->contains("indicator_label"));

    auto& obj = doc.decks[0].slides[0].objects[0];
    obj.indicator_shows = IndicatorShows::Next;
    obj.indicator_label = IndicatorLabel::Name;
    json = doc.to_json();
    stored = &json.at("decks").at(0).at("slides").at(0).at("objects").at(0);
    CHECK(stored->at("indicator_shows") == "next");
    CHECK(stored->at("indicator_label") == "name");
    const auto again = Document::from_json(json).decks[0].slides[0].objects[0];
    CHECK(again.indicator_shows == IndicatorShows::Next);
    CHECK(again.indicator_label == IndicatorLabel::Name);

    // A name from a later version reads as the default.
    (*stored)["indicator_shows"] = "someday";
    CHECK(Document::from_json(json).decks[0].slides[0].objects[0].indicator_shows
          == IndicatorShows::All);
}

TEST_CASE("A box's case is stored only when set, by a text box, an indicator and a clock",
          "[freeform][document]")
{
    auto doc = make_document("x", {"out-main"});
    REQUIRE(add_object(doc, "out-main", 0, make_text_object(doc, {1920, 1080})));
    REQUIRE(add_object(doc, "out-main", 0, make_indicator_object(doc, {1920, 1080})));
    REQUIRE(add_object(doc, "out-main", 0, make_clock_object(doc, {1920, 1080})));
    auto& objects = doc.decks[0].slides[0].objects;
    auto json = doc.to_json();
    for (const auto& o : json.at("decks").at(0).at("slides").at(0).at("objects")) {
        CHECK_FALSE(o.contains("text_case"));
    }
    CHECK(Document::from_json(json).decks[0].slides[0].objects[0].text_case
          == seventhslide::canvas::TextCase::None);

    objects[0].text_case = seventhslide::canvas::TextCase::Upper;
    objects[1].text_case = seventhslide::canvas::TextCase::Lower;
    objects[2].text_case = seventhslide::canvas::TextCase::Upper;
    json = doc.to_json();
    auto& stored = json.at("decks").at(0).at("slides").at(0).at("objects");
    CHECK(stored.at(0).at("text_case") == "upper");
    CHECK(stored.at(1).at("text_case") == "lower");
    CHECK(stored.at(2).at("text_case") == "upper");
    const auto read = Document::from_json(json);
    for (std::size_t i = 0; i < objects.size(); ++i) {
        CHECK(read.decks[0].slides[0].objects[i].text_case == objects[i].text_case);
    }

    // A name it does not know shows the words as typed.
    stored.at(0)["text_case"] = "title";
    CHECK(Document::from_json(json).decks[0].slides[0].objects[0].text_case
          == seventhslide::canvas::TextCase::None);
}

TEST_CASE("clock object json round-trips without baked time", "[freeform][document]")
{
    auto doc = make_document("x", {"out-main"});
    auto obj = make_clock_object(doc, {1920, 1080});
    obj.font_size = 36;
    obj.clock_24h = true;
    obj.clock_seconds = true;
    REQUIRE(add_object(doc, "out-main", 0, std::move(obj)));
    const auto json = doc.to_json();
    const auto& jobj = json.at("decks").at(0).at("slides").at(0).at("objects").at(0);
    REQUIRE(jobj.at("type") == "clock");
    REQUIRE(jobj.at("clock_24h") == true);
    REQUIRE(jobj.at("clock_seconds") == true);
    REQUIRE_FALSE(jobj.contains("text"));
    const auto again = Document::from_json(json);
    REQUIRE(again.decks[0].slides[0].objects[0].type == ObjectType::Clock);
    REQUIRE(again.decks[0].slides[0].objects[0].font_size == 36);
    REQUIRE(again.decks[0].slides[0].objects[0].clock_24h);
    REQUIRE(again.decks[0].slides[0].objects[0].clock_seconds);
    REQUIRE(again.decks[0].slides[0].objects[0].text.empty());
}

TEST_CASE("shape object json round-trips kind, border and adjustments", "[freeform][document]")
{
    using seventhslide::geom::ShapeKind;

    auto doc = make_document("x", {"out-main"});
    auto obj = make_shape_object(doc, ShapeKind::Star, {1920, 1080});
    obj.fill.color = "#ff0000";
    obj.line.color = "#0000ff";
    obj.line.width = 7.5;
    obj.shape_adjust.points = 9;
    obj.shape_adjust.inner = 0.3;
    REQUIRE(add_object(doc, "out-main", 0, std::move(obj)));

    const auto json = doc.to_json();
    const auto& jobj = json.at("decks").at(0).at("slides").at(0).at("objects").at(0);
    REQUIRE(jobj.at("type") == "shape");
    REQUIRE(jobj.at("shape_kind") == "star");
    REQUIRE(jobj.at("stroke_width") == 7.5);
    REQUIRE(jobj.at("shape_points") == 9);
    // Knobs this kind ignores are not written.
    REQUIRE_FALSE(jobj.contains("shape_head"));
    REQUIRE_FALSE(jobj.contains("shape_corner"));

    const auto loaded = Document::from_json(json);
    const auto& back = loaded.decks[0].slides[0].objects[0];
    REQUIRE(back.type == ObjectType::Shape);
    REQUIRE(back.shape_kind == ShapeKind::Star);
    REQUIRE(back.fill.color == "#ff0000");
    REQUIRE(back.line.color == "#0000ff");
    REQUIRE(back.line.width == 7.5);
    REQUIRE(back.shape_adjust.points == 9);
    REQUIRE(back.shape_adjust.inner == 0.3);
}

TEST_CASE("shapes saved before the kind existed load as rectangles", "[freeform][document]")
{
    using seventhslide::geom::ShapeKind;

    auto doc = make_document("x", {"out-main"});
    auto obj = make_shape_object(doc, ShapeKind::Rectangle, {1920, 1080});
    REQUIRE(add_object(doc, "out-main", 0, std::move(obj)));
    auto json = doc.to_json();
    auto& jobj = json.at("decks").at(0).at("slides").at(0).at("objects").at(0);
    jobj.erase("shape_kind");
    jobj.erase("stroke_width");

    const auto loaded = Document::from_json(json);
    const auto& back = loaded.decks[0].slides[0].objects[0];
    REQUIRE(back.shape_kind == ShapeKind::Rectangle);
    // The pre-existing 2px hard-coded border becomes the documented default.
    REQUIRE(back.line.width == 2.0);
}

namespace {

/// One text object carrying ``text`` on the first deck's first slide.
Document doc_with_text(std::string text)
{
    auto doc = make_document("x", {"out-main", "LT"});
    doc.decks[0].slides[0].objects.push_back({});
    doc.decks[0].slides[0].objects.back().type = ObjectType::Text;
    doc.decks[0].slides[0].objects.back().text = std::move(text);
    return doc;
}

} // namespace

TEST_CASE("substitute_fields keeps a leading blank line", "[freeform][tokens]")
{
    const std::map<std::string, std::string> values{{"title", "Sunday"}};
    REQUIRE(substitute_fields("\nHello", values) == "\nHello");
    REQUIRE(substitute_fields("\n\n{title}", values) == "\n\nSunday");
    REQUIRE(substitute_fields("a\n\nb", values) == "a\n\nb");
    REQUIRE(substitute_fields("", values).empty());
}

TEST_CASE("substitute_fields leaves illegal braces literal", "[freeform][tokens]")
{
    const std::map<std::string, std::string> values{{"title", "Sunday"}};
    REQUIRE(substitute_fields("{Title} {title} { title }", values) == "{Title} Sunday { title }");
    // A ``{-token}`` with a declared but blank value takes its line away.
    const std::map<std::string, std::string> blank{{"note", ""}};
    REQUIRE(substitute_fields("keep\n{-note}\ntail", blank) == "keep\ntail");
}

TEST_CASE("count_field_usage counts every occurrence", "[freeform][tokens]")
{
    auto doc = doc_with_text("{name} and {name}\n{-name}\n{other}");
    REQUIRE(count_field_usage(doc, "name") == 3);
    REQUIRE(count_field_usage(doc, "other") == 1);
    REQUIRE(count_field_usage(doc, "missing") == 0);
    REQUIRE(count_field_usage(doc, "Name") == 0);

    // Cue text counts only while line control owns the lines.
    doc.cues.push_back({});
    doc.cues.back().text = "{name}";
    REQUIRE(count_field_usage(doc, "name") == 3);
    doc.line_control = true;
    REQUIRE(count_field_usage(doc, "name") == 4);
}

TEST_CASE("Live tokens are no fields", "[freeform][tokens]")
{
    auto doc = doc_with_text("{current-verse} {title} {-next-verse} {alert-message}");
    CHECK(collect_field_names(doc) == std::vector<std::string>{"title"});
    CHECK(seventhslide::freeform::uses_section_tokens(doc, doc.decks[0].slides[0].objects[0]));
    // A document that already has a field of that name keeps it.
    doc.fields["current-verse"] = "Mine";
    doc.fields["alert-message"] = "Mine too";
    CHECK(collect_field_names(doc)
          == std::vector<std::string>{"current-verse", "title", "alert-message"});
}

TEST_CASE("collect_document_tokens reports the hide form", "[freeform][tokens]")
{
    const auto doc = doc_with_text("{title}\n{-subtitle}\n{-title}");
    const auto hits = collect_document_tokens(doc);
    REQUIRE(hits.size() == 2);
    REQUIRE(hits[0].name == "title");
    // Any occurrence spelling ``{-title}`` marks the field.
    REQUIRE(hits[0].hide_line_if_empty);
    REQUIRE(hits[1].name == "subtitle");
    REQUIRE(hits[1].hide_line_if_empty);
}

TEST_CASE("rewrite_field_token renames or strips every occurrence", "[freeform][tokens]")
{
    auto doc = doc_with_text("Hi {name}, {name} and {-name}. Not {Name} or {other}.");
    REQUIRE(rewrite_field_token(doc, "name", "guest") == 3);
    REQUIRE(doc.decks[0].slides[0].objects[0].text
            == "Hi {guest}, {guest} and {-guest}. Not {Name} or {other}.");

    // Stripping removes the token text only - the surrounding punctuation and
    // spacing is the operator's, so it stays exactly as they typed it.
    REQUIRE(rewrite_field_token(doc, "guest", {}) == 3);
    REQUIRE(doc.decks[0].slides[0].objects[0].text == "Hi ,  and . Not {Name} or {other}.");

    // Illegal names on either side are a no-op, not a partial rewrite.
    const auto before = doc;
    REQUIRE(rewrite_field_token(doc, "other", "Bad") == 0);
    REQUIRE(rewrite_field_token(doc, "Other", "fine") == 0);
    REQUIRE(doc.decks[0].slides[0].objects[0].text
            == before.decks[0].slides[0].objects[0].text);
}

TEST_CASE("A field's token, and a name no field has yet", "[freeform][tokens]")
{
    using seventhslide::freeform::field_token;
    using seventhslide::freeform::fresh_field_name;
    REQUIRE(field_token("title", false) == "{title}");
    REQUIRE(field_token("title", true) == "{-title}");
    REQUIRE(fresh_field_name({}) == "field-1");
    REQUIRE(fresh_field_name({"field-1", "title", "field-3"}) == "field-2");
    REQUIRE(fresh_field_name({"field-2", "field-1"}) == "field-3");
}

TEST_CASE("prune_invalid_fields keeps unused but legal names", "[freeform][tokens]")
{
    auto doc = doc_with_text("Hello {title}");
    doc.fields["title"] = "Hi";
    doc.fields["speaker"] = "Jane";
    doc.fields["Title"] = "nope";
    prune_invalid_fields(doc);
    REQUIRE(doc.fields.size() == 2);
    REQUIRE(doc.fields.at("title") == "Hi");
    REQUIRE(doc.fields.at("speaker") == "Jane");
    REQUIRE(doc.fields.count("Title") == 0);
}

TEST_CASE("simple insert/delete/reorder is global", "[freeform][edit]")
{
    auto doc = make_document("Welcome", {"out-main", "out-lt"});
    REQUIRE(insert_slide(doc, 1));
    REQUIRE(doc.decks[0].slide_count() == 2);
    REQUIRE(doc.decks[1].slide_count() == 2);
    REQUIRE(doc.decks[0].slides[1].objects.empty());
    REQUIRE(validate(doc).empty());

    REQUIRE(insert_slide(doc, 2));
    REQUIRE(reorder_slides(doc, 2, 0));
    REQUIRE(doc.decks[0].slide_count() == 3);
    REQUIRE(doc.decks[1].slide_count() == 3);

    REQUIRE(delete_slide(doc, 0));
    REQUIRE(doc.decks[0].slide_count() == 2);
    REQUIRE(doc.decks[1].slide_count() == 2);

    REQUIRE_FALSE(insert_slide(doc, 1, "out-main"));
}

TEST_CASE("Deleting the only slide leaves an empty one in its place", "[freeform][edit]")
{
    auto doc = make_document("Welcome", {"out-main", "out-lt"});
    REQUIRE(add_object(doc, "out-main", 0, make_text_object(doc, {1920, 1080})));
    const auto was = doc.decks[0].slides[0].id;

    REQUIRE(delete_slide(doc, 0));
    for (const auto& deck : doc.decks) {
        REQUIRE(deck.slide_count() == 1);
        CHECK(deck.slides[0].objects.empty());
        CHECK(deck.line_to_slide == std::vector<int>{0});
    }
    CHECK(doc.decks[0].slides[0].id != was);
}

TEST_CASE("normalize counts ids below the top of an int and skips the rest", "[freeform][edit]")
{
    auto doc = make_document("Welcome", {"out-main"});
    doc.next_id = 10;
    auto& objects = doc.decks[0].slides[0].objects;
    objects.emplace_back().id = "o99999999999999999999";
    objects.emplace_back().id = "o2147483647";
    normalize(doc);
    REQUIRE(doc.next_id == 10);

    objects.emplace_back().id = "o2147483646";
    normalize(doc);
    REQUIRE(doc.next_id == 2147483647);

    // No number is left, so the next ids are no numbers and all differ.
    const auto first = alloc_id(doc, 'o');
    const auto second = alloc_id(doc, 'o');
    CHECK(first != "o2147483647");
    CHECK(first.starts_with("ox"));
    CHECK(second.starts_with("ox"));
    CHECK(first != second);
    CHECK(doc.next_id == 2147483647);
    objects.emplace_back().id = first;
    normalize(doc);
    CHECK(doc.next_id == 2147483647);
}

TEST_CASE("alloc_id counts up to the last number an int holds", "[freeform][edit]")
{
    auto doc = make_document("Welcome", {"out-main"});
    doc.next_id = 2147483646;
    CHECK(alloc_id(doc, 'o') == "o2147483646");
    CHECK(doc.next_id == 2147483647);
    CHECK(alloc_id(doc, 'o').starts_with("ox"));
    CHECK(doc.next_id == 2147483647);
}

TEST_CASE("slide background json omits inherit and round-trips fills", "[freeform][document][bg]")
{
    auto doc = make_document("Welcome", {"out-main"});
    REQUIRE_FALSE(doc.to_json()["decks"][0]["slides"][0].contains("background"));

    auto& slide = doc.decks[0].slides[0];
    slide.background.kind = SlideBackgroundKind::Color;
    slide.background.color = "#112233";
    const auto color_json = doc.to_json()["decks"][0]["slides"][0]["background"];
    REQUIRE(color_json.at("kind") == "color");
    REQUIRE(color_json.at("color") == "#112233");
    REQUIRE_FALSE(color_json.contains("image"));

    const auto again = Document::from_json(doc.to_json());
    REQUIRE(again.decks[0].slides[0].background.kind == SlideBackgroundKind::Color);
    REQUIRE(again.decks[0].slides[0].background.color == "#112233");

    slide.background = {};
    slide.background.kind = SlideBackgroundKind::Video;
    slide.background.video = "dusk.mp4";
    REQUIRE(duplicate_slide(doc, 0));
    REQUIRE(doc.decks[0].slides[1].background.kind == SlideBackgroundKind::Video);
    REQUIRE(doc.decks[0].slides[1].background.video == "dusk.mp4");
    REQUIRE(doc.decks[0].slides[1].id != doc.decks[0].slides[0].id);
}

TEST_CASE("line control insert is per deck", "[freeform][edit]")
{
    auto doc = load_doc("line_control_fortress.json");
    REQUIRE(doc.line_control);
    REQUIRE(validate(doc).empty());
    REQUIRE(insert_slide(doc, 2, "out-main"));
    REQUIRE(doc.decks[0].slide_count() == 3);
    REQUIRE(doc.decks[1].slide_count() == 4);
    REQUIRE(validate(doc).empty());
    REQUIRE_FALSE(can_disable_line_control(doc));
}

TEST_CASE("line-control reorder moves a slide with its lines", "[freeform][edit]")
{
    auto doc = load_doc("line_control_fortress.json");
    const std::string first = doc.cues.front().text;
    const std::string later = doc.cues[4].text;
    REQUIRE(reorder_slides(doc, 0, 1, "out-main"));
    REQUIRE(validate(doc).empty());
    REQUIRE(doc.decks[0].slides[0].id == "s2");
    REQUIRE(doc.decks[0].slides[1].id == "s1");
    REQUIRE(doc.cues.front().text == later);
    REQUIRE(doc.cues[4].text == first);
    REQUIRE(doc.decks[0].line_to_slide == std::vector<int>({0, 0, 0, 0, 1, 1, 1, 1}));
    REQUIRE(doc.decks[1].line_to_slide == std::vector<int>({0, 0, 1, 1, 2, 2, 3, 3}));
    const auto main = deck_list_rows(doc, doc.decks[0]);
    REQUIRE(main.front().kind == ListRowKind::Cue);
    REQUIRE(main.back().kind == ListRowKind::Slide);
    for (int s = 0; s < doc.decks[0].slide_count(); ++s) {
        int cues = 0;
        for (int v : doc.decks[0].line_to_slide) {
            if (v == s) {
                ++cues;
            }
        }
        REQUIRE(cues >= 1);
    }
    REQUIRE(reorder_slides(doc, 0, 0, "out-main"));
}

namespace {

/// A line control document of three lines. Its decks' slides are named by
/// their line ("1"), or "-" for one with none.
Document with_blank_slides(const std::vector<std::vector<std::string>>& decks)
{
    Document doc;
    doc.line_control = true;
    for (int c = 1; c <= 3; ++c) {
        doc.cues.push_back({.id = "c" + std::to_string(c), .text = std::to_string(c)});
    }
    for (std::size_t d = 0; d < decks.size(); ++d) {
        auto& deck = doc.decks.emplace_back();
        deck.output_id = "out-" + std::to_string(d);
        for (std::size_t s = 0; s < decks[d].size(); ++s) {
            deck.slides.push_back({.id = decks[d][s]});
            if (decks[d][s] != "-") {
                deck.line_to_slide.push_back(static_cast<int>(s));
            }
        }
    }
    return doc;
}

/// Deck ``d``'s slides by id, each with its lines: "1:1" for a slide that
/// still has the line it is named by.
std::vector<std::string> slides_with_lines(const Document& doc, std::size_t d)
{
    const auto& deck = doc.decks[d];
    std::vector<std::string> out;
    for (int s = 0; s < deck.slide_count(); ++s) {
        auto name = deck.slides[static_cast<std::size_t>(s)].id;
        for (std::size_t c = 0; c < doc.cues.size(); ++c) {
            if (deck.line_to_slide[c] == s) {
                name += ":" + doc.cues[c].text;
            }
        }
        out.push_back(name);
    }
    return out;
}

}  // namespace

TEST_CASE("line-control reorder moves a slide among those with no lines as asked", "[freeform][edit]")
{
    using Slides = std::vector<std::string>;
    struct Move {
        Slides slides;
        int from;
        int to;
        Slides expected;
    };
    const std::vector<Move> moves{
        // The others, the blank one among them, only make room.
        {{"1", "-", "2", "3"}, 2, 3, {"1:1", "-", "3:3", "2:2"}},
        {{"1", "-", "2", "3"}, 3, 2, {"1:1", "-", "3:3", "2:2"}},
        {{"1", "-", "2", "3"}, 3, 0, {"3:3", "1:1", "-", "2:2"}},
        {{"1", "-", "2", "3"}, 0, 3, {"-", "2:2", "3:3", "1:1"}},
        // On to the blank one's place.
        {{"1", "-", "2", "3"}, 3, 1, {"1:1", "3:3", "-", "2:2"}},
        {{"1", "-", "2", "3"}, 0, 1, {"-", "1:1", "2:2", "3:3"}},
        {{"-", "1", "2", "3"}, 2, 0, {"2:2", "-", "1:1", "3:3"}},
        {{"1", "2", "3", "-"}, 1, 3, {"1:1", "3:3", "-", "2:2"}},
        // A blank one first or last, not reached.
        {{"-", "1", "2", "3"}, 1, 2, {"-", "2:2", "1:1", "3:3"}},
        {{"1", "2", "3", "-"}, 2, 0, {"3:3", "1:1", "2:2", "-"}},
    };
    for (const auto& move : moves) {
        auto doc = with_blank_slides({move.slides});
        INFO(move.from << " to " << move.to << " of " << move.slides.size());
        REQUIRE(reorder_slides(doc, move.from, move.to, "out-0"));
        CHECK(slides_with_lines(doc, 0) == move.expected);
    }
}

TEST_CASE("line-control reorder leaves another deck's slides with no lines in place", "[freeform][edit]")
{
    using Slides = std::vector<std::string>;
    auto doc = with_blank_slides({{"1", "2", "3"}, {"-", "1", "-", "2", "3"}});
    REQUIRE(reorder_slides(doc, 2, 0, "out-0"));
    CHECK(slides_with_lines(doc, 0) == Slides{"3:3", "1:1", "2:2"});
    CHECK(slides_with_lines(doc, 1) == Slides{"-", "3:3", "-", "1:1", "2:2"});

    // No line moved: nothing of any other deck, nor of the lines, does.
    doc = with_blank_slides({{"1", "-", "2", "3"}, {"-", "1", "-", "2", "3"}});
    const auto before = doc;
    REQUIRE(reorder_slides(doc, 0, 1, "out-0"));
    CHECK(slides_with_lines(doc, 0) == Slides{"-", "1:1", "2:2", "3:3"});
    CHECK(doc.decks[1] == before.decks[1]);
    CHECK(doc.cues == before.cues);
}

TEST_CASE("line-control reorder refuses a slide with no lines", "[freeform][edit]")
{
    auto doc = load_doc("line_control_fortress.json");
    REQUIRE(insert_slide(doc, 2, "out-main"));
    REQUIRE_FALSE(reorder_slides(doc, 2, 0, "out-main"));
    REQUIRE(validate(doc).empty());
}

TEST_CASE("place_slide_thumb remaps cues like the cue-map handle", "[freeform][edit]")
{
    auto doc = load_doc("line_control_fortress.json");
    REQUIRE(place_slide_thumb(doc, "out-main", 0, 5));
    REQUIRE(doc.decks[0].line_to_slide == std::vector<int>({0, 0, 0, 0, 0, 0, 1, 1}));
    REQUIRE(place_slide_thumb(doc, "out-main", 0, 1));
    REQUIRE(doc.decks[0].line_to_slide == std::vector<int>({0, 0, 1, 1, 1, 1, 1, 1}));
    REQUIRE(validate(doc).empty());

    doc = load_doc("line_control_fortress.json");
    REQUIRE(place_slide_thumb(doc, "out-main", 1, 2));
    REQUIRE(doc.decks[0].line_to_slide == std::vector<int>({0, 0, 1, 1, 1, 1, 1, 1}));
    REQUIRE(validate(doc).empty());

    doc = load_doc("line_control_fortress.json");
    REQUIRE_FALSE(place_slide_thumb(doc, "out-main", 0, 7));
    REQUIRE(doc.decks[0].line_to_slide == std::vector<int>({0, 0, 0, 0, 1, 1, 1, 1}));
}

TEST_CASE("place_slide_thumb packs earlier slides when a later thumb moves up", "[freeform][edit]")
{
    // Main's second slide split before cue 6: three slides over the eight cues.
    const auto three_slides = [] {
        auto doc = load_doc("line_control_fortress.json");
        auto& main = doc.decks[0];
        main.slides.emplace_back();
        main.line_to_slide = {0, 0, 0, 0, 1, 1, 2, 2};
        normalize(doc);
        REQUIRE(validate(doc).empty());
        return doc;
    };
    auto doc = three_slides();
    REQUIRE(doc.decks[0].slide_count() == 3);
    REQUIRE(place_slide_thumb(doc, "out-main", 1, 6));
    REQUIRE(doc.decks[0].line_to_slide == std::vector<int>({0, 0, 0, 0, 1, 1, 1, 2}));

    doc = three_slides();
    REQUIRE(place_slide_thumb(doc, "out-main", 1, 2));
    REQUIRE(doc.decks[0].line_to_slide == std::vector<int>({0, 0, 1, 2, 2, 2, 2, 2}));
    REQUIRE(validate(doc).empty());
}

TEST_CASE("place_slide_thumb gives slides with no lines the lines they are dragged onto",
          "[freeform][edit]")
{
    struct Drag {
        std::vector<int> map;
        int slide;
        int last_cue;
        std::vector<int> expected;  // empty: refused
    };
    // Four slides over five lines.
    const std::vector<Drag> drags{
        // The slides before it that have none get one each on the way.
        {{0, 0, 0, 0, 3}, 3, 3, {0, 1, 2, 3, 3}},
        {{0, 0, 0, 0, 0}, 2, 2, {0, 1, 2, 3, 3}},
        {{0, 0, 0, 3, 3}, 1, 2, {0, 0, 1, 3, 3}},
        // Lines past its new end go to the next slide, though it had none.
        {{0, 0, 0, 3, 3}, 0, 0, {0, 1, 1, 3, 3}},
        // A slide after it that has none keeps none.
        {{0, 0, 1, 1, 1}, 1, 4, {0, 0, 1, 1, 1}},
        // One before or after it would lose its only line.
        {{0, 1, 2, 3, 3}, 3, 2, {}},
        {{0, 1, 2, 3, 3}, 1, 2, {}},
    };
    for (const auto& drag : drags) {
        auto doc = make_document("x", {"out-main"});
        doc.line_control = true;
        doc.cues.resize(5);
        auto& deck = doc.decks[0];
        deck.slides.resize(4);
        deck.line_to_slide = drag.map;
        INFO("slide " << drag.slide << " onto line " << drag.last_cue);
        CHECK(place_slide_thumb(doc, "out-main", drag.slide, drag.last_cue).ok == !drag.expected.empty());
        CHECK(deck.line_to_slide == (drag.expected.empty() ? drag.map : drag.expected));
    }
}

TEST_CASE("insert_cue inherits the previous cue's slide", "[freeform][edit]")
{
    auto doc = load_doc("line_control_fortress.json");
    REQUIRE(insert_cue(doc, 4, "extra"));
    REQUIRE(doc.cues[4].text == "extra");
    REQUIRE(doc.decks[0].line_to_slide[4] == 0); // previous cue is still slide 0
    REQUIRE(doc.decks[1].line_to_slide[4] == 1);
    REQUIRE(validate(doc).empty());
    REQUIRE(delete_cue(doc, 4));
    REQUIRE(doc.cues.size() == 8);
}

TEST_CASE("insert_cue fills out a deck's short cue map first", "[freeform][edit]")
{
    auto doc = make_document("x", {"out-main"});
    REQUIRE(insert_slide(doc, 1));
    REQUIRE(set_line_control(doc, true));
    REQUIRE(insert_cue(doc, 2, "third"));
    REQUIRE(doc.decks[0].line_to_slide == std::vector<int>({0, 1, 1}));

    // A map shorter than the cues: those past its end are on the last slide.
    doc.decks[0].line_to_slide = {0};
    REQUIRE(insert_cue(doc, 3, "fourth"));
    CHECK(doc.decks[0].line_to_slide == std::vector<int>({0, 1, 1, 1}));
    CHECK(validate(doc).empty());

    doc.decks[0].line_to_slide.clear();
    REQUIRE(insert_cue(doc, 1, "between"));
    CHECK(doc.decks[0].line_to_slide == std::vector<int>({1, 1, 1, 1, 1}));
}

TEST_CASE("delete_cue refuses to orphan a slide", "[freeform][edit]")
{
    auto doc = make_document("x", {"out-main"});
    REQUIRE(insert_slide(doc, 1));
    REQUIRE(set_line_control(doc, true));
    REQUIRE(doc.cues.size() == 2);
    REQUIRE(doc.decks[0].line_to_slide == std::vector<int>({0, 1}));
    REQUIRE_FALSE(can_delete_cue(doc, 0));
    REQUIRE_FALSE(can_delete_cue(doc, 1));
    REQUIRE_FALSE(delete_cue(doc, 0));
    REQUIRE(doc.cues.size() == 2);

    REQUIRE(insert_cue(doc, 1, "extra"));
    REQUIRE(doc.decks[0].line_to_slide == std::vector<int>({0, 0, 1}));
    REQUIRE(can_delete_cue(doc, 0));
    REQUIRE(can_delete_cue(doc, 1));
    REQUIRE_FALSE(can_delete_cue(doc, 2));
    REQUIRE(delete_cue(doc, 1));
    REQUIRE(doc.cues.size() == 2);
    REQUIRE(doc.decks[0].line_to_slide == std::vector<int>({0, 1}));
    REQUIRE_FALSE(can_delete_cue(doc, 0));
}

TEST_CASE("delete_cue refuses if any output would lose a slide's last line", "[freeform][edit]")
{
    auto doc = load_doc("line_control_fortress.json");
    REQUIRE(can_delete_cue(doc, 2));
    REQUIRE(delete_cue(doc, 2));
    REQUIRE_FALSE(can_delete_cue(doc, 2));
    REQUIRE_FALSE(delete_cue(doc, 2));
}

TEST_CASE("delete_cue refuses the last remaining cue", "[freeform][edit]")
{
    auto doc = make_document("x", {"out-main"});
    REQUIRE(set_line_control(doc, true));
    REQUIRE(doc.cues.size() == 1);
    REQUIRE_FALSE(can_delete_cue(doc, 0));
    REQUIRE_FALSE(delete_cue(doc, 0));
    REQUIRE(doc.cues.size() == 1);
}

TEST_CASE("disabling line control requires flatten when counts differ", "[freeform][edit]")
{
    auto doc = load_doc("line_control_fortress.json");
    REQUIRE_FALSE(set_line_control(doc, false));
    REQUIRE(doc.line_control);
    REQUIRE(set_line_control(doc, false, true, "out-main"));
    REQUIRE_FALSE(doc.line_control);
    REQUIRE(doc.decks[0].slide_count() == 2);
    REQUIRE(doc.decks[1].slide_count() == 2);
    REQUIRE(doc.cues.empty());
    REQUIRE(validate(doc).empty());
}

TEST_CASE("enabling line control synthesizes identity cues", "[freeform][edit]")
{
    auto doc = make_document("x", {"out-main", "LT"});
    REQUIRE(insert_slide(doc, 1));
    REQUIRE(set_line_control(doc, true));
    REQUIRE(doc.line_control);
    REQUIRE(doc.cues.size() == 2);
    REQUIRE(doc.decks[0].line_to_slide == std::vector<int>({0, 1}));
    REQUIRE(doc.decks[1].line_to_slide == std::vector<int>({0, 1}));
}

TEST_CASE("left list is cues then the slide they belong to", "[freeform][edit]")
{
    const auto doc = load_doc("line_control_fortress.json");
    const auto main = deck_list_rows(doc, doc.decks[0]);
    REQUIRE(main.size() == 10); // 8 cues + 2 thumbs
    REQUIRE(main[0].kind == ListRowKind::Cue);
    REQUIRE(main[0].cue_index == 0);
    REQUIRE(main[3].kind == ListRowKind::Cue);
    REQUIRE(main[4].kind == ListRowKind::Slide);
    REQUIRE(main[4].slide_index == 0);
    REQUIRE(main[5].kind == ListRowKind::Cue);
    REQUIRE(main[5].cue_index == 4);
    REQUIRE(main.back().kind == ListRowKind::Slide);
    REQUIRE(main.back().slide_index == 1);

    const auto lt = deck_list_rows(doc, doc.decks[1]);
    REQUIRE(lt.size() == 12); // 8 cues + 4 thumbs
    REQUIRE(lt[0].kind == ListRowKind::Cue);
    REQUIRE(lt[2].kind == ListRowKind::Slide);
    REQUIRE(lt[2].slide_index == 0);
    REQUIRE(lt[3].kind == ListRowKind::Cue);
    REQUIRE(lt[3].cue_index == 2);
    REQUIRE(lt[5].kind == ListRowKind::Slide);
    REQUIRE(lt[5].slide_index == 1);
}

TEST_CASE("sanitize_field_name lowercases and strips illegal chars", "[freeform][tokens]")
{
    REQUIRE(sanitize_field_name("Title") == "title");
    REQUIRE(sanitize_field_name(" Song Title ") == "song_title");
    REQUIRE(sanitize_field_name("CCLI Song Number") == "ccli_song_number");
    REQUIRE(sanitize_field_name("1abc") == "abc");
    REQUIRE(sanitize_field_name("!!!") == "");
}

TEST_CASE("load_document refuses a document at another schema version", "[freeform][document]")
{
    // The database rule, for documents: this build reads the versions it
    // knows and refuses any other, rather than misreading it.
    const auto current = make_document("Welcome", {"out-main"}).to_json();
    REQUIRE(current.value("schema_version", 0) == seventhslide::freeform::k_schema_version);
    REQUIRE(document_refusal(current).empty());

    auto newer = current;
    newer["schema_version"] = seventhslide::freeform::k_schema_version + 1;
    CHECK_FALSE(load_document(newer, "Welcome"));
    CHECK(document_refusal(newer).find("different version") != std::string::npos);

    auto older = current;
    older["schema_version"] = seventhslide::freeform::k_schema_version - 1;
    CHECK_FALSE(load_document(older, "Welcome"));

    auto unversioned = current;
    unversioned.erase("schema_version");
    CHECK_FALSE(load_document(unversioned, "Welcome"));
    CHECK(document_refusal(unversioned).find("different version") != std::string::npos);

    // An item with no document yet is not a refusal.
    CHECK(document_refusal(nlohmann::json()).empty());
    CHECK(document_refusal(nlohmann::json::object()).empty());
    CHECK(document_refusal(nlohmann::json{{"decks", nlohmann::json::array()}})
              .find("not a Freeform document") != std::string::npos);
}

TEST_CASE("A stored document is written back to the byte, mended where it is out of shape",
          "[freeform][document]")
{
    // What ``stored`` is written as once loaded; that, loaded, is written the same.
    const auto written = [](const char* stored) {
        const auto doc = load_document(nlohmann::json::parse(stored), "Sunday");
        REQUIRE(doc);
        const auto out = doc->to_json().dump();
        const auto again = load_document(nlohmann::json::parse(out), "Another");
        REQUIRE(again);
        CHECK(again->to_json().dump() == out);
        return out;
    };

    // Line control: ids left out, a map out of order and too short, one below
    // and past the slides and too long, a deck with no slides.
    CHECK(written(R"({"schema":"seventhslide.freeform","schema_version":4,"line_control":true,"next_id":-7,
        "cues":[{"id":"c7","text":"One"},{"text":"Two"},{"text":"Three"}],
        "decks":[{"output":"main","slides":[{"id":"s2"},{}],"line_to_slide":[1,0]},
                 {"output":"hall","slides":[{"id":"s3"},{"id":"s4"},{"id":"s5"}],"line_to_slide":[-2,1,9,0,2]},
                 {"output":"stage","slides":[]}]})")
          == R"({"cues":[{"id":"c7","text":"One"},{"id":"c8","text":"Two"},{"id":"c9","text":"Three"}],)"
             R"("decks":[{"canvas":{"height":1080,"width":1920},"line_to_slide":[1,1,1],"output":"main",)"
             R"("slides":[{"id":"s2","objects":[]},{"id":"s10","objects":[]}]},)"
             R"({"canvas":{"height":1080,"width":1920},"line_to_slide":[0,1,2],"output":"hall",)"
             R"("slides":[{"id":"s3","objects":[]},{"id":"s4","objects":[]},{"id":"s5","objects":[]}]},)"
             R"({"canvas":{"height":1080,"width":1920},"line_to_slide":[0,0,0],"output":"stage",)"
             R"("slides":[{"id":"s11","objects":[]}]}],)"
             R"("fields":{},"line_control":true,"name":"Sunday","next_id":12,)"
             R"("schema":"seventhslide.freeform","schema_version":4})");

    // Without: every deck as long as the longest, each line on its own slide,
    // and a slide's objects in the order they stack.
    CHECK(written(R"({"schema":"seventhslide.freeform","schema_version":4,"name":"Welcome","next_id":0,
        "decks":[{"output":"main","slides":[{"id":"s1"},{"id":"s2"}],"line_to_slide":[1,1,5]},
                 {"output":"hall","slides":[{"id":"s3","objects":[
                    {"type":"image","filename":"b.png","object_fit":"cover","x":1.5,"y":2,"w":30,"h":40,"z":5},
                    {"id":"o4","type":"image","filename":"a.png","object_fit":"","x":0,"y":0,"w":3,"h":4,"z":2}]}]}]})")
          == R"({"cues":[],"decks":[{"canvas":{"height":1080,"width":1920},"line_to_slide":[0,1],"output":"main",)"
             R"("slides":[{"id":"s1","objects":[]},{"id":"s2","objects":[]}]},)"
             R"({"canvas":{"height":1080,"width":1920},"line_to_slide":[0,1],"output":"hall",)"
             R"("slides":[{"id":"s3","objects":[)"
             R"({"filename":"a.png","h":4.0,"id":"o4","object_fit":"","opacity":1.0,"rotation":0.0,)"
             R"("type":"image","w":3.0,"x":0.0,"y":0.0,"z":0},)"
             R"({"filename":"b.png","h":40.0,"id":"o5","object_fit":"cover","opacity":1.0,"rotation":0.0,)"
             R"("type":"image","w":30.0,"x":1.5,"y":2.0,"z":1}]},)"
             R"({"id":"s6","objects":[]}]}],)"
             R"("fields":{},"line_control":false,"name":"Welcome","next_id":7,)"
             R"("schema":"seventhslide.freeform","schema_version":4})");

    // No document yet.
    for (const char* none : {"{}", "null"}) {
        CHECK(written(none)
              == R"({"cues":[],"decks":[],"fields":{},"line_control":false,"name":"Sunday","next_id":1,)"
                 R"("schema":"seventhslide.freeform","schema_version":4})");
    }
}

namespace {

namespace ff = seventhslide::freeform;
using json = nlohmann::json;

/// ``n`` copies of ``el``.
[[nodiscard]] json list_of(std::size_t n, const json& el = json::object())
{
    return json(std::vector<json>(n, el));
}

/// A stored document of one deck holding ``slides``, with ``cues``.
[[nodiscard]] json stored_with(json slides, json cues = json::array())
{
    auto blob = make_document("Limits", {}).to_json();
    blob["decks"] = json::array({json{{"output", "out-main"}, {"slides", std::move(slides)}}});
    blob["cues"] = std::move(cues);
    return blob;
}

/// One slide holding ``objects``.
[[nodiscard]] json slide_of(json objects)
{
    return json{{"objects", std::move(objects)}};
}

void check_refused(const json& blob, std::string_view words)
{
    const auto why = document_refusal(blob);
    INFO(why);
    // Refused on its lengths, before anything is built from it.
    REQUIRE(why.find(words) != std::string::npos);
    CHECK_FALSE(load_document(blob, "Limits"));
}

}  // namespace

TEST_CASE("A document past a limit is refused before anything is built from it",
          "[freeform][document][limits]")
{
    const std::string big_text(ff::k_max_text_bytes + 1, 'a');
    const std::string most_text(ff::k_max_text_bytes, 'a');

    SECTION("decks")
    {
        auto blob = stored_with(json::array());
        blob["decks"] = list_of(ff::k_max_decks + 1);
        check_refused(blob, "at most 64 outputs");
        blob["decks"] = list_of(ff::k_max_decks);
        CHECK(load_document(blob, "Limits"));
    }
    SECTION("slides in a deck")
    {
        check_refused(stored_with(list_of(ff::k_max_slides_per_deck + 1)), "at most 2,000 slides");
        CHECK(load_document(stored_with(list_of(ff::k_max_slides_per_deck)), "Limits"));
    }
    SECTION("cues")
    {
        check_refused(stored_with(list_of(1), list_of(ff::k_max_cues + 1)), "at most 500 cues");
        auto flow = stored_with(list_of(1));
        flow["decks"][0]["cue_flow"] = list_of(ff::k_max_cues + 1, json{{"id", "c1"}});
        check_refused(flow, "at most 500 cues");
        CHECK(load_document(stored_with(list_of(1), list_of(ff::k_max_cues)), "Limits"));
    }
    SECTION("objects on a slide and in the document")
    {
        check_refused(stored_with(json::array({slide_of(list_of(ff::k_max_objects_per_slide + 1))})),
                      "at most 500 objects");
        CHECK(load_document(stored_with(json::array({slide_of(list_of(ff::k_max_objects_per_slide))})),
                            "Limits"));
        // Every slide full: past the document's objects on the last one.
        const auto full = ff::k_max_objects / ff::k_max_objects_per_slide;
        check_refused(stored_with(list_of(full + 1, slide_of(list_of(ff::k_max_objects_per_slide)))),
                      "at most 100,000 objects");
        CHECK(document_refusal(stored_with(list_of(full, slide_of(list_of(ff::k_max_objects_per_slide)))))
                  .empty());
    }
    SECTION("animations")
    {
        const json animated{{"animations", list_of(ff::k_max_animations + 1)}};
        check_refused(stored_with(json::array({slide_of(json::array({animated}))})),
                      "at most 5,000 animations");
        const json most{{"animations", list_of(ff::k_max_animations)}};
        CHECK(document_refusal(stored_with(json::array({slide_of(json::array({most}))}))).empty());
    }
    SECTION("text")
    {
        check_refused(stored_with(list_of(1), json::array({json{{"text", big_text}}})), "4 MB of text");
        check_refused(stored_with(json::array({slide_of(json::array({json{{"text", big_text}}}))})),
                      "4 MB of text");
        // A table's cells and the words for each cue are the object's text too.
        const json cells{{"type", "table"},
                         {"table", {{"rows", 1}, {"columns", 2}, {"cells", {most_text, "b"}}}}};
        check_refused(stored_with(json::array({slide_of(json::array({cells}))})), "4 MB of text");
        const json overlays{{"text", "a"}, {"cue_overlays", {{"c1", most_text}}}};
        check_refused(stored_with(json::array({slide_of(json::array({overlays}))})), "4 MB of text");
        CHECK(document_refusal(stored_with(json::array({slide_of(json::array({json{{"text", most_text}}}))})))
                  .empty());
    }
}

TEST_CASE("A document claiming millions of slides and decks is refused as it is stored",
          "[freeform][document][limits]")
{
    // A few bytes each in the file: built and evened, terabytes.
    auto blob = stored_with(list_of(2'000'000, json(0)));
    for (int i = 0; i < 1'000'000; ++i) {
        blob["decks"].push_back(0);
    }
    REQUIRE_FALSE(document_refusal(blob).empty());
    CHECK_FALSE(load_document(blob, "Limits"));
}

TEST_CASE("A deck's stored canvas no output may declare reads as the reference canvas",
          "[freeform][document][limits]")
{
    auto blob = stored_with(list_of(1));
    blob["decks"][0]["canvas"] = {{"width", 100000}, {"height", 100000}};
    const auto doc = load_document(blob, "Limits");
    REQUIRE(doc);
    CHECK(doc->decks[0].canvas == seventhslide::geom::k_reference_canvas);
}

TEST_CASE("A list's elements that are not objects are no records", "[freeform][document][limits]")
{
    json slide = slide_of(json::array({1, json{{"id", "o1"}, {"type", "text"}, {"text", "Hi"}}, "x"}));
    slide["id"] = "s1";
    auto blob = stored_with(json::array({0, slide, nullptr}),
                            json::array({0, json{{"id", "c1"}, {"text", "Line"}}, "c"}));
    blob["decks"].push_back(7);
    blob["decks"][0]["slides"][1]["objects"][1]["animations"] = json::array({0, json::object()});
    blob["line_control"] = true;
    const auto doc = load_document(blob, "Limits");
    REQUIRE(doc);
    REQUIRE(doc->cues.size() == 1);
    CHECK(doc->cues[0].id == "c1");
    REQUIRE(doc->decks.size() == 1);
    REQUIRE(doc->decks[0].slides.size() == 1);
    REQUIRE(doc->decks[0].slides[0].objects.size() == 1);
    CHECK(doc->decks[0].slides[0].objects[0].id == "o1");
    CHECK(doc->decks[0].slides[0].objects[0].animations.size() == 1);
}

TEST_CASE("Only a table reads table cells, and no more than its rows and columns hold",
          "[freeform][document][limits]")
{
    const json cells = list_of(500, json("cell"));
    ff::Object text;
    ff::from_json(json{{"type", "text"}, {"table", {{"rows", 20}, {"columns", 20}, {"cells", cells}}}},
                  text);
    CHECK(text.table.rows == 0);
    CHECK(text.table.cells.empty());

    ff::Object table;
    ff::from_json(json{{"type", "table"}, {"table", {{"rows", 100}, {"columns", 50}, {"cells", cells}}}},
                  table);
    CHECK(table.table.rows == seventhslide::canvas::k_max_table_side);
    CHECK(table.table.columns == seventhslide::canvas::k_max_table_side);
    CHECK(table.table.cells.size() == 400);
}

TEST_CASE("load_document parses native blobs and refuses foreign ones", "[freeform][document]")
{
    auto stored = make_document("", {"out-main", "out-lt"});
    const auto doc = load_document(stored.to_json(), "Welcome");
    REQUIRE(doc);
    REQUIRE(doc->name == "Welcome");
    REQUIRE(doc->decks.size() == 2);
    REQUIRE(document_refusal(doc->to_json()).empty());
    REQUIRE(validate(*doc).empty());

    for (const auto& empty : {nlohmann::json::object(), nlohmann::json()}) {
        const auto blank = load_document(empty, "Empty");
        REQUIRE(blank);
        REQUIRE(blank->name == "Empty");
        // No document yet: no decks, rather than a deck for an output that
        // may not exist. The editor gives it one when it is opened.
        REQUIRE(blank->decks.empty());
        REQUIRE(validate(*blank).empty());
    }

    // Stored data that is not a Freeform document is refused, never read as
    // empty (the next save would overwrite it).
    for (const auto& foreign : {nlohmann::json{{"slides", {1, 2}}}, nlohmann::json::array(),
                                nlohmann::json("text"),
                                nlohmann::json{{"schema", "other"}, {"decks", nlohmann::json::array()}}}) {
        REQUIRE_FALSE(load_document(foreign, "Foreign"));
    }
}

TEST_CASE("document transition json round-trips", "[freeform][document][transition]")
{
    using seventhslide::model::TransitionType;
    auto doc = make_document("x", {"out-main"});
    REQUIRE_FALSE(doc.decks.empty());
    REQUIRE_FALSE(doc.decks[0].slides.empty());
    seventhslide::freeform::Object obj;
    obj.id = "o1";
    obj.transition = seventhslide::model::Transition{TransitionType::Fade, 180};
    doc.decks[0].slides[0].objects.push_back(std::move(obj));

    const auto again = Document::from_json(doc.to_json());
    REQUIRE(again.decks[0].slides[0].objects[0].transition.plays());
    REQUIRE(again.decks[0].slides[0].objects[0].transition.duration_ms == 180);
}

TEST_CASE("An object's cut is not written, and an old explicit one reads the same",
          "[freeform][document]")
{
    using seventhslide::freeform::Object;
    using seventhslide::model::Transition;
    Object cut;
    cut.id = "o1";
    REQUIRE_FALSE(nlohmann::json(cut).contains("transition"));

    // Files from before kept a chosen cut explicitly.
    auto old = nlohmann::json(cut);
    old["transition"] = {{"type", "cut"}, {"duration_ms", 500}};
    CHECK(old.get<Object>().transition == Transition{});

    // A cut that remembers another length keeps it for when it dissolves again.
    Object shorter = cut;
    shorter.transition.duration_ms = 300;
    CHECK(nlohmann::json(shorter).get<Object>().transition.duration_ms == 300);
}

TEST_CASE("cue-linked flags round-trip", "[freeform][document]")
{
    auto doc = make_document("x", {"out-main"});
    REQUIRE(set_line_control(doc, true));
    seventhslide::freeform::Object obj;
    obj.id = "o1";
    obj.type = ObjectType::Text;
    obj.text = "stale";
    obj.cue_linked = true;
    obj.show_upcoming = true;
    obj.upcoming_color = "#aabbcc";
    obj.upcoming_font_size = 32;
    doc.decks[0].slides[0].objects.push_back(obj);
    const auto again = Document::from_json(doc.to_json());
    REQUIRE(again.decks[0].slides[0].objects[0].cue_linked);
    REQUIRE(again.decks[0].slides[0].objects[0].show_upcoming);
    REQUIRE(again.decks[0].slides[0].objects[0].upcoming_color == "#aabbcc");
    REQUIRE(again.decks[0].slides[0].objects[0].upcoming_font_size == 32);
    const auto compact = doc.to_json().at("decks").at(0).at("slides").at(0).at("objects").at(0);
    REQUIRE(compact.at("cue_linked") == true);
    REQUIRE(compact.at("text") == "stale");
}

TEST_CASE("cue overlays round-trip", "[freeform][document][link]")
{
    auto doc = make_document("x", {"out-main"});
    REQUIRE(set_line_control(doc, true));
    seventhslide::freeform::Object obj;
    obj.id = "o1";
    obj.type = ObjectType::Text;
    obj.cue_linked = true;
    obj.cue_overlays["c1"] = "<color=#ff0000>Hello</color>";
    doc.decks[0].slides[0].objects.push_back(obj);
    const auto again = Document::from_json(doc.to_json());
    REQUIRE(again.decks[0].slides[0].objects[0].cue_overlays.at("c1")
            == "<color=#ff0000>Hello</color>");
    const auto compact = doc.to_json().at("decks").at(0).at("slides").at(0).at("objects").at(0);
    REQUIRE(compact.at("cue_overlays").at("c1") == "<color=#ff0000>Hello</color>");
}

// A multi-deck edit in simple mode stopped at the first deck that
// refused it, leaving the decks before it changed.
TEST_CASE("A simple-mode edit changes every deck or none", "[freeform][edit]")
{
    auto doc = seventhslide::freeform::make_document("x", {"out-main", "out-lt"});
    REQUIRE_FALSE(doc.line_control);
    REQUIRE(seventhslide::freeform::insert_slide(doc, 1, ""));
    // Knock the decks out of step so the second one refuses the delete.
    doc.decks[1].slides.pop_back();
    const auto main_before = doc.decks[0].slides.size();

    REQUIRE_FALSE(seventhslide::freeform::delete_slide(doc, 1, ""));
    REQUIRE(doc.decks[0].slides.size() == main_before);
}


TEST_CASE("a cue's Bible verse survives JSON, and one out of range is dropped", "[freeform][document][bible]")
{
    seventhslide::freeform::Cue cue;
    cue.id = "c1";
    cue.text = "For God so loved";
    cue.chapter = 119;
    cue.verse = 176;
    cue.show_ref = true;
    const nlohmann::json j = cue;
    REQUIRE(j.get<seventhslide::freeform::Cue>() == cue);

    auto wide = j;
    wide["chapter"] = 151;
    const auto dropped = wide.get<seventhslide::freeform::Cue>();
    REQUIRE(dropped.chapter == 0);
    REQUIRE_FALSE(dropped.show_ref);
    REQUIRE(seventhslide::freeform::cue_label_code(dropped).empty());

    // A song cue writes no verse.
    seventhslide::freeform::Cue song;
    song.verse_type = "Chorus";
    REQUIRE_FALSE(nlohmann::json(song).contains("chapter"));
    REQUIRE(seventhslide::freeform::cue_label_code(song) == "c1");
    REQUIRE(seventhslide::freeform::cue_label_code(cue) == "119:176");
}

TEST_CASE("Each slide's cues are found in one pass, whatever the cue map holds",
          "[freeform][cues]")
{
    using seventhslide::freeform::CueSpan;
    using seventhslide::freeform::ListRow;
    // What a slide's span and the list's rows are, read slide by slide.
    const auto spans_by_slide = [](const Document& doc, const auto& deck) {
        const int slides = deck.slide_count();
        const int cues = static_cast<int>(doc.cues.size());
        std::vector<int> map = deck.line_to_slide;
        map.resize(static_cast<std::size_t>(cues), std::max(0, slides - 1));
        std::vector<CueSpan> out;
        for (int s = 0; s < slides; ++s) {
            CueSpan span{s, cues, -1};
            for (int c = 0; c < cues; ++c) {
                if (doc.line_control ? map[static_cast<std::size_t>(c)] == s : c == s) {
                    span.first_cue = std::min(span.first_cue, c);
                    span.last_cue = std::max(span.last_cue, c);
                }
            }
            out.push_back(span);
        }
        return out;
    };
    const auto rows_by_slide = [](const Document& doc, const auto& deck) {
        const int cues = static_cast<int>(doc.cues.size());
        std::vector<int> map = deck.line_to_slide;
        map.resize(static_cast<std::size_t>(cues), std::max(0, deck.slide_count() - 1));
        std::vector<ListRow> out;
        for (int s = 0; s < deck.slide_count(); ++s) {
            for (int c = 0; doc.line_control && c < cues; ++c) {
                if (map[static_cast<std::size_t>(c)] == s) {
                    out.push_back({ListRowKind::Cue, c, s});
                }
            }
            out.push_back({ListRowKind::Slide, -1, s});
        }
        return out;
    };
    const auto same_span = [](const CueSpan& x, const CueSpan& y) {
        return x.slide_index == y.slide_index && x.first_cue == y.first_cue
               && x.last_cue == y.last_cue;
    };
    const auto same_rows = [](const std::vector<ListRow>& a, const std::vector<ListRow>& b) {
        return std::ranges::equal(a, b, [](const ListRow& x, const ListRow& y) {
            return x.kind == y.kind && x.cue_index == y.cue_index && x.slide_index == y.slide_index;
        });
    };

    auto doc = seventhslide::freeform::make_document("Spans", {"out-main"});
    auto& deck = doc.decks[0];
    deck.slides.resize(4);
    doc.cues.resize(6);
    const std::vector<std::vector<int>> maps = {
        {0, 0, 1, 2, 2, 3},   // in order
        {0, 2, 1, 1, 3, 0},   // out of order
        {0, 1},               // shorter than the cues: the rest on the last slide
        {0, 9, -1, 1, 1, 2},  // slides the deck does not have
        {},
    };
    for (const bool line_control : {true, false}) {
        doc.line_control = line_control;
        for (const auto& map : maps) {
            deck.line_to_slide = map;
            const auto spans = spans_by_slide(doc, deck);
            CHECK(same_rows(deck_list_rows(doc, deck), rows_by_slide(doc, deck)));
            for (int s = 0; s < deck.slide_count(); ++s) {
                const auto one = seventhslide::freeform::span_of(doc, deck, s);
                REQUIRE(one);
                CHECK(same_span(*one, spans[static_cast<std::size_t>(s)]));
            }
            CHECK_FALSE(seventhslide::freeform::span_of(doc, deck, -1));
            CHECK_FALSE(seventhslide::freeform::span_of(doc, deck, deck.slide_count()));
        }
    }
}
