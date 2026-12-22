#include <catch2/catch_test_macros.hpp>

#include <seventhslide/freeform/document.hpp>
#include <seventhslide/freeform/doc_edit.hpp>
#include <seventhslide/canvas/object_list.hpp>
#include <seventhslide/geom/shape_path.hpp>
#include <seventhslide/model/rich_text.hpp>
#include <seventhslide/model/transition.hpp>
#include <seventhslide/theme/element_editor.hpp>
#include <seventhslide/theme/theme_elements.hpp>

#include <nlohmann/json.hpp>

#include <optional>
#include <string>
#include <utility>

using seventhslide::freeform::ObjectType;
using seventhslide::freeform::ZOrderOp;
using seventhslide::geom::k_reference_canvas;
using seventhslide::theme::Editor;
using seventhslide::theme::ElementBinding;
using seventhslide::theme::ElementContext;
using seventhslide::theme::ElementSet;
using seventhslide::theme::default_elements;

TEST_CASE("theme editor insert refuses a second exclusive binding", "[theme][editor]")
{
    Editor ed;
    ed.load(default_elements());
    REQUIRE(ed.current().size() == 2);
    REQUIRE_FALSE(ed.insert(ObjectType::Text, ElementBinding::Lyrics));
    REQUIRE(ed.current().size() == 2);

    ed.set_context(ElementContext::Bible);
    REQUIRE_FALSE(ed.insert(ObjectType::Text, ElementBinding::Lyrics));
    REQUIRE(ed.insert(ObjectType::Text, ElementBinding::Static));
    REQUIRE(ed.selected_item() != nullptr);
    REQUIRE(ed.selected_item()->object.text == "New text");
    REQUIRE(ed.dirty());
}

TEST_CASE("Song, title and Bible designs hold any number of upcoming lines boxes", "[theme][editor][upcoming]")
{
    Editor ed;
    ed.load(default_elements());
    REQUIRE(ed.insert(ObjectType::Text, ElementBinding::Upcoming));
    const auto* box = ed.selected_item();
    REQUIRE(box != nullptr);
    CHECK(box->binding == ElementBinding::Upcoming);
    // Under the stock lyrics box, its words shrunk to fit.
    const auto stock = default_elements();
    const auto& lyrics = stock.song.front().object;
    REQUIRE(stock.song.front().binding == ElementBinding::Lyrics);
    CHECK(box->object.y >= lyrics.y + lyrics.h);
    CHECK(box->object.paragraph.autofit == seventhslide::canvas::Autofit::Shrink);
    CHECK(box->body.upcoming_shows == seventhslide::theme::UpcomingShows::NextSlide);
    REQUIRE(ed.insert(ObjectType::Text, ElementBinding::Upcoming));
    CHECK(ed.current().size() == 4);

    ed.set_context(ElementContext::Titles);
    REQUIRE(ed.insert(ObjectType::Text, ElementBinding::Upcoming));
    ed.set_context(ElementContext::Bible);
    REQUIRE(ed.insert(ObjectType::Text, ElementBinding::Upcoming));
    ed.set_context(ElementContext::Image);
    REQUIRE_FALSE(ed.insert(ObjectType::Text, ElementBinding::Upcoming));
}

