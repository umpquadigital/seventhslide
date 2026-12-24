#include <catch2/catch_test_macros.hpp>

#include <seventhslide/build/slide_builder.hpp>
#include <seventhslide/layout/overlays.hpp>
#include <seventhslide/layout/text_measurer.hpp>
#include <seventhslide/model/rich_text.hpp>
#include <seventhslide/scene/freeform_convert.hpp>
#include <seventhslide/scene/scene_builder.hpp>
#include <seventhslide/theme/conditions.hpp>
#include <seventhslide/theme/element_properties.hpp>
#include <seventhslide/theme/show_values.hpp>
#include <seventhslide/theme/theme_elements.hpp>

#include "scene_test_helpers.hpp"
#include "theme_test_helpers.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace th = seventhslide::test;

using nlohmann::json;
using seventhslide::build::BuildKind;
using seventhslide::build::SlideBuildInput;
using seventhslide::build::SlideBuildResult;
using seventhslide::freeform::ObjectType;
using seventhslide::layout::ApproxTextMeasurer;
using seventhslide::layout::song_template_vars;
using seventhslide::model::ContentKind;
using seventhslide::model::OutputConfig;
using seventhslide::scene::build_scene_frame;
using seventhslide::scene::document_from_build;
using seventhslide::scene::SceneFrame;
using seventhslide::scene::SceneMode;
using seventhslide::test::element_text;
using seventhslide::theme::Comparison;
using seventhslide::theme::Condition;
using seventhslide::theme::conditions_from_json;
using seventhslide::theme::conditions_met;
using seventhslide::theme::conditions_to_json;
using seventhslide::theme::Element;
using seventhslide::theme::ElementBinding;
using seventhslide::theme::make_element;
using seventhslide::theme::set_element_property;
using seventhslide::theme::ShowConditions;
using seventhslide::theme::SlideRule;
using seventhslide::theme::value_pool;
using seventhslide::theme::when_song_shows_copyright;

namespace {

[[nodiscard]] ShowConditions when(std::string value, Comparison comparison, std::string to = {})
{
    return {.list = {{std::move(value), comparison, std::move(to)}}};
}

/// A text box ``id`` that says ``text``, under everything else.
[[nodiscard]] Element box(std::string id, std::string text, ShowConditions conditions = {})
{
    auto el = th::title_text_element(std::move(text));
    el.object.id = std::move(id);
    el.conditions = std::move(conditions);
    return el;
}

[[nodiscard]] SlideBuildInput song_input(const std::string& order)
{
    OutputConfig oc;
    oc.id = "out-main";
    oc.name = "Main";
    th::set_look(oc, {{"width_px", 1600}, {"height_px", 500}, {"font_size", 48}});
    auto in = th::song_input(
        "---[Verse:1]---\nOne\n---[Verse:2]---\nTwo\n---[Chorus:1]---\nSing\n", order, {oc});
    in.song.title = "Amazing Grace";
    return in;
}

[[nodiscard]] SceneFrame song_frame(const SlideBuildInput& in, const SlideBuildResult& built,
                                    int slide, std::string message = {})
{
    seventhslide::scene::SceneExtras extras;
    extras.values = song_template_vars(in.song);
    extras.message = std::move(message);
    return build_scene_frame(
        {built.outputs.at(0), SceneMode::Song, 1920, 1080, slide, std::move(extras)});
}

/// The song's slides that show ``shows`` (0-based).
template <class Shows>
[[nodiscard]] std::vector<int> slides_showing(const SlideBuildInput& in, Shows&& shows)
{
    ApproxTextMeasurer measurer;
    const auto built = build_slides(in, measurer);
    std::vector<int> out;
    for (int i = 0; i < built.outputs.at(0).slide_count(); ++i) {
        if (shows(song_frame(in, built, i))) {
            out.push_back(i);
        }
    }
    return out;
}

[[nodiscard]] std::string overlay_text(const SceneFrame& frame)
{
    std::string out;
    for (const auto& overlay : frame.overlay.boxes) {
        for (const auto& line : overlay.lines) {
            out += seventhslide::model::plain_text(line);
        }
    }
    return out;
}

}  // namespace