TEST_CASE("An upcoming lines box is matched to the lyrics box's words once", "[theme][editor][upcoming]")
{
    Editor ed;
    ed.load(default_elements());
    // Only an upcoming lines box is matched.
    ed.select("te_lyrics");
    CHECK_FALSE(ed.match_body_type());

    REQUIRE(ed.set_property("font_size", 72));
    REQUIRE(ed.set_property("font_color", "#ffcc00"));
    REQUIRE(ed.set_property("text_case", "upper"));
    REQUIRE(ed.insert(ObjectType::Text, ElementBinding::Upcoming));
    const std::string id = ed.selected_item()->object.id;
    const auto before = *ed.selected_item();

    REQUIRE(ed.match_body_type());
    const auto& matched = *ed.selected_item();
    CHECK(matched.object.font_size == 72);
    CHECK(matched.object.font_color == "#ffcc00");
    CHECK(matched.object.text_case == seventhslide::canvas::TextCase::Upper);
    // Where it sits, where it anchors its words and what it shows stay its own.
    CHECK(matched.object.vertical_align == before.object.vertical_align);
    CHECK(static_cast<const seventhslide::canvas::BoxRect&>(matched.object)
          == static_cast<const seventhslide::canvas::BoxRect&>(before.object));
    CHECK(matched.object.paragraph == before.object.paragraph);
    CHECK(matched.body == before.body);

    // Nothing stays linked; one undo step takes the match back.
    ed.select("te_lyrics");
    REQUIRE(ed.set_property("font_size", 30));
    const auto find = [&ed](const std::string& want) {
        for (const auto& el : ed.current()) {
            if (el.object.id == want) {
                return el;
            }
        }
        FAIL("no element " << want);
        return seventhslide::theme::Element{};
    };
    CHECK(find(id).object.font_size == 72);
    REQUIRE(ed.undo());
    REQUIRE(ed.undo());
    CHECK(find(id).object.font_size == before.object.font_size);

    // A title design matches the song's lyrics box; with none, it is refused.
    ed.set_context(ElementContext::Titles);
    REQUIRE(ed.insert(ObjectType::Text, ElementBinding::Upcoming));
    REQUIRE(ed.match_body_type());
    CHECK(ed.selected_item()->object.font_size == 72);
    auto bare = default_elements();
    std::erase_if(bare.song, [](const auto& el) { return el.binding == ElementBinding::Lyrics; });
    Editor none;
    none.load(bare);
    REQUIRE(none.insert(ObjectType::Text, ElementBinding::Upcoming));
    CHECK_FALSE(none.match_body_type());
}

TEST_CASE("An upcoming lines box in a Bible design is matched to the Bible box", "[theme][editor][upcoming]")
{
    Editor ed;
    ed.load(default_elements());
    ed.set_context(ElementContext::Bible);
    ed.select("te_bible_text");
    REQUIRE(ed.set_property("font_size", 66));
    REQUIRE(ed.insert(ObjectType::Text, ElementBinding::Upcoming));
    REQUIRE(ed.match_body_type());
    CHECK(ed.selected_item()->object.font_size == 66);

    // With no Bible box, it is refused, though the song has a lyrics box.
    auto bare = default_elements();
    std::erase_if(bare.bible, [](const auto& el) { return el.binding == ElementBinding::BibleText; });
    Editor none;
    none.load(bare);
    none.set_context(ElementContext::Bible);
    REQUIRE(none.insert(ObjectType::Text, ElementBinding::Upcoming));
    const auto refused = none.match_body_type();
    CHECK_FALSE(refused);
    CHECK(refused.error == "The Bible design has no Bible box to match.");
}

TEST_CASE("a theme without a Web area gets one, once, filling the canvas", "[theme][editor][web]")
{
    // Every theme saved before web pages had an area lacks one.
    auto set = default_elements();
    std::erase_if(set.web, [](const auto& el) { return el.binding == ElementBinding::WebArea; });
    Editor ed;
    ed.load(set);
    ed.set_context(ElementContext::Web);
    REQUIRE(ed.insert(ObjectType::Image, ElementBinding::WebArea));
    const auto* area = ed.selected_item();
    REQUIRE(area != nullptr);
    CHECK(area->binding == ElementBinding::WebArea);
    CHECK(area->object.x == 0);
    CHECK(area->object.w == k_reference_canvas.width);
    CHECK(area->object.h == k_reference_canvas.height);
    CHECK(area->object.object_fit == "contain");
    REQUIRE_FALSE(ed.insert(ObjectType::Image, ElementBinding::WebArea));
}

TEST_CASE("theme editor insert gives the element the type and binding asked for", "[theme][editor]")
{
    Editor ed;
    ed.load(default_elements());
    REQUIRE(ed.insert(ObjectType::Shape, ElementBinding::Static, "star"));
    const auto* shape = ed.selected_item();
    REQUIRE(shape != nullptr);
    CHECK(shape->object.type == ObjectType::Shape);
    CHECK(shape->binding == ElementBinding::Static);
    CHECK(shape->object.shape_kind == seventhslide::geom::ShapeKind::Star);

    ed.set_context(ElementContext::Bible);
    REQUIRE(ed.insert(ObjectType::Text, ElementBinding::Static));
    const auto* text = ed.selected_item();
    REQUIRE(text != nullptr);
    CHECK(text->object.type == ObjectType::Text);
    CHECK(text->binding == ElementBinding::Static);
}