TEST_CASE("A condition compares a value with what it is set to", "[theme][conditions]")
{
    const auto values = value_pool(
        {{"current-verse-num", "2"}, {"song-title", " Amazing Grace "}, {"songbook-number:hymnal", "108b"}});
    const auto met = [&](std::string value, Comparison comparison, std::string to = {}) {
        return conditions_met(when(std::move(value), comparison, std::move(to)), values);
    };
    CHECK(met("song-title", Comparison::Is, "amazing grace"));
    CHECK_FALSE(met("song-title", Comparison::Is, "amazing"));
    CHECK(met("song-title", Comparison::IsNot, "amazing"));
    CHECK_FALSE(met("song-title", Comparison::IsNot, "AMAZING GRACE"));
    CHECK(met("song-title", Comparison::Contains, "GRACE"));
    CHECK_FALSE(met("song-title", Comparison::Contains, "hope"));
    CHECK_FALSE(met("song-title", Comparison::Contains, ""));
    CHECK(met("current-verse-num", Comparison::More, "1"));
    CHECK_FALSE(met("current-verse-num", Comparison::More, "2"));
    CHECK(met("current-verse-num", Comparison::Less, "10"));
    CHECK_FALSE(met("current-verse-num", Comparison::Less, "2"));
    CHECK(met("Songbook-Number: \"Hymnal\"", Comparison::More, "100"));
    CHECK(met("authors", Comparison::Empty));
    CHECK_FALSE(met("authors", Comparison::NotEmpty));
    CHECK(met("song-title", Comparison::NotEmpty));
    CHECK_FALSE(met("song-title", Comparison::Empty));
    // Words have no size.
    CHECK_FALSE(met("song-title", Comparison::More, "1"));
    CHECK_FALSE(met("song-title", Comparison::Less, "1"));
    CHECK_FALSE(met("current-verse-num", Comparison::More, "one"));
    // A book the song is not in has an empty number.
    CHECK(met("songbook-number:Psalter", Comparison::Empty));
    // A value not known meets nothing.
    for (const auto comparison : {Comparison::Is, Comparison::IsNot, Comparison::More, Comparison::Less,
                                  Comparison::Contains, Comparison::Empty, Comparison::NotEmpty}) {
        INFO(to_string(comparison));
        CHECK_FALSE(met("no-such", comparison));
        CHECK_FALSE(met("", comparison));
    }
}

TEST_CASE("Every condition must be met, or any one", "[theme][conditions]")
{
    const auto values = value_pool({{"key", "G"}, {"capo", "2"}});
    ShowConditions both{.list = {{"key", Comparison::Is, "G"}, {"capo", Comparison::More, "5"}}};
    CHECK_FALSE(conditions_met(both, values));
    both.any = true;
    CHECK(conditions_met(both, values));
    both.list.erase(both.list.begin());
    CHECK_FALSE(conditions_met(both, values));
    // With none, it shows.
    both.list.clear();
    CHECK(conditions_met(both, values));
    CHECK(conditions_met({}, {}));
}

TEST_CASE("An element's conditions are stored with it", "[theme][conditions]")
{
    auto el = make_element(ObjectType::Text, ElementBinding::Static, "te9", {1920, 1080});
    CHECK_FALSE(json(el).contains("conditions"));
    CHECK(json(el).get<Element>().conditions == ShowConditions{});

    el.conditions = {.list = {{"current-verse-num", Comparison::More, "1"},
                              {"key", Comparison::IsNot, "G"},
                              {"capo", Comparison::Empty, ""}},
                     .any = true};
    CHECK(json(el).at("conditions")
          == json{{"any", true},
                  {"list",
                   {{{"value", "current-verse-num"}, {"compare", "more"}, {"to", "1"}},
                    {{"value", "key"}, {"compare", "is_not"}, {"to", "G"}},
                    {{"value", "capo"}, {"compare", "empty"}, {"to", ""}}}}});
    CHECK(json(el).get<Element>() == el);
    for (const auto comparison : {Comparison::Is, Comparison::IsNot, Comparison::More, Comparison::Less,
                                  Comparison::Contains, Comparison::Empty, Comparison::NotEmpty}) {
        const auto one = when("key", comparison, "G");
        CHECK(conditions_from_json(conditions_to_json(one)) == one);
    }
}