TEST_CASE("theme editor load puts every context in paint order", "[theme][editor]")
{
    // Each context gets three elements stored out of z order, two of them tied.
    ElementSet set;
    for (const auto ctx : seventhslide::theme::k_element_contexts) {
        for (const auto& [id, z] : {std::pair{"c", 20}, std::pair{"a", 0}, std::pair{"b", 0}}) {
            seventhslide::theme::Element el;
            el.object.id = id;
            el.object.z = z;
            set.at(ctx).push_back(el);
        }
    }

    Editor ed;
    ed.set_context(ElementContext::Titles);
    ed.load(set);
    REQUIRE(ed.context() == ElementContext::Song);
    for (const auto ctx : seventhslide::theme::k_element_contexts) {
        ed.set_context(ctx);
        const auto& list = ed.current();
        REQUIRE(list.size() == 3);
        // Sorted by z; the tie keeps its stored order.
        CHECK(list[0].object.id == "a");
        CHECK(list[1].object.id == "b");
        CHECK(list[2].object.id == "c");
    }
}

TEST_CASE("theme editor reorder stamps z in tens", "[theme][editor]")
{
    Editor ed;
    ed.load(default_elements());
    ed.select("te_lyrics");
    REQUIRE(ed.can_reorder_selected(ZOrderOp::Forward));
    REQUIRE(ed.reorder_selected(ZOrderOp::Forward));
    REQUIRE(ed.current()[0].object.id == "te_copyright");
    REQUIRE(ed.current()[0].object.z == 0);
    REQUIRE(ed.current()[1].object.id == "te_lyrics");
    REQUIRE(ed.current()[1].object.z == 10);
    REQUIRE_FALSE(ed.can_reorder_selected(ZOrderOp::Forward));
}

TEST_CASE("theme editor geometry and JSON round-trip", "[theme][editor]")
{
    Editor ed;
    ed.load(default_elements());
    ed.select("te_lyrics");
    REQUIRE(ed.set_geometry("te_lyrics", 10.4, 20.6, 300, 200, 0));
    REQUIRE(ed.selected_item()->object.x == 10);
    REQUIRE(ed.selected_item()->object.y == 21);
    REQUIRE(ed.selected_item()->object.w == 300);

    const auto blob = ed.set().to_json();
    Editor again;
    nlohmann::json style = {{"elements", blob}};
    again.load_theme(style, {}, {}, k_reference_canvas, ElementContext::Song);
    again.select("te_lyrics");
    REQUIRE(again.selected_item() != nullptr);
    REQUIRE(again.selected_item()->object.x == 10);
    REQUIRE(again.selected_item()->object.w == 300);
    REQUIRE_FALSE(again.dirty());
}

TEST_CASE("theme editor field clamps and text persist", "[theme][editor]")
{
    Editor ed;
    ed.load(ElementSet{});
    REQUIRE(ed.insert(ObjectType::Text, ElementBinding::Static));
    REQUIRE(ed.set_property("font_size", 4));
    REQUIRE(ed.selected_item()->object.font_size == 8);
    REQUIRE(ed.set_property("width", 3));
    REQUIRE(ed.selected_item()->object.w == 8);
    REQUIRE(ed.set_property("opacity", 2.5));
    REQUIRE(ed.selected_item()->object.opacity == 1.0);
    REQUIRE(ed.set_text(ed.selected_id(), "Hello", true, false, true));
    REQUIRE(ed.selected_item()->object.text == "Hello");
    REQUIRE(ed.selected_item()->object.bold);
    REQUIRE(ed.selected_item()->object.underline);
}

TEST_CASE("A theme's typed text is one step, and the same text again none", "[theme][editor]")
{
    Editor ed;
    ed.load(ElementSet{});
    REQUIRE(ed.insert(ObjectType::Text, ElementBinding::Static));
    const auto id = ed.selected_id();
    const auto before = ed.selected_item()->object.text;
    ed.clear_selection();

    REQUIRE(ed.set_text(id, "Hello", true, true, false));
    CHECK(ed.selected_ids().empty());
    REQUIRE(ed.set_text(id, "Hello", true, true, false));
    REQUIRE(ed.undo());
    CHECK(ed.find(id)->object.text == before);
    CHECK_FALSE(ed.find(id)->object.bold);
    CHECK_FALSE(ed.find(id)->object.italic);
}