TEST_CASE("Damaged conditions hide their element", "[theme][conditions]")
{
    const json good = {{"value", "key"}, {"compare", "is"}, {"to", "G"}};
    const auto changed = [&good](const char* key, const json& value) {
        json entry = good;
        entry[key] = value;
        return json{{"any", true}, {"list", {good, entry}}};
    };
    json no_to = good;
    no_to.erase("to");
    const std::vector<json> damaged = {
        nullptr,
        true,
        "key",
        json::array({good}),
        json::object(),
        {{"list", {good}}},
        {{"any", "yes"}, {"list", {good}}},
        {{"any", false}, {"list", good}},
        {{"any", false}, {"list", json::array({"key"})}},
        {{"any", false}, {"list", json::array({no_to})}},
        changed("value", 3),
        changed("value", ""),
        changed("value", std::string(201, 'x')),
        changed("compare", nullptr),
        changed("compare", "resembles"),
        changed("to", 1),
        changed("to", std::string(201, 'x')),
        {{"any", true}, {"list", std::vector<json>(17, good)}},
    };
    const auto values = value_pool({{"key", "G"}});
    auto el = make_element(ObjectType::Text, ElementBinding::Static, "te9", {1920, 1080});
    const auto as_was = el;
    for (const auto& conditions : damaged) {
        INFO(conditions.dump());
        auto stored = json(el);
        stored["conditions"] = conditions;
        const auto read = stored.get<Element>();
        CHECK_FALSE(element_shows(read, 0, 1, values));
        // And stays hidden once stored again.
        CHECK_FALSE(element_shows(json(read).get<Element>(), 0, 1, values));
        // An editor is refused them.
        CHECK_FALSE(set_element_property(el, "conditions", conditions));
        CHECK(el == as_was);
    }
    auto stored = json(el);
    stored["conditions"] = {{"any", true}, {"list", std::vector<json>(16, good)}};
    CHECK(element_shows(stored.get<Element>(), 0, 1, values));
}

TEST_CASE("The sidebar's Only when is over an element's conditions", "[theme][conditions][properties]")
{
    auto el = make_element(ObjectType::Text, ElementBinding::Static, "te9", {1920, 1080});
    const auto shown = [&el] { return element_property_values(el).at("show_when"); };
    CHECK(shown() == "always");
    REQUIRE(set_element_property(el, "show_when", "song_copyright"));
    CHECK(el.conditions == when_song_shows_copyright());
    CHECK(shown() == "song_copyright");
    REQUIRE(set_element_property(el, "conditions", conditions_to_json(when("key", Comparison::Is, "G"))));
    CHECK(shown() == "custom");
    // Picking what it reads changes nothing.
    REQUIRE(set_element_property(el, "show_when", "custom"));
    CHECK(el.conditions == when("key", Comparison::Is, "G"));
    REQUIRE(set_element_property(el, "show_when", "always"));
    CHECK(el.conditions == ShowConditions{});
    CHECK_FALSE(set_element_property(el, "show_when", "sometimes"));
}

TEST_CASE("An element shows on the slides whose values meet its conditions", "[scene][conditions]")
{
    auto in = song_input("t1 v1 v2 c1");
    auto design = th::design_of(in.outputs[0]);
    th::add_element(design.song, box("te_later", "later", when("current-verse-num", Comparison::More, "1")));
    th::add_element(design.song, box("te_chorus", "chorus", when("current-verse-type", Comparison::Is, "chorus")));
    auto shape = make_element(ObjectType::Shape, ElementBinding::Static, "te_shape", {1920, 1080});
    shape.conditions = when("next-verse", Comparison::NotEmpty);
    th::add_element(design.song, shape);
    th::use_design(in.outputs[0], design);

    const auto with = [](const char* id) {
        return [id](const SceneFrame& frame) {
            return std::ranges::any_of(frame.objects, [&](const auto& so) { return so.id == id; });
        };
    };
    CHECK(slides_showing(in, with("te_later")) == std::vector<int>{2});
    CHECK(slides_showing(in, with("te_chorus")) == std::vector<int>{3});
    CHECK(slides_showing(in, with("te_shape")) == std::vector<int>{1, 2});
}

TEST_CASE("Title text shows by its slide rule and conditions", "[scene][conditions][title]")
{
    auto in = song_input("t1 v1 t1 v2");
    auto design = th::design_of(in.outputs[0]);
    auto first = box("te_first", "First.");
    first.visibility = {SlideRule::First, 1};
    auto last = box("te_last", "Last.");
    last.visibility = {SlideRule::Last, 1};
    design.titles = {first, last, box("te_two", "Before verse 2.", when("next-verse-num", Comparison::Is, "2")),
                     box("te_keyed", "In {key}.", when("key", Comparison::NotEmpty))};
    th::use_design(in.outputs[0], design);

    const auto titles = [&in] {
        ApproxTextMeasurer measurer;
        const auto built = build_slides(in, measurer);
        std::vector<std::string> out;
        for (int i = 0; i < built.outputs.at(0).slide_count(); ++i) {
            out.push_back(overlay_text(song_frame(in, built, i)));
        }
        return out;
    };
    CHECK(titles() == std::vector<std::string>{"First.", "", "Last.Before verse 2.", ""});
    in.song.key = "G";
    CHECK(titles() == std::vector<std::string>{"First.In G.", "", "Last.Before verse 2.In G.", ""});

    // The same across a theme chip: the title slides are counted together.
    in.song.verse_order = "t1 v1 TH1 t1 v2";
    in.song.theme_map = {
        {"active", "a1"},
        {"arrangements",
         json::array({json{{"id", "a1"},
                           {"name", "Default"},
                           {"order", in.song.verse_order},
                           {"chips",
                            {{"TH1",
                              {{"out-main",
                                {{"song", {{"theme", in.outputs[0].song_themes.front().id}}}}}}}}}}})}};
    CHECK(titles() == std::vector<std::string>{"First.In G.", "", "Last.Before verse 2.In G.", ""});
}

TEST_CASE("A title slide with no text to show has the opening lines", "[scene][conditions][title]")
{
    auto in = song_input("t1 v1 v2");
    th::set_look(in.outputs[0], {{"follow_lines", 2}, {"title_slide_show_lines", true}});
    auto design = th::design_of(in.outputs[0]);
    design.titles = {box("te_keyed", "In {key}", when("key", Comparison::NotEmpty))};
    // The lyrics box is for the song's second slide on; its rule does not
    // count a title slide.
    th::element_in(design.song, "te_lyrics").visibility = {SlideRule::ExceptFirst, 1};
    th::use_design(in.outputs[0], design);

    ApproxTextMeasurer measurer;
    const auto title = [&] { return song_frame(in, build_slides(in, measurer), 0); };
    const auto lines = title();
    CHECK(lines.overlay.empty());
    REQUIRE(lines.text.has_value());
    CHECK(seventhslide::model::plain_text(lines.text->lines.at(0).runs) == "One");

    in.song.key = "G";
    const auto text = title();
    CHECK(overlay_text(text) == "In G");
    CHECK_FALSE(text.text.has_value());

    // A condition of the lyrics box holds on the title slide too.
    in.song.key.clear();
    th::element_in(design.song, "te_lyrics").conditions = when("key", Comparison::NotEmpty);
    th::use_design(in.outputs[0], design);
    CHECK_FALSE(title().text.has_value());
}

TEST_CASE("Title text that ignores a blank still has the title slide to itself",
          "[scene][conditions][title][blank]")
{
    auto in = song_input("t1 v1");
    th::set_look(in.outputs[0], {{"follow_lines", 2}, {"title_slide_show_lines", true}});
    auto design = th::design_of(in.outputs[0]);
    design.titles = {box("te_keyed", "In {key}", when("key", Comparison::NotEmpty))};
    design.titles.front().ignore_blank = true;
    th::use_design(in.outputs[0], design);
    ApproxTextMeasurer measurer;
    const auto title = [&] { return song_frame(in, build_slides(in, measurer), 0); };

    // Hidden by its condition, it gives way to the opening lines, and a blank
    // leaves nothing of it.
    auto frame = title();
    CHECK(frame.text.has_value());
    seventhslide::scene::apply_scene_blank(frame);
    CHECK(frame.objects.empty());

    in.song.key = "G";
    frame = title();
    CHECK_FALSE(frame.text.has_value());
    CHECK(element_text(frame, "te_keyed") == "In G");
    seventhslide::scene::apply_scene_blank(frame);
    CHECK(element_text(frame, "te_keyed") == "In G");
}