TEST_CASE("A theme's whole-box style and transition go to the selected element",
          "[theme][editor]")
{
    Editor ed;
    ed.load(ElementSet{});
    REQUIRE(ed.insert(ObjectType::Text, ElementBinding::Static));
    REQUIRE(ed.set_text(ed.selected_id(), "One", false, false, false));

    seventhslide::model::SpanAttrs attrs;
    attrs.bold = true;
    REQUIRE(ed.apply_text_attrs(attrs));
    CHECK(ed.selected_item()->object.bold);
    CHECK(ed.selected_item()->object.text == "One");

    const seventhslide::model::Transition fade{seventhslide::model::TransitionType::Fade, 300};
    REQUIRE(ed.set_transition(fade));
    CHECK(ed.selected_item()->object.transition == fade);
}

TEST_CASE("A theme's lyrics and passage boxes take a whole-box style, with no words of their own",
          "[theme][editor]")
{
    Editor ed;
    ed.load(default_elements());
    seventhslide::model::SpanAttrs bold;
    bold.bold = true;
    seventhslide::model::SpanAttrs italic;
    italic.italic = true;

    ed.select("te_lyrics");
    REQUIRE(ed.apply_text_attrs(bold));
    REQUIRE(ed.apply_text_attrs(italic));
    CHECK(ed.selected_item()->object.bold);
    CHECK(ed.selected_item()->object.italic);
    CHECK_FALSE(ed.selected_item()->object.underline);
    CHECK(ed.selected_item()->object.text.empty());
    bold.bold = false;
    REQUIRE(ed.apply_text_attrs(bold));
    CHECK_FALSE(ed.selected_item()->object.bold);
    CHECK(ed.selected_item()->object.italic);

    ed.set_context(ElementContext::Bible);
    ed.select("te_bible_text");
    REQUIRE(ed.apply_text_attrs(italic));
    CHECK(ed.selected_item()->object.italic);
}

TEST_CASE("theme editor gesture coalesces geometry into one undo", "[theme][editor]")
{
    Editor ed;
    ed.load(default_elements());
    ed.select("te_lyrics");
    const double x0 = ed.selected_item()->object.x;
    ed.begin_gesture();
    REQUIRE(ed.set_geometry("te_lyrics", x0 + 1, 0, 100, 100, 0));
    REQUIRE(ed.set_geometry("te_lyrics", x0 + 2, 0, 100, 100, 0));
    ed.end_gesture();
    REQUIRE(ed.undo());
    REQUIRE(ed.find("te_lyrics")->object.x == x0);
    REQUIRE_FALSE(ed.can_undo());
}

TEST_CASE("theme editor: a gesture that moves to another context is one undo step",
          "[theme][editor]")
{
    // The gesture's step starts as the song context alone, and takes the
    // whole set once the gesture reaches the Bible context.
    Editor ed;
    ed.load(default_elements());
    const ElementSet start = ed.set();
    const auto song = ed.current().front().object;
    ed.set_context(ElementContext::Bible);
    REQUIRE_FALSE(ed.current().empty());
    const auto bible = ed.current().front().object;
    ed.set_context(ElementContext::Song);

    ed.begin_gesture();
    REQUIRE(ed.set_geometry(song.id, song.x + 10, song.y, song.w, song.h, 0));
    ed.set_context(ElementContext::Bible);
    REQUIRE(ed.set_geometry(bible.id, bible.x + 20, bible.y, bible.w, bible.h, 0));
    ed.set_context(ElementContext::Song);
    REQUIRE(ed.set_geometry(song.id, song.x + 30, song.y, song.w, song.h, 0));
    ed.end_gesture();
    const ElementSet moved = ed.set();
    REQUIRE(moved.at(ElementContext::Song) != start.at(ElementContext::Song));
    REQUIRE(moved.at(ElementContext::Bible) != start.at(ElementContext::Bible));

    REQUIRE(ed.undo());
    CHECK(ed.set() == start);
    CHECK_FALSE(ed.can_undo());
    CHECK_FALSE(ed.dirty());
    REQUIRE(ed.redo());
    CHECK(ed.set() == moved);
}

TEST_CASE("theme editor: the style, name and tags undo in turn with element edits",
          "[theme][editor][undo]")
{
    Editor ed;
    ed.load_theme({{"elements", default_elements().to_json()}, {"verse_gap", 10}}, "Base", {},
                  k_reference_canvas, ElementContext::Song);
    REQUIRE_FALSE(ed.dirty());
    // The element model is the editor's elements, not part of the style.
    CHECK_FALSE(ed.design().style.contains("elements"));
    const auto opened = ed.design();
    const auto first = ed.current().front().object;
    REQUIRE(first.x != 123);

    REQUIRE(ed.set_geometry(first.id, 123, first.y, first.w, first.h, 0));
    auto style = ed.design().style;
    style["verse_gap"] = 30;
    REQUIRE(ed.set_style(style));
    REQUIRE(ed.set_name("Evening"));
    REQUIRE(ed.set_tags({"Advent"}));
    const auto edited = ed.design();

    REQUIRE(ed.undo());
    CHECK(ed.design().tags.empty());
    CHECK(ed.design().name == "Evening");
    REQUIRE(ed.undo());
    CHECK(ed.design().name == "Base");
    CHECK(ed.design().style["verse_gap"] == 30);
    REQUIRE(ed.undo());
    CHECK(ed.design().style["verse_gap"] == 10);
    CHECK(ed.current().front().object.x == 123);
    REQUIRE(ed.undo());
    CHECK(ed.design() == opened);
    CHECK_FALSE(ed.can_undo());
    CHECK_FALSE(ed.dirty());

    for (int i = 0; i < 4; ++i) {
        REQUIRE(ed.redo());
    }
    CHECK(ed.design() == edited);
    CHECK_FALSE(ed.can_redo());
}

TEST_CASE("theme editor: a value the theme already has is no undo step", "[theme][editor][undo]")
{
    Editor ed;
    ed.load_theme({{"verse_gap", 10}}, "Base", {"Advent"}, k_reference_canvas, ElementContext::Song);
    REQUIRE(ed.set_style({{"verse_gap", 10}}));
    REQUIRE(ed.set_name("Base"));
    REQUIRE(ed.set_tags({"Advent"}));
    CHECK_FALSE(ed.can_undo());
    CHECK_FALSE(ed.dirty());
    // Set and set back: a step each, and nothing left to save.
    REQUIRE(ed.set_name("Evening"));
    REQUIRE(ed.set_name("Base"));
    CHECK(ed.can_undo());
    CHECK_FALSE(ed.dirty());
}

TEST_CASE("theme editor: a theme without elements takes its own edits and refuses element ones",
          "[theme][editor][undo]")
{
    Editor ed;
    const nlohmann::json style = {{"background_type", "color"}, {"background_color", "#000000"}};
    ed.load_theme(style, "Dark", {}, k_reference_canvas, std::nullopt);
    CHECK_FALSE(ed.context().has_value());
    CHECK(ed.current().empty());
    CHECK(ed.design().style == style);

    CHECK_FALSE(ed.insert(ObjectType::Text, ElementBinding::Static));
    ed.set_context(ElementContext::Song);
    CHECK_FALSE(ed.context().has_value());
    CHECK_FALSE(ed.insert(ObjectType::Text, ElementBinding::Static));
    ed.select_all();
    CHECK(ed.selected_ids().empty());
    CHECK_FALSE(ed.can_undo());

    auto grey = style;
    grey["background_color"] = "#d3d3d3";
    REQUIRE(ed.set_style(grey));
    CHECK(ed.dirty());
    REQUIRE(ed.undo());
    CHECK(ed.design().style == style);
    CHECK_FALSE(ed.dirty());
    REQUIRE(ed.redo());
    CHECK(ed.design().style == grey);
}

TEST_CASE("theme editor: a context holds at most k_max_elements, and a theme without elements "
          "takes its edits",
          "[theme][editor][limits]")
{
    Editor full;
    ElementSet set;
    set.song.resize(seventhslide::theme::k_max_elements);
    for (std::size_t i = 0; i < set.song.size(); ++i) {
        set.song[i].object.id = "e" + std::to_string(i);
        set.song[i].object.z = static_cast<int>(i);
    }
    full.load(set);
    CHECK_FALSE(full.insert(ObjectType::Text, ElementBinding::Static));
    CHECK(full.current().size() == seventhslide::theme::k_max_elements);
    // A theme-wide edit is no element, and goes through.
    CHECK(full.set_name("Full"));

    Editor background;
    background.load_theme({{"background_color", "#000000"}}, "Dark", {}, k_reference_canvas,
                          std::nullopt);
    REQUIRE(background.set_style({{"background_color", "#d3d3d3"}}));
    REQUIRE(background.set_name("Night"));
    REQUIRE(background.set_tags({"evening"}));
    CHECK(background.design().style["background_color"] == "#d3d3d3");
    CHECK(background.design().name == "Night");
}