TEST_CASE("A stage message shows where its box does", "[scene][conditions][message]")
{
    auto in = song_input("t1 v1 c1");
    th::set_look(in.outputs[0], {{"follow_lines", 2}, {"title_slide_show_lines", true}});
    auto design = th::design_of(in.outputs[0]);
    th::add_element(design.song, box("te_chorus", "{alert-message}",
                                     when("current-verse-type", Comparison::Is, "Chorus")));
    design.titles = {box("te_title", "{alert-message}")};
    design.titles.front().ignore_blank = true;
    th::use_design(in.outputs[0], design);
    ApproxTextMeasurer measurer;
    const auto built = build_slides(in, measurer);
    const auto has = [](const SceneFrame& frame, std::string_view id) {
        return std::ranges::any_of(frame.objects, [&](const auto& so) { return so.id == id; });
    };

    CHECK_FALSE(has(song_frame(in, built, 1, "Go"), "te_chorus"));
    CHECK_FALSE(has(song_frame(in, built, 2), "te_chorus"));
    CHECK(element_text(song_frame(in, built, 2, "Go"), "te_chorus") == "Go");

    // On a title slide it is not title text, and one that ignores a blank stays.
    auto up = song_frame(in, built, 0, "Go");
    CHECK(up.text.has_value());
    CHECK(element_text(up, "te_title") == "Go");
    seventhslide::scene::apply_scene_blank(up);
    CHECK(element_text(up, "te_title") == "Go");
    const auto down = song_frame(in, built, 0);
    CHECK(down.text.has_value());
    CHECK_FALSE(has(down, "te_title"));
}

TEST_CASE("Hidden lyrics leave the song's slides as they are", "[scene][conditions]")
{
    auto in = song_input("v1 v2 c1");
    ApproxTextMeasurer measurer;
    const auto plain = build_slides(in, measurer);

    auto design = th::design_of(in.outputs[0]);
    th::element_in(design.song, "te_lyrics").conditions =
        when("current-verse-type", Comparison::IsNot, "Chorus");
    th::use_design(in.outputs[0], design);
    const auto built = build_slides(in, measurer);
    CHECK(built.outputs[0].slide_count() == plain.outputs[0].slide_count());
    CHECK(built.outputs[0].line_to_slide == plain.outputs[0].line_to_slide);
    CHECK(slides_showing(in, [](const SceneFrame& frame) { return frame.text.has_value(); })
          == std::vector<int>{0, 1});

    th::element_in(design.song, "te_lyrics").conditions = {};
    th::element_in(design.song, "te_lyrics").visibility = {SlideRule::Last, 1};
    th::use_design(in.outputs[0], design);
    CHECK(slides_showing(in, [](const SceneFrame& frame) { return frame.text.has_value(); })
          == std::vector<int>{2});

    // A second lyrics box, which only a file can have, is the one laid out: its
    // conditions decide, not the first's.
    th::element_in(design.song, "te_lyrics").visibility = {};
    auto second = th::element_in(design.song, "te_lyrics");
    second.object.id = "te_lyrics2";
    second.conditions = {.list = {Condition{}}};
    design.song.push_back(second);
    th::use_design(in.outputs[0], design);
    CHECK(slides_showing(in, [](const SceneFrame& frame) { return frame.text.has_value(); }).empty());
}