TEST_CASE("theme editor: a theme-wide edit inside a gesture joins its undo step",
          "[theme][editor][undo]")
{
    Editor ed;
    ed.load_theme({{"elements", default_elements().to_json()}}, "Base", {}, k_reference_canvas,
                  ElementContext::Song);
    const auto opened = ed.design();
    const auto first = ed.current().front().object;

    ed.begin_gesture();
    REQUIRE(ed.set_geometry(first.id, first.x + 10, first.y, first.w, first.h, 0));
    REQUIRE(ed.set_name("Evening"));
    REQUIRE(ed.set_geometry(first.id, first.x + 20, first.y, first.w, first.h, 0));
    ed.end_gesture();
    REQUIRE(ed.undo());
    CHECK(ed.design() == opened);
    CHECK_FALSE(ed.can_undo());
}

TEST_CASE("binding helpers match the insert menu", "[theme][elements][binding]")
{
    using seventhslide::theme::binding_fits_context;
    using seventhslide::theme::binding_is_exclusive;
    using seventhslide::theme::element_context_from_string;

    REQUIRE(element_context_from_string("behavior") == ElementContext::Song);
    REQUIRE(element_context_from_string("bible") == ElementContext::Bible);
    REQUIRE(binding_is_exclusive(ElementBinding::Lyrics));
    REQUIRE(binding_is_exclusive(ElementBinding::VideoArea));
    REQUIRE_FALSE(binding_is_exclusive(ElementBinding::Indicator));
    REQUIRE(binding_fits_context(ElementContext::Song, ElementBinding::Lyrics));
    REQUIRE_FALSE(binding_fits_context(ElementContext::Bible, ElementBinding::Lyrics));
    REQUIRE(binding_fits_context(ElementContext::Song, ElementBinding::Indicator));
    REQUIRE(binding_fits_context(ElementContext::Titles, ElementBinding::Indicator));
    REQUIRE_FALSE(binding_fits_context(ElementContext::Bible, ElementBinding::Indicator));
    REQUIRE(binding_fits_context(ElementContext::Video, ElementBinding::Countdown));
    REQUIRE_FALSE(binding_fits_context(ElementContext::Image, ElementBinding::Countdown));
    REQUIRE(binding_fits_context(ElementContext::Live, ElementBinding::VideoArea));
    REQUIRE_FALSE(binding_fits_context(ElementContext::Image, ElementBinding::VideoArea));
    // Audio is no context: its name is no context's.
    REQUIRE(element_context_from_string("audio") == ElementContext::Song);
    REQUIRE(element_context_from_string("live") == ElementContext::Live);
    REQUIRE_FALSE(binding_fits_context(ElementContext::Song, ElementBinding::VideoArea));
    REQUIRE(binding_is_exclusive(ElementBinding::WebArea));
    REQUIRE(binding_fits_context(ElementContext::Web, ElementBinding::WebArea));
    REQUIRE_FALSE(binding_fits_context(ElementContext::Video, ElementBinding::WebArea));
    REQUIRE_FALSE(binding_fits_context(ElementContext::Bible, ElementBinding::WebArea));
    REQUIRE(seventhslide::theme::element_binding_from_string("web_area") == ElementBinding::WebArea);
    REQUIRE(seventhslide::theme::to_string(ElementBinding::WebArea) == "web_area");
}

// The slide editor offers a control only where it changes what paints.
TEST_CASE("An object is offered the controls that change how it paints", "[theme][elements][binding]")
{
    using seventhslide::theme::object_controls;
    using seventhslide::theme::ObjectControls;

    const auto text = object_controls(ObjectType::Text, ElementBinding::Static);
    CHECK(text == ObjectControls{.runs = true, .weight = true, .font = true, .color = true,
                                 .align = true, .effects = true, .fill = true});
    // A lyrics body keeps its frame; a clock has no runs; a table no frame.
    CHECK(object_controls(ObjectType::Text, ElementBinding::Lyrics) == text);
    CHECK(object_controls(ObjectType::Clock, ElementBinding::Static)
          == ObjectControls{.weight = true, .font = true, .color = true, .align = true,
                            .clock = true, .effects = true, .fill = true});
    CHECK(object_controls(ObjectType::Table, ElementBinding::Static)
          == ObjectControls{.font = true, .color = true, .align = true});
    CHECK(object_controls(ObjectType::Shape, ElementBinding::Static)
          == ObjectControls{.shape = true, .effects = true, .fill = true});
    CHECK(object_controls(ObjectType::Indicator, ElementBinding::Indicator)
          == ObjectControls{.font = true, .color = true, .align = true, .indicator = true,
                            .effects = true, .fill = true});
    // A countdown's time is the video's: no 24-hour or seconds.
    CHECK_FALSE(object_controls(ObjectType::Clock, ElementBinding::Countdown).clock);
    CHECK(object_controls(ObjectType::Clock, ElementBinding::Countdown).fill);
    // A picture fits; the areas paint what the service brings, with no frame.
    CHECK(object_controls(ObjectType::Image, ElementBinding::Static)
          == ObjectControls{.fit = true, .effects = true});
    CHECK(object_controls(ObjectType::Video, ElementBinding::Static)
          == ObjectControls{.fit = true, .effects = true});
    CHECK(object_controls(ObjectType::Image, ElementBinding::ImageArea) == ObjectControls{.fit = true});
    CHECK(object_controls(ObjectType::Image, ElementBinding::VideoArea) == ObjectControls{});
    CHECK(object_controls(ObjectType::Image, ElementBinding::WebArea) == ObjectControls{.fit = true});
    // An upcoming lines box is styled as a lyrics box is.
    CHECK(object_controls(ObjectType::Text, ElementBinding::Upcoming) == text);
}

TEST_CASE("theme editor groups, aligns, and locks the selection", "[theme][editor][layout]")
{
    using seventhslide::canvas::Align;
    using seventhslide::canvas::FlipAxis;
    Editor ed;
    ed.load(default_elements());
    REQUIRE(ed.insert(ObjectType::Text, ElementBinding::Static));
    const auto a = ed.selected_id();
    REQUIRE(ed.set_geometry(a, 40, 40, 80, 40, 0));
    REQUIRE(ed.insert(ObjectType::Text, ElementBinding::Static));
    const auto b = ed.selected_id();
    REQUIRE(ed.set_geometry(b, 200, 80, 80, 40, 0));

    ed.select_ids({a, b});
    REQUIRE(ed.can_group_selected());
    REQUIRE(ed.group_selected());
    ed.clear_selection();
    ed.select(a);
    REQUIRE(ed.selected_ids().size() == 2);

    REQUIRE(ed.align_selected(Align::Top));
    REQUIRE(ed.find(a)->object.y == ed.find(b)->object.y);
    REQUIRE(ed.undo());

    ed.select_ids({a, b});
    REQUIRE(ed.flip_selected(FlipAxis::Horizontal));
    REQUIRE(ed.find(a)->object.flip_h);

    REQUIRE(ed.set_selected_locked(true));
    REQUIRE(ed.selection_locked());
    REQUIRE_FALSE(ed.delete_selected());
    REQUIRE(ed.set_selected_locked(false));
    REQUIRE(ed.ungroup_selected());
    REQUIRE_FALSE(ed.can_ungroup_selected());
}

TEST_CASE("a failed group leaves every object as it was", "[freeform][edit][layout]")
{
    std::vector<seventhslide::freeform::Object> list(2);
    list[0].id = "a";
    list[1].id = "b";
    // Two ids asked for, one present: nothing may be tagged.
    REQUIRE_FALSE(seventhslide::canvas::list_group(list, {"a", "missing"}, "g1"));
    REQUIRE(list[0].group_id.empty());
    REQUIRE(list[1].group_id.empty());
}

TEST_CASE("theme editor takes only the vertical alignments the ribbon offers", "[theme][editor]")
{
    Editor ed;
    ed.load(ElementSet{});
    REQUIRE(ed.insert(ObjectType::Text, ElementBinding::Static));
    // Stored themes may say "center" (read as middle); the editor takes only
    // the names the ribbon offers.
    REQUIRE_FALSE(ed.set_property("valign", "center"));
    CHECK(ed.selected_item()->object.vertical_align == "middle");
    REQUIRE(ed.set_property("valign", "top"));
    CHECK(ed.selected_item()->object.vertical_align == "top");
}