TEST_CASE("A passage and a media area hide by their conditions", "[scene][conditions]")
{
    ApproxTextMeasurer measurer;
    auto in = song_input("v1");
    in.kind = BuildKind::Bible;
    in.selection.kind = ContentKind::Bible;
    in.bible.chapter = 3;
    in.bible.verses = {{16, "For God so loved"}};
    const auto never = when("current-verse-num", Comparison::Is, "17");
    const auto passage = [&](ShowConditions conditions) {
        auto design = th::design_of(in.outputs[0]);
        th::element_in(design.bible, "te_bible_text").conditions = std::move(conditions);
        th::use_design(in.outputs[0], design);
        const auto built = build_slides(in, measurer);
        return build_scene_frame({built.outputs[0], SceneMode::Bible, 1920, 1080, 0, {}});
    };
    CHECK(passage(when("current-verse-num", Comparison::Is, "16")).text.has_value());
    CHECK_FALSE(passage(never).text.has_value());

    const auto shows_media = [&](ContentKind kind, SceneMode mode, ShowConditions conditions) {
        auto design = th::design_of(in.outputs[0]);
        th::element_in(design.image, "te_image_area").conditions = conditions;
        th::element_in(design.video, "te_video_area").conditions = conditions;
        th::element_in(design.web, "te_web_area").conditions = conditions;
        th::element_in(design.live, "te_live_area").conditions = conditions;
        th::use_design(in.outputs[0], design);
        SlideBuildInput media;
        media.selection.kind = kind;
        media.outputs = in.outputs;
        const auto built = build_slides(media, measurer);
        seventhslide::scene::SceneExtras extras;
        extras.image.emplace();
        extras.video.emplace();
        extras.web.emplace();
        extras.live.emplace();
        const auto frame =
            build_scene_frame({built.outputs[0], mode, 1920, 1080, 0, std::move(extras)});
        CHECK(frame.background.color == "#000000");
        return mode == SceneMode::Image   ? frame.image->area.enabled
               : mode == SceneMode::Video ? frame.video->area.enabled
               : mode == SceneMode::Web   ? frame.web->area.enabled
                                          : frame.live->area.enabled;
    };
    for (const auto& [kind, mode] : {std::pair{ContentKind::Image, SceneMode::Image},
                                     std::pair{ContentKind::Video, SceneMode::Video},
                                     std::pair{ContentKind::Web, SceneMode::Web},
                                     std::pair{ContentKind::Live, SceneMode::Live}}) {
        CHECK(shows_media(kind, mode, {}));
        CHECK_FALSE(shows_media(kind, mode, never));
    }
}

TEST_CASE("A song's slides say their number and how often their verse has played",
          "[scene][conditions][values]")
{
    auto in = song_input("t1 v1 c1 v2 c1");
    auto design = th::design_of(in.outputs[0]);
    th::add_element(design.song,
                    box("te_place", "{slide-num}/{slide-count} {current-verse-plays} {output-name}"));
    th::add_element(design.song, box("te_end", "end", when("last-slide", Comparison::NotEmpty)));
    th::add_element(design.song, box("te_again", "again", when("current-verse-plays", Comparison::More, "1")));
    th::use_design(in.outputs[0], design);
    const auto built = [&in] {
        ApproxTextMeasurer measurer;
        return build_slides(in, measurer);
    }();
    std::vector<std::string> places;
    for (int i = 1; i < built.outputs.at(0).slide_count(); ++i) {
        const auto frame = song_frame(in, built, i);
        places.push_back(element_text(frame, "te_place") + element_text(frame, "te_end")
                         + element_text(frame, "te_again"));
    }
    // Numbered as an indicator does: the title slide is its design's own, and
    // is no verse.
    CHECK(places
          == std::vector<std::string>{"1/4 1 Main", "2/4 1 Main", "3/4 1 Main", "4/4 2 Mainendagain"});
}

TEST_CASE("Lyrics with no sections play none again", "[scene][conditions][values]")
{
    auto in = song_input("v1");
    in.song.lyrics = "One\n\nTwo\n\nThree\n";
    auto design = th::design_of(in.outputs[0]);
    th::add_element(design.song, box("te_again", "again", when("current-verse-plays", Comparison::NotEmpty)));
    th::use_design(in.outputs[0], design);
    ApproxTextMeasurer measurer;
    REQUIRE(build_slides(in, measurer).outputs.at(0).slide_count() > 1);
    CHECK(slides_showing(in, [](const SceneFrame& frame) {
              return !element_text(frame, "te_again").empty();
          }).empty());
}

TEST_CASE("An image folder's slides are its pictures", "[scene][conditions][values]")
{
    ApproxTextMeasurer measurer;
    SlideBuildInput in;
    in.selection.kind = ContentKind::Image;
    in.outputs = song_input("v1").outputs;
    auto design = th::design_of(in.outputs[0]);
    th::add_element(design.image, box("te_place", "{media-title} {slide-num}/{slide-count}"));
    auto after = box("te_after", "after");
    after.visibility = {SlideRule::ExceptFirst, 1};
    th::add_element(design.image, after);
    th::use_design(in.outputs[0], design);
    const auto built = build_slides(in, measurer);
    const auto picture = [&built](int index) {
        seventhslide::scene::SceneExtras extras;
        extras.values = {{"media-title", "Camp"}};
        extras.image.emplace();
        extras.image->index = index;
        extras.image->count = 3;
        return build_scene_frame(
            {built.outputs.at(0), SceneMode::Image, 1920, 1080, 0, std::move(extras)});
    };
    CHECK(element_text(picture(0), "te_place") == "Camp 1/3");
    CHECK(element_text(picture(0), "te_after").empty());
    CHECK(element_text(picture(2), "te_place") == "Camp 3/3");
    CHECK(element_text(picture(2), "te_after") == "after");
}

TEST_CASE("A slide with no number has none to show", "[scene][conditions][values]")
{
    ApproxTextMeasurer measurer;
    SlideBuildInput in;
    in.selection.kind = ContentKind::Video;
    in.outputs = song_input("v1").outputs;
    auto design = th::design_of(in.outputs[0]);
    th::add_element(design.video, box("te_place", "On {output-name}{slide-num}{slide-count}"));
    th::use_design(in.outputs[0], design);
    const auto built = build_slides(in, measurer);
    CHECK(element_text(build_scene_frame({built.outputs.at(0), SceneMode::Video, 1920, 1080, 0, {}}),
                       "te_place")
          == "On Main");

    auto song = song_input("t1 v1");
    design = th::design_of(song.outputs[0]);
    design.titles = {box("te_title", "Plays{current-verse-plays}")};
    th::use_design(song.outputs[0], design);
    CHECK(overlay_text(song_frame(song, build_slides(song, measurer), 0)) == "Plays");
}

TEST_CASE("A conversion keeps what each slide's conditions show", "[freeform][convert][conditions]")
{
    ApproxTextMeasurer measurer;
    auto in = song_input("v1 v2");
    auto design = th::design_of(in.outputs[0]);
    th::add_element(design.song, box("te_place", "Slide {slide-num}"));
    th::add_element(design.song, box("te_typed", "Then { Next-Verse }\nor {-Next-Verse-Num}"));
    th::add_element(design.song, box("te_later", "On {current-verse}",
                                     when("current-verse-num", Comparison::More, "1")));
    th::use_design(in.outputs[0], design);
    seventhslide::scene::FreeformConvertOptions opts;
    opts.values = song_template_vars(in.song);
    const auto doc = document_from_build(build_slides(in, measurer), in.outputs, measurer, opts);
    const auto slides_with = [&doc](std::string_view text) {
        std::vector<bool> out;
        for (const auto& slide : doc.decks.at(0).slides) {
            out.push_back(std::ranges::any_of(slide.objects, [text](const auto& o) {
                return o.text.find(text) != std::string::npos;
            }));
        }
        return out;
    };
    CHECK(slides_with("On {current-verse}") == std::vector<bool>{false, true});
    // Only a song's section tokens stay tokens in a Freeform document.
    CHECK(slides_with("Slide 2") == std::vector<bool>{false, true});
    // However it was typed, it is one a Freeform item fills.
    CHECK(slides_with("Then {next-verse}") == std::vector<bool>{true, true});
    CHECK(slides_with("or {-next-verse-num}") == std::vector<bool>{true, true});
}

TEST_CASE("A converted title slide has the text it showed", "[freeform][convert][conditions]")
{
    ApproxTextMeasurer measurer;
    auto in = song_input("t1 v1");
    th::set_look(in.outputs[0], {{"follow_lines", 2}, {"title_slide_show_lines", true}});
    auto design = th::design_of(in.outputs[0]);
    design.titles = {box("te_title", "Then {Next-Verse}")};
    th::use_design(in.outputs[0], design);
    const auto converted = [&] {
        return document_from_build(build_slides(in, measurer), in.outputs, measurer,
                                   {.values = song_template_vars(in.song)})
            .decks.at(0)
            .slides.at(0)
            .objects;
    };
    REQUIRE(converted().size() == 1);
    CHECK(converted().front().text.find("Then Verse 1") != std::string::npos);
    // Title text that comes to nothing gives way to the opening lines.
    design.titles = {box("te_title", "{-capo}")};
    th::use_design(in.outputs[0], design);
    REQUIRE(converted().size() == 1);
    CHECK(converted().front().show_upcoming);
}
