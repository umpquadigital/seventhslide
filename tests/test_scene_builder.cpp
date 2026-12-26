#include <catch2/catch_test_macros.hpp>

#include <seventhslide/build/slide_builder.hpp>
#include <seventhslide/devsupport/flat_style.hpp>
#include <seventhslide/freeform/document.hpp>
#include <seventhslide/freeform/doc_edit.hpp>
#include <seventhslide/layout/overlays.hpp>
#include <seventhslide/layout/text_measurer.hpp>
#include <seventhslide/scene/chrome_text.hpp>
#include <seventhslide/scene/paint_order.hpp>
#include <seventhslide/scene/scene_builder.hpp>
#include <seventhslide/scene/text_metrics.hpp>
#include <seventhslide/scene/theme_draft_preview.hpp>
#include <seventhslide/session/session.hpp>
#include <seventhslide/session/stack_runtime.hpp>
#include <seventhslide/theme/resolved_theme.hpp>
#include <seventhslide/theme/show_values.hpp>
#include <seventhslide/theme/theme_elements.hpp>

#include "freeform_test_helpers.hpp"
#include "scene_object_helpers.hpp"
#include "scene_test_helpers.hpp"
#include "theme_test_helpers.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using nlohmann::json;
using seventhslide::layout::ApproxTextMeasurer;
using seventhslide::model::OutputConfig;
using seventhslide::model::Song;
using seventhslide::model::ThemeEntry;
using seventhslide::scene::SceneLineRole;
using seventhslide::scene::SceneMode;
using seventhslide::scene::build_scene_frame;
using seventhslide::build::BuildKind;
using seventhslide::session::PlayerController;
using seventhslide::session::Session;
using seventhslide::session::frame_request;
using seventhslide::build::SlideBuildInput;
using seventhslide::build::build_slides;
using seventhslide::model::ContentKind;
namespace th = seventhslide::test;
using seventhslide::test::load_json;
using seventhslide::test::element_text;
using seventhslide::test::first_line_on;
using seventhslide::test::input_for;
using seventhslide::test::object;
using seventhslide::test::song_extras;
using seventhslide::test::song_input;

namespace {

using seventhslide::test::oracle_dir;

OutputConfig make_song_oc(std::string name = "Main", std::string id = "out-main")
{
    OutputConfig oc{.id = std::move(id), .name = std::move(name)};
    seventhslide::test::set_look(oc, {{"box_x", 100}, {"box_y", 200}, {"width_px", 1600}, {"height_px", 500}, {"font_family", "Helvetica"}, {"font_size", 48}, {"follow_lines", 2}, {"highlight_color", "#ffffff"}, {"other_lines", {{"color", "#888888"}}}, {"active_line", {{"size", 60}}}, {"background_type", "color"}, {"background_color", "#010203"}});
    return oc;
}

/// The one clock object on a frame, or null. Each design context carries its own
/// clock element, so which one this is depends on the frame's mode.
[[nodiscard]] const seventhslide::canvas::Object* clock_object(
    const seventhslide::scene::SceneFrame& frame)
{
    for (const auto& so : frame.objects) {
        if (so.object && so.object->type == seventhslide::canvas::ObjectType::Clock) {
            return &*so.object;
        }
    }
    return nullptr;
}

/// The content kind that plays in ``mode``.
[[nodiscard]] ContentKind content_kind_of(SceneMode mode)
{
    switch (mode) {
    case SceneMode::Song:
        return ContentKind::Song;
    case SceneMode::Bible:
        return ContentKind::Bible;
    case SceneMode::Freeform:
        return ContentKind::Freeform;
    case SceneMode::Image:
        return ContentKind::Image;
    case SceneMode::Video:
        return ContentKind::Video;
    case SceneMode::Audio:
        return ContentKind::Audio;
    case SceneMode::Web:
        return ContentKind::Web;
    case SceneMode::Live:
        return ContentKind::Live;
    case SceneMode::Empty:
        break;
    }
    return ContentKind::Empty;
}

/// The frame ``oc`` paints in ``mode``, under the look of what plays in it:
/// a one-verse song in Song, and in any other mode content of its kind (none
/// yet), so the frame takes that kind's theme as it would live.
[[nodiscard]] seventhslide::scene::SceneFrame frame_playing(const OutputConfig& oc,
                                                            SceneMode mode)
{
    ApproxTextMeasurer measurer;
    SlideBuildInput in;
    in.selection.kind = content_kind_of(mode);
    in.kind = BuildKind::Empty;
    if (mode == SceneMode::Song) {
        in.kind = BuildKind::Song;
        in.song.lyrics = "---[Verse:1]---\nOne\n";
        in.song.verse_order = "v1";
    }
    in.outputs.push_back(oc);
    const auto built = build_slides(in, measurer);
    REQUIRE(built.outputs.size() == 1);
    return build_scene_frame({built.outputs[0], mode, 1920, 1080, 0, {}});
}

}  // namespace

TEST_CASE("build_scene_frame resolves the clock per design context", "[scene][clock]")
{
    auto oc = make_song_oc();
    auto design = th::design_of(oc);
    th::add_element(design.song, th::clock_element("te_clock"));
    // Each media type is designed on its own: a clock on pictures and on videos.
    th::add_element(design.image, th::clock_element("te_image_clock"));
    th::add_element(design.video, th::clock_element("te_video_clock"));
    th::use_design(oc, design);  // none on bible, none on song title slides

    const auto clock_on = [&](SceneMode mode) {
        return clock_object(frame_playing(oc, mode)) != nullptr;
    };

    REQUIRE(clock_on(SceneMode::Song));
    REQUIRE(clock_on(SceneMode::Image));
    REQUIRE(clock_on(SceneMode::Video));
    // Each context is independent: bible stays dark while song is lit.
    REQUIRE_FALSE(clock_on(SceneMode::Bible));
    // An idle output paints no themed chrome, the clock included.
    REQUIRE_FALSE(clock_on(SceneMode::Empty));
    // Freeform decks own their canvas, Clock objects and all.
    REQUIRE_FALSE(clock_on(SceneMode::Freeform));
}

TEST_CASE("A theme's clock keeps what it is set to show", "[scene][clock]")
{
    using seventhslide::canvas::ClockMode;
    const auto painted = [](ClockMode mode) {
        auto oc = make_song_oc();
        auto design = th::design_of(oc);
        auto clock = th::clock_element("te_clock");
        clock.object.clock_mode = mode;
        clock.object.clock_timer.name = "Sermon";
        th::add_element(design.song, clock);
        th::use_design(oc, design);
        const auto frame = frame_playing(oc, SceneMode::Song);
        const auto* shown = clock_object(frame);
        REQUIRE(shown != nullptr);
        return *shown;
    };
    CHECK(painted(ClockMode::Timer).clock_mode == ClockMode::Timer);
    CHECK(painted(ClockMode::Timer).clock_timer.name == "Sermon");
    // A video's countdown is an element of its own.
    CHECK(painted(ClockMode::Countdown).clock_mode == ClockMode::WallClock);
}

TEST_CASE("A body box's margins keep its words inside the element", "[scene][paragraph][margins]")
{
    ApproxTextMeasurer measurer;
    auto oc = make_song_oc();
    auto design = th::design_of(oc);
    auto& lyrics = th::element_in(design.song, "te_lyrics").object;
    lyrics.paragraph.margins = {20, 10, 30, 40};
    lyrics.fill.color = "#80000000";
    th::use_design(oc, design);
    auto in = song_input("---[Verse:1]---\nOne\n", "v1", {oc});

    const auto built = build_slides(in, measurer);
    REQUIRE(built.outputs.size() == 1);
    // The element is the look's box (100, 200, 1600 x 500); the words' box
    // is that less the margins, which the box remembers for its frame.
    const auto& song = built.outputs[0].theme.song;
    CHECK(song.x == 120);
    CHECK(song.y == 210);
    CHECK(song.width == 1550);
    CHECK(song.height == 450);
    CHECK(song.margins.left == 20);
    CHECK(song.margins.bottom == 40);
    CHECK(song.fill.color == "#80000000");
    const auto frame = build_scene_frame({built.outputs[0], SceneMode::Song, 1920, 1080, 0, {}});
    REQUIRE(frame.text);
    CHECK(frame.text->box.x == 120);
    CHECK(frame.text->box.margins.right == 30);
}

TEST_CASE("build_scene_frame paints each context's own clock design", "[scene][clock]")
{
    auto oc = make_song_oc();
    auto design = th::design_of(oc);
    // Bottom left on songs, top right on Bible.
    auto song_design = th::clock_element("te_clock", 40, 980);
    song_design.object.font_color = "#00ff00";
    th::add_element(design.song, song_design);
    auto bible_design = th::clock_element("te_bible_clock", 1600, 40);
    bible_design.object.font_color = "#ffcc00";
    th::add_element(design.bible, bible_design);
    // Media is placed but never restyled, so it keeps its own default colour.
    th::add_element(design.image, th::clock_element("te_media_clock", 900, 20));
    th::use_design(oc, design);

    const auto song = frame_playing(oc, SceneMode::Song);
    const auto* song_clock = clock_object(song);
    REQUIRE(song_clock != nullptr);
    REQUIRE(song_clock->x == 40);
    REQUIRE(song_clock->y == 980);

    const auto bible = frame_playing(oc, SceneMode::Bible);
    const auto* bible_clock = clock_object(bible);
    REQUIRE(bible_clock != nullptr);
    REQUIRE(bible_clock->x == 1600);
    REQUIRE(bible_clock->y == 40);
    REQUIRE(bible_clock->font_color == "#ffcc00");

    const auto image = frame_playing(oc, SceneMode::Image);
    const auto* media_clock = clock_object(image);
    REQUIRE(media_clock != nullptr);
    REQUIRE(media_clock->x == 900);
    // Recolouring the song clock leaves the other contexts alone.
    REQUIRE(song_clock->font_color == "#00ff00");
    REQUIRE(media_clock->font_color == "#ffffff");
}

TEST_CASE("build_scene_frame fills the copyright notice's tokens", "[scene][copyright]")
{
    ApproxTextMeasurer measurer;
    auto oc = make_song_oc();
    auto design = th::design_of(oc);
    th::set_copyright_text(design, "{-authors} / {-copyright} / {ccli-number}");
    th::use_design(oc, design);
    auto in = song_input("---[Verse:1]---\nOne\n", "v1", {oc});
    const auto built = build_slides(in, measurer);

    Song meta{.authors = {"Wayne Hooper"}, .copyright = "© 1962", .ccli_song_number = "7201044",
              .show_copyright = true};

    const auto frame = build_scene_frame(
        {built.outputs[0], SceneMode::Song, 1920, 1080, 0, song_extras(meta, "999")});
    REQUIRE(element_text(frame, "te_copyright") == "Wayne Hooper / © 1962 / 7201044");
}

TEST_CASE("a song that opts out of copyright keeps every other token", "[scene][copyright][show_when]")
{
    ApproxTextMeasurer measurer;
    auto oc = make_song_oc();
    auto design = th::design_of(oc);
    th::set_copyright_text(design, "{-authors}");
    th::use_design(oc, design);
    auto in = song_input("---[Verse:1]---\nOne\n", "v1", {oc});
    const auto built = build_slides(in, measurer);

    Song meta{.title = "We Have This Hope", .authors = {"Wayne Hooper"}, .show_copyright = false,
              .key = "A"};

    const auto extras = song_extras(meta, "999");
    const auto frame =
        build_scene_frame({built.outputs[0], SceneMode::Song, 1920, 1080, 0, extras});

    // The notice is gone because the element declares itself part of it.
    REQUIRE(element_text(frame, "te_copyright").empty());

    // The tokens themselves still go out. A title design is entitled to say
    // ``{authors}`` or ``{song-title}`` for its own reasons, and the toggle is
    // not a statement about those fields.
    const auto pool = seventhslide::theme::value_pool(extras.values);
    REQUIRE(pool.at("song-title") == "We Have This Hope");
    REQUIRE(pool.at("authors") == "Wayne Hooper");
    REQUIRE(pool.at("key") == "A");
}

TEST_CASE("A song slide fills the tokens a title slide does", "[scene][overlay]")
{
    ApproxTextMeasurer measurer;
    SlideBuildInput in;
    in.kind = BuildKind::Song;
    in.selection.kind = ContentKind::Song;
    in.song.title = "Amazing Grace";
    in.song.lyrics = "---[Verse:1]---\nOne\n";
    in.song.verse_order = "v1";
    in.song.show_copyright = true;
    in.song.songbooks = {{"Hymnal", "108", "New Britain"}};
    auto oc = make_song_oc();
    auto design = th::design_of(oc);
    th::set_copyright_text(design, "{Song-Title} {songbook-number:hymnal} {tune: \"Hymnal\"}\n"
                                   "Psalter {-songbook-number:Psalter}");
    th::use_design(oc, design);
    in.outputs.push_back(oc);
    const auto built = build_slides(in, measurer);

    const auto frame = build_scene_frame(
        {built.outputs[0], SceneMode::Song, 1920, 1080, 0, song_extras(in.song)});
    CHECK(element_text(frame, "te_copyright") == "Amazing Grace 108 New Britain");
}

TEST_CASE("A song slide's text box fills its tokens after its markup is read", "[scene][overlay]")
{
    ApproxTextMeasurer measurer;
    const Song meta{.title = "<i>Hope</i> &amp; Peace", .copyright = "© 1962\n© 1995",
                    .show_copyright = true, .key = "Bb"};
    const auto lines_of = [&](const std::string& text) {
        auto oc = make_song_oc();
        auto design = th::design_of(oc);
        auto& box = th::element_in(design.song, "te_copyright").object;
        box.text = text;
        box.bold = true;
        th::use_design(oc, design);
        const auto built = build_slides(song_input("---[Verse:1]---\nOne\n", "v1", {oc}), measurer);
        const auto frame = build_scene_frame(
            {built.outputs.at(0), SceneMode::Song, 1920, 1080, 0, song_extras(meta)});
        const auto* so = object(frame, "te_copyright");
        return so != nullptr && so->text ? so->text->lines
                                         : std::vector<seventhslide::model::RichLine>{};
    };
    using seventhslide::model::plain_text;
    using seventhslide::model::plain_text_lines;

    SECTION("a key keeps its case")
    {
        const auto lines = lines_of("Key of {key}");
        REQUIRE(lines.size() == 1);
        REQUIRE(lines[0].size() == 2);
        CHECK_FALSE(lines[0][0].style.keep_case);
        CHECK(lines[0][1].text == "Bb");
        CHECK(lines[0][1].style.keep_case);
        CHECK(lines[0][1].style.bold);
    }
    SECTION("a value is plain text, whatever it holds")
    {
        const auto lines = lines_of("{song-title}");
        REQUIRE(lines.size() == 1);
        CHECK(plain_text(lines[0]) == meta.title);
        CHECK(lines[0][0].style.bold);
        CHECK_FALSE(lines[0][0].style.italic);
    }
    SECTION("a value's line break starts a line, in the token's style")
    {
        const auto lines = lines_of("Sung: <i>{copyright}</i>");
        REQUIRE(lines.size() == 2);
        CHECK(plain_text(lines[0]) == "Sung: © 1962");
        CHECK(plain_text(lines[1]) == "© 1995");
        CHECK(lines[1][0].style.italic);
    }
    SECTION("blank lines keep their place, but not in a box with nothing else")
    {
        CHECK(plain_text_lines(lines_of("\n{key}\n\n{capo}\n")) == "\nBb\n\n\n");
        CHECK(lines_of("{capo}\n{-capo}").empty());
    }
}

TEST_CASE("a title slide's copyright notice follows the song's toggle", "[scene][copyright][show_when][title]")
{
    // Title boxes reach the frame through the overlay, not the element object
    // path, so they need the toggle applied on their own road.
    ApproxTextMeasurer measurer;
    const auto title_overlay_text = [&](bool show_copyright) {
        auto oc = make_song_oc();
        auto design = th::design_of(oc);
        th::set_copyright_text(design, "NOTICE");
        th::use_design(oc, design);

        auto in = song_input("---[Verse:1]---\nLine one\nLine two\n", "t1 v1", {oc});
        in.song.title = "We Have This Hope";
        in.song.show_copyright = show_copyright;
        const auto built = build_slides(in, measurer);
        REQUIRE(built.outputs[0].layout.groups[0].is_title);

        const auto frame = build_scene_frame(
            {built.outputs[0], SceneMode::Song, 1920, 1080, 0, song_extras(in.song)});
        std::string out;
        for (const auto& box : frame.overlay.boxes) {
            out += seventhslide::model::plain_text_lines(box.lines);
        }
        return out;
    };

    REQUIRE(title_overlay_text(true) == "NOTICE");
    REQUIRE(title_overlay_text(false).empty());
}

TEST_CASE("A blank leaves up the theme elements that ignore it", "[scene][elements][blank]")
{
    using seventhslide::freeform::ObjectType;
    using seventhslide::scene::apply_scene_blank;
    using seventhslide::theme::ElementBinding;
    const auto element = [](ObjectType type, const char* id, bool ignores) {
        auto el = seventhslide::theme::make_element(type, ElementBinding::Static, id, {1920, 1080});
        el.object.text = "Words";
        el.object.z = 50;
        el.ignore_blank = ignores;
        return el;
    };
    const auto ids_of = [](const seventhslide::scene::SceneFrame& frame) {
        std::vector<std::string> ids;
        for (const auto& so : frame.objects) {
            ids.push_back(so.id);
        }
        return ids;
    };
    auto oc = make_song_oc();
    seventhslide::theme::ElementSet design;

    SECTION("a song's and a passage's")
    {
        for (const auto mode : {SceneMode::Song, SceneMode::Bible}) {
            design = th::design_of(oc);
            auto& list = mode == SceneMode::Song ? design.song : design.bible;
            th::add_element(list, element(ObjectType::Shape, "te_kept", true));
            th::add_element(list, element(ObjectType::Shape, "te_goes", false));
            th::use_design(oc, design);
            auto frame = frame_playing(oc, mode);
            REQUIRE(object(frame, "te_kept") != nullptr);
            REQUIRE(object(frame, "te_goes") != nullptr);
            apply_scene_blank(frame);
            CHECK(ids_of(frame) == std::vector<std::string>{"te_kept"});
            CHECK_FALSE(frame.text.has_value());
        }
    }
    SECTION("a title slide's words, which are title boxes otherwise")
    {
        ApproxTextMeasurer measurer;
        design = th::design_of(oc);
        design.titles = {element(ObjectType::Text, "te_kept", true),
                         element(ObjectType::Text, "te_goes", false)};
        th::use_design(oc, design);
        SlideBuildInput in;
        in.kind = BuildKind::Song;
        in.selection.kind = ContentKind::Song;
        in.song.title = "Hymn";
        in.song.lyrics = "---[Verse:1]---\nOne\n";
        in.song.verse_order = "t1 v1";
        in.outputs = {oc};
        const auto built = build_slides(in, measurer);
        auto frame = build_scene_frame({built.outputs[0], SceneMode::Song, 1920, 1080, 0, {}});
        CHECK_FALSE(frame.text.has_value());
        CHECK(frame.overlay.boxes.size() == 1);
        CHECK(element_text(frame, "te_kept") == "Words");
        apply_scene_blank(frame);
        CHECK(frame.overlay.empty());
        CHECK(element_text(frame, "te_kept") == "Words");
        CHECK(ids_of(frame) == std::vector<std::string>{"te_kept"});
    }
    SECTION("a video's countdown, which still has its video to count")
    {
        ApproxTextMeasurer measurer;
        const auto stock = th::design_of(oc);
        for (const bool ignores : {true, false}) {
            INFO("ignores " << ignores);
            design = stock;
            auto countdown = seventhslide::theme::make_element(
                ObjectType::Clock, ElementBinding::Countdown, "te_left", {1920, 1080});
            countdown.ignore_blank = ignores;
            design.video.push_back(countdown);
            th::use_design(oc, design);
            SlideBuildInput in;
            in.kind = BuildKind::Empty;
            in.selection.kind = ContentKind::Video;
            in.outputs = {oc};
            const auto built = build_slides(in, measurer);
            seventhslide::scene::SceneExtras extras;
            extras.video = seventhslide::scene::SceneVideoMedia{.source = "content 1",
                                                                .url = "/static/videos/clip.mp4"};
            auto frame = build_scene_frame({built.outputs[0], SceneMode::Video, 1920, 1080, 0, extras});
            REQUIRE(seventhslide::scene::paints_media(frame));
            apply_scene_blank(frame);
            CHECK((object(frame, "te_left") != nullptr) == ignores);
            CHECK(frame.video.has_value() == ignores);
            // The picture is gone either way.
            CHECK_FALSE(seventhslide::scene::paints_media(frame));
        }
    }
}

TEST_CASE("a switched-off title design leaves the cue in the song design", "[scene][elements][title]")
{
    // Turning a theme's title slide off is a statement about this output only:
    // the cue belongs to the song and every output walks one line cursor, so the
    // slide stays put. What changes is which design paints it - the Titles
    // context, or the ordinary song one with nothing in the lyrics box.
    ApproxTextMeasurer measurer;
    const auto build_with = [&](bool design_on, int follow_lines) {
        auto oc = make_song_oc();
        seventhslide::test::set_look(oc, {{"follow_lines", follow_lines}});
        auto design = th::design_of(oc);
        th::set_copyright_text(design, "{-authors}");
        // One clock per design context: which one paints says which context the
        // frame is in.
        th::add_element(design.song, th::clock_element("te_clock"));
        th::add_element(design.titles, th::clock_element("te_title_clock", 10, 10, 20));

        json style = json::object();
        style["follow_lines"] = follow_lines;
        if (!design_on) {
            style["show_title_slides"] = false;
        }
        th::use_song_theme(oc, th::with_titles(style, design, {th::title_text_element()}));

        auto in = song_input("---[Verse:1]---\nLine one\nLine two\n", "t1 v1", {oc});
        in.song.title = "A Mighty Fortress";
        return build_slides(in, measurer);
    };

    const auto extras = song_extras({.authors = {"Wayne Hooper"}, .show_copyright = true});

    const auto title_frame = [&](const seventhslide::build::SlideBuildResult& built) {
        return build_scene_frame(
            {built.outputs[0], SceneMode::Song, 1920, 1080, 0, extras, &measurer});
    };

    SECTION("on: the Titles design paints and the body stays out of the way")
    {
        const auto built = build_with(true, 0);
        REQUIRE(built.outputs[0].layout.groups[0].is_title);
        const auto frame = title_frame(built);
        REQUIRE_FALSE(frame.overlay.empty());
        REQUIRE(object(frame, "te_title_clock") != nullptr);
        REQUIRE(object(frame, "te_clock") == nullptr);
        REQUIRE(element_text(frame, "te_copyright").empty());
    }

    SECTION("off: the song design paints, with an empty lyrics box")
    {
        const auto built = build_with(false, 0);
        REQUIRE(built.outputs[0].layout.groups[0].is_title);
        const auto frame = title_frame(built);
        REQUIRE(frame.overlay.empty());
        REQUIRE(object(frame, "te_clock") != nullptr);
        REQUIRE(object(frame, "te_title_clock") == nullptr);
        REQUIRE(element_text(frame, "te_copyright") == "Wayne Hooper");
        REQUIRE(frame.text.has_value());
        for (const auto& line : frame.text->lines) {
            REQUIRE(seventhslide::model::plain_text(line.runs).empty());
        }
    }

    SECTION("off under follow-lines: the opening lines show as upcoming")
    {
        const auto built = build_with(false, 2);
        const auto& group = built.outputs[0].layout.groups[0];
        REQUIRE(group.is_title);
        REQUIRE(group.active_count == 0);
        const auto frame = title_frame(built);
        REQUIRE(element_text(frame, "te_copyright") == "Wayne Hooper");
        REQUIRE(frame.text.has_value());
        REQUIRE(frame.text->lines.size() >= 2);
        for (const auto& line : frame.text->lines) {
            REQUIRE(line.role == SceneLineRole::Follow);
            REQUIRE_FALSE(seventhslide::model::plain_text(line.runs).empty());
        }
    }
}

TEST_CASE("a slide rule counts the slides its own design paints", "[scene][elements][visibility]")
{
    ApproxTextMeasurer measurer;
    auto oc = make_song_oc();
    auto design = th::design_of(oc);
    th::set_copyright_text(design, "{-authors}");
    auto& notice = th::element_in(design.song, "te_copyright");
    notice.visibility.rule = seventhslide::theme::SlideRule::First;
    notice.visibility.count = 1;
    th::use_design(oc, design);
    auto in = song_input("---[Verse:1]---\nOne\n---[Verse:2]---\nTwo\n", "t1 v1 v2", {oc});
    in.song.title = "We Have This Hope";
    const auto built = build_slides(in, measurer);

    const auto& groups = built.outputs[0].layout.groups;
    REQUIRE(groups.size() >= 3);
    REQUIRE(groups[0].is_title);
    REQUIRE_FALSE(groups[1].is_title);

    const auto extras = song_extras({.authors = {"Wayne Hooper"}, .show_copyright = true});
    const auto text_on = [&](int slide) {
        const auto frame =
            build_scene_frame({built.outputs[0], SceneMode::Song, 1920, 1080, slide, extras});
        return element_text(frame, "te_copyright");
    };

    // The title slide is painted by the Titles design, so the Song design's
    // "first slide" is the first lyric slide - not slide 0 of the item, which
    // this design never paints and where the designer would see nothing.
    REQUIRE_FALSE(text_on(1).empty());
    REQUIRE(text_on(2).empty());
}

TEST_CASE("build_scene_frame fills the reference's tokens", "[scene][bible_ref]")
{
    ApproxTextMeasurer measurer;
    auto oc = make_song_oc();
    auto design = th::design_of(oc);
    th::element_in(design.bible, "te_bible_ref").object.text =
        "{book} {chapter}:{verses} ({version})";
    th::use_design(oc, design);
    auto in = input_for(ContentKind::Bible, {oc});
    in.bible.chapter = 3;
    in.bible.verses = {{16, "For God so loved"}};
    const auto built = build_slides(in, measurer);

    seventhslide::model::BiblePassage passage{.book = "John", .chapter = 3, .verse_start = 16,
                                              .verse_end = 16, .version = "KJV"};

    seventhslide::scene::SceneExtras extras;
    extras.values = seventhslide::scene::bible_ref_token_values(passage);
    const auto frame =
        build_scene_frame({built.outputs[0], SceneMode::Bible, 1920, 1080, 0, extras});
    REQUIRE(element_text(frame, "te_bible_ref") == "John 3:16 (KJV)");
}

TEST_CASE("A passage's section tokens are its verses", "[scene][bible_ref]")
{
    ApproxTextMeasurer measurer;
    std::string words;
    for (int i = 0; i < 80; ++i) {
        words += "word ";
    }
    auto oc = make_song_oc();
    auto design = th::design_of(oc);
    th::element_in(design.bible, "te_bible_ref").object.text = "{current-verse}|{next-verse-num}";
    th::use_design(oc, design);
    auto in = input_for(ContentKind::Bible, {oc});
    in.bible.chapter = 3;
    // Each verse fills more than half the box, so none share a slide.
    in.bible.verses = {{16, words}, {17, words}};
    const auto built = build_slides(in, measurer);
    const auto& rt = built.outputs.at(0);
    REQUIRE(rt.slide_count() >= 2);
    const auto text_on = [&](int slide) {
        return element_text(build_scene_frame({rt, SceneMode::Bible, 1920, 1080, slide, {}}),
                            "te_bible_ref");
    };
    CHECK(text_on(0) == "Verse 16|17");
    CHECK(text_on(rt.slide_count() - 1) == "Verse 17|");
}

TEST_CASE("build_scene_frame separates title slides from song body", "[scene][clock]")
{
    auto box = seventhslide::test::title_text_element();
    box.object.font_size = 64;

    const auto clock_flags = [&](bool song_on, bool title_on) {
        OutputConfig oc = make_song_oc();
        auto design = th::design_of(oc);
        if (song_on) {
            th::add_element(design.song, th::clock_element("te_clock"));
        }
        if (title_on) {
            th::add_element(design.titles, th::clock_element("te_title_clock", 10, 10, 20));
        }
        th::use_song_theme(oc, th::with_titles(json::object(), design, {box}));

        auto in = song_input("---[Verse:1]---\nLine one\nLine two\n", "t1 v1", {oc});
        in.song.title = "A Mighty Fortress";

        ApproxTextMeasurer measurer;
        const auto built = build_slides(in, measurer);
        REQUIRE(built.outputs.size() == 1);
        REQUIRE(built.outputs[0].layout.groups.size() >= 2);
        REQUIRE(built.outputs[0].layout.groups[0].is_title);
        REQUIRE_FALSE(built.outputs[0].layout.groups[1].is_title);

        const auto at = [&](int slide) {
            const auto frame =
                build_scene_frame({built.outputs[0], SceneMode::Song, 1920, 1080, slide, {}});
            return clock_object(frame) != nullptr;
        };
        return std::pair<bool, bool>{at(0), at(1)};
    };

    // Title slides read the Titles context; the body reads Song. Neither
    // follows the other.
    REQUIRE(clock_flags(true, false) == std::pair<bool, bool>{false, true});
    REQUIRE(clock_flags(false, true) == std::pair<bool, bool>{true, false});
}

TEST_CASE("build_scene_frame song lines roles and blank", "[scene]")
{
    ApproxTextMeasurer measurer;
    auto in = song_input("---[Verse:1]---\nOne\n[---][---]\nTwo\n[---][---]\nThree\n", "v1",
                         {make_song_oc()});

    const auto built = build_slides(in, measurer);
    REQUIRE(built.outputs.size() == 1);
    REQUIRE(built.outputs[0].layout.groups.size() >= 2);

    auto frame = build_scene_frame({built.outputs[0], SceneMode::Song, 1920, 1080, 0, {}});
    REQUIRE(frame.mode == SceneMode::Song);
    REQUIRE(frame.background.type == seventhslide::layout::BackgroundType::Color);
    REQUIRE(frame.background.color == "#010203");
    REQUIRE(frame.text.has_value());
    REQUIRE(frame.text->box.x == 100);
    REQUIRE(frame.text->box.width == 1600);
    REQUIRE_FALSE(frame.text->lines.empty());
    // First slide with follow_lines: first line active, rest follow when present.
    REQUIRE(frame.text->lines[0].role == SceneLineRole::Active);
    REQUIRE(frame.text->lines[0].type.color.empty());  // the box's own colour
    REQUIRE(frame.text->lines[0].type.size == 60);

    seventhslide::scene::apply_scene_blank(frame);
    REQUIRE(frame.is_blank);
    REQUIRE_FALSE(frame.text.has_value());
    REQUIRE(frame.overlay.empty());
    REQUIRE(frame.background.color == "#010203");
}

TEST_CASE("build_scene_frame follows the player through a fixture song", "[scene][oracle]")
{
    const auto oracle = load_json(oracle_dir() / "song_multi_verse.json");
    ApproxTextMeasurer measurer;
    Session session(measurer);
    session.set_outputs({seventhslide::test::oc_from_oracle(oracle.at("outputs").at(0))});

    seventhslide::model::Song song{.title = oracle.at("input").value("title", ""),
                                   .lyrics = oracle.at("input").at("lyrics").get<std::string>(),
                                   .verse_order = oracle.at("input").value("verse_order", "")};
    session.play_song(std::move(song));

    auto frame = session.scene_frame(session.outputs()[0].id);
    REQUIRE(frame.has_value());
    REQUIRE(frame->mode == SceneMode::Song);
    REQUIRE(frame->text.has_value());
    REQUIRE(frame->canvas_width == oracle.at("outputs").at(0).at("canvas").at("width").get<int>());

    // The frame's slide is the player's, not the build's.
    REQUIRE(session.focused_stack().program.next_slide());
    const auto next = session.scene_frame(session.outputs()[0].id);
    REQUIRE(next.has_value());
    REQUIRE(next->slide_index == 1);
    REQUIRE(session.focused_stack().program.player().outputs()[0].index == 1);
}

TEST_CASE("build_scene_frame paints a Freeform document as objects", "[scene]")
{
    ApproxTextMeasurer measurer;
    auto doc = seventhslide::freeform::make_document("Welcome", {"out-main"});
    auto text = seventhslide::test::placed<seventhslide::freeform::Object>(
        seventhslide::freeform::ObjectType::Text, 10, 20, 80, 40);
    text.text = "{title}";
    doc.decks[0].slides[0].objects.push_back(text);
    doc.fields["title"] = "Hello";
    seventhslide::freeform::normalize(doc);

    auto in = input_for(ContentKind::Freeform, {make_song_oc("Main")});
    in.freeform = std::move(doc);

    const auto built = build_slides(in, measurer);
    PlayerController player;
    player.apply_build_result(built);

    REQUIRE(built.outputs.size() == 1);
    const auto frame = build_scene_frame(
        frame_request(built.outputs[0], in.outputs, player, {},
                      SceneMode::Freeform, nullptr));
    REQUIRE(frame.mode == SceneMode::Freeform);
    REQUIRE_FALSE(frame.text.has_value());
    // Freeform text is an object, so it stacks by z with shapes and images.
    REQUIRE(frame.overlay.empty());
    REQUIRE_FALSE(frame.objects.empty());
    REQUIRE(frame.objects[0].text.has_value());
    REQUIRE(seventhslide::model::plain_text(frame.objects[0].text->lines[0]) == "Hello");
}

TEST_CASE("build_scene_frame bible text and title bg override", "[scene]")
{
    ApproxTextMeasurer measurer;
    OutputConfig oc = make_song_oc();
    seventhslide::test::set_look(oc, {{"show_bible_text", true}, {"bible_text_color", "#abcdef"}, {"bible_text_box_x", 50}});

    auto in = input_for(ContentKind::Bible, {oc});
    in.bible.chapter = 1;
    in.bible.verses = {{1, "In the beginning"}, {2, "And the earth"}};

    const auto built = build_slides(in, measurer);
    REQUIRE_FALSE(built.outputs[0].slide_texts.empty());

    auto frame = build_scene_frame({built.outputs[0], SceneMode::Bible, 1920, 1080, 0, {}});
    REQUIRE(frame.text.has_value());
    REQUIRE(frame.text->box.x == 50);
    REQUIRE(frame.text->box.color == "#abcdef");
    REQUIRE_FALSE(frame.text->lines.empty());

    // Verse numbers off by default - body text only (no ch:v prefix styling).
    const auto plain0 = seventhslide::model::plain_text(frame.text->lines.front().runs);
    REQUIRE(plain0.find("1:1") != 0);

    // Per-slide bg override merges into style + SceneBackground.
    auto rt = built.outputs[0];
    rt.slide_bg_overrides = {
        seventhslide::layout::BackgroundFill{.type = seventhslide::layout::BackgroundType::Color,
                                             .color = "#ff0000"},
    };
    auto tf = build_scene_frame({rt, SceneMode::Bible, 1920, 1080, 0, {}});
    REQUIRE(tf.background.color == "#ff0000");
}

TEST_CASE("bible verse numbers become themed superscript spans", "[scene][bible][verse]")
{
    ApproxTextMeasurer measurer;
    OutputConfig oc = make_song_oc();
    seventhslide::test::set_look(oc, {{"show_bible_text", true}, {"show_bible_verse_numbers", true}, {"bible_main_font_size", 40}, {"bible_verse_font_size", 20}, {"bible_verse_color", "#ffcc00"}, {"bible_verse_valign", "super"}, {"bible_verse_margin_right_pct", 40}, {"bible_verse_font_bold", true}});

    auto in = input_for(ContentKind::Bible, {oc});
    in.bible.chapter = 3;
    in.bible.verses = {{16, "For God so loved the world."}};

    const auto built = build_slides(in, measurer);
    auto frame =
        build_scene_frame({built.outputs[0], SceneMode::Bible, 1920, 1080, 0, {}, &measurer});
    REQUIRE(frame.text.has_value());
    REQUIRE_FALSE(frame.text->lines.empty());
    const auto& runs = frame.text->lines.front().runs;
    REQUIRE(runs.size() >= 2);
    REQUIRE(runs[0].text == "3:16");
    REQUIRE(runs[0].style.size_pct == 50);  // 20px of 40px body
    REQUIRE(runs[0].style.baseline_rise_pct == 40);
    REQUIRE(runs[0].style.color == "#ffcc00");
    REQUIRE(runs[0].style.bold);
    REQUIRE(runs[0].style.margin_right_pct == 40);
    REQUIRE(runs[1].text.find("For God") == 0);
}

TEST_CASE("run-on bible verses style every citation on the slide", "[scene][bible][verse][fluid]")
{
    ApproxTextMeasurer measurer;
    OutputConfig oc = make_song_oc();
    seventhslide::test::set_look(oc, {{"show_bible_text", true}, {"show_bible_verse_numbers", true}, {"bible_fluid_verses", true}, {"bible_text_box_width", 1600}, {"bible_text_box_height", 400}, {"bible_main_font_size", 40}, {"bible_verse_font_size", 20}});

    auto in = input_for(ContentKind::Bible, {oc});
    in.bible.chapter = 1;
    in.bible.verses = {
        {1, "In the beginning."},
        {2, "See 3:16 here."},
        {3, "It was good."},
    };

    const auto built = build_slides(in, measurer);
    REQUIRE(built.outputs[0].slide_texts.size() == 1);
    REQUIRE(built.outputs[0].slide_citations[0] == std::vector<std::string>{"1:1", "1:2", "1:3"});

    const auto frame =
        build_scene_frame({built.outputs[0], SceneMode::Bible, 1920, 1080, 0, {}, &measurer});
    REQUIRE(frame.text.has_value());

    std::vector<std::string> cited;
    for (const auto& line : frame.text->lines) {
        for (std::size_t i = 0; i < line.runs.size(); ++i) {
            const auto& span = line.runs[i];
            if (span.style.baseline_rise_pct == 0) {
                continue;
            }
            cited.push_back(span.text);
            REQUIRE(span.style.size_pct == 50);
            // The layout space after a citation is replaced by its margin.
            if (i + 1 < line.runs.size()) {
                REQUIRE(line.runs[i + 1].text.front() != ' ');
            }
        }
    }
    // "3:16" in the verse text is not a citation of this slide, so it stays body text.
    REQUIRE(cited == std::vector<std::string>{"1:1", "1:2", "1:3"});
}

TEST_CASE("build_scene_frame image/video force black background", "[scene]")
{
    ApproxTextMeasurer measurer;
    OutputConfig oc = make_song_oc();
    seventhslide::test::set_look(oc, {{"background_type", "image"}, {"background_color", "#ff00ff"}, {"background_image", "/static/theme_backgrounds/old.png"}, {"background_video", "/static/theme_backgrounds/loop.mp4"}});

    auto in = input_for(ContentKind::Video, {oc});
    const auto built = build_slides(in, measurer);

    seventhslide::scene::SceneExtras extras;
    extras.image = seventhslide::scene::SceneImageMedia{
        .url = "/static/images/a.png",
        .index = 0,
        .count = 1,
    };
    auto image_frame =
        build_scene_frame({built.outputs[0], SceneMode::Image, 1920, 1080, 0, extras});
    REQUIRE(image_frame.background.type == seventhslide::layout::BackgroundType::Color);
    REQUIRE(image_frame.background.color == "#000000");
    REQUIRE(image_frame.background.image.empty());
    REQUIRE(image_frame.background.video.empty());

    extras.image = std::nullopt;
    extras.video = seventhslide::scene::SceneVideoMedia{.url = "/static/videos/clip.mp4"};
    auto video_frame =
        build_scene_frame({built.outputs[0], SceneMode::Video, 1920, 1080, 0, extras});
    REQUIRE(video_frame.background.type == seventhslide::layout::BackgroundType::Color);
    REQUIRE(video_frame.background.color == "#000000");
    REQUIRE(video_frame.background.image.empty());
    REQUIRE(video_frame.background.video.empty());
}

TEST_CASE("build_scene_frame fits a web page into the theme's Web area", "[scene][web]")
{
    ApproxTextMeasurer measurer;
    OutputConfig oc = make_song_oc();
    // The page in the right half of the canvas, cropped to fill it.
    auto set = seventhslide::theme::default_elements();
    for (auto& el : set.web) {
        if (el.binding == seventhslide::theme::ElementBinding::WebArea) {
            el.object.x = 960;
            el.object.y = 0;
            el.object.w = 960;
            el.object.h = 1080;
            el.object.object_fit = "cover";
        }
    }
    seventhslide::test::set_look(oc, {{"elements", set.to_json()}});

    auto in = input_for(ContentKind::Web, {oc});
    const auto built = build_slides(in, measurer);
    seventhslide::scene::SceneExtras extras;
    extras.web = seventhslide::scene::SceneWebMedia{.source = "page", .url = "https://example.com"};
    const auto frame = build_scene_frame({built.outputs[0], SceneMode::Web, 1920, 1080, 0, extras});
    REQUIRE(frame.web.has_value());
    CHECK(frame.web->area.enabled);
    CHECK(frame.web->area.x == 960);
    CHECK(frame.web->area.width == 960);
    CHECK(frame.web->area.height == 1080);
    CHECK(frame.web->fit == "cover");
    CHECK(frame.background.color == "#000000");

    // A theme without one shows no page, as one without an Image area shows
    // no image: the canvas is black.
    std::erase_if(set.web, [](const auto& el) {
        return el.binding == seventhslide::theme::ElementBinding::WebArea;
    });
    seventhslide::test::set_look(oc, {{"elements", set.to_json()}});
    in.outputs = {oc};
    const auto bare = build_slides(in, measurer);
    const auto whole = build_scene_frame({bare.outputs[0], SceneMode::Web, 1920, 1080, 0, extras});
    REQUIRE(whole.web.has_value());
    CHECK_FALSE(whole.web->area.enabled);
    CHECK(whole.background.color == "#000000");
}

TEST_CASE("build_scene_frame video background theme", "[scene]")
{
    ApproxTextMeasurer measurer;
    OutputConfig oc = make_song_oc();
    seventhslide::test::set_look(oc, {{"background_type", "video"}, {"background_color", "#102030"}, {"background_video", "/static/theme_backgrounds/loop.mp4"}});

    auto in = song_input("---[Verse:1]---\nOne\n", "v1", {oc});
    in.song.title = "Hi";

    const auto built = build_slides(in, measurer);
    auto frame = build_scene_frame({built.outputs[0], SceneMode::Song, 1920, 1080, 0, {}});
    REQUIRE(frame.background.type == seventhslide::layout::BackgroundType::Video);
    REQUIRE(frame.background.video == "/static/theme_backgrounds/loop.mp4");
    REQUIRE(frame.background.image.empty());
    REQUIRE(frame.background.color == "#102030");
}

TEST_CASE("build_scene_frame expands long song lines into visual wraps", "[scene][wrap]")
{
    ApproxTextMeasurer measurer;
    OutputConfig oc{.id = "out-main", .name = "Main"};
    // ApproxTextMeasurer: ~0.5*size per char -> wide glyphs.
    seventhslide::test::set_look(oc, {{"box_x", 0}, {"box_y", 0}, {"width_px", 200}, {"height_px", 400},
                                      {"font_family", "X"}, {"font_size", 40}, {"follow_lines", 0},
                                      {"balance_wrapped_lines", false}, {"background_type", "color"},
                                      {"background_color", "#000000"}});

    auto in = song_input("---[Verse:1]---\n"
                         "one two three four five six seven eight nine ten\n",
                         "v1", {oc});

    const auto built = build_slides(in, measurer);
    REQUIRE_FALSE(built.outputs.empty());
    // Layout must bake wrap_fragments for the tall line.
    REQUIRE(std::ranges::any_of(built.outputs[0].layout.lines, [](const auto& line) {
        return line.wrap_fragments.size() > 1;
    }));

    auto frame =
        build_scene_frame({built.outputs[0], SceneMode::Song, 1920, 1080, 0, {}, &measurer});
    REQUIRE(frame.text.has_value());
    // One logical lyric -> multiple SceneTextLine visual rows.
    REQUIRE(frame.text->lines.size() > 1);
}

TEST_CASE("build_scene_frame wraps long bible slide text", "[scene][wrap]")
{
    ApproxTextMeasurer measurer;
    seventhslide::build::OutputRuntime rt;
    rt.name = "Main";
    rt.output_id = "out-main";
    rt.theme = seventhslide::test::resolved_from_flat({
        {"show_bible_text", true},
        {"bible_text_box_x", 0},
        {"bible_text_box_y", 0},
        {"bible_text_box_width", 120},
        {"bible_text_box_height", 400},
        {"bible_main_font_family", "X"},
        {"bible_main_font_size", 40},
        {"bible_text_color", "#ffffff"},
    });
    rt.slide_texts = {
        "For God so loved the world that he gave his only Son"};

    auto frame = build_scene_frame({rt, SceneMode::Bible, 1920, 1080, 0, {}, &measurer});
    REQUIRE(frame.text.has_value());
    REQUIRE(frame.text->lines.size() > 1);
}

TEST_CASE("A theme indicator sets its labels its gap apart", "[scene][indicator]")
{
    ApproxTextMeasurer measurer;
    auto oc = make_song_oc();
    auto design = th::design_of(oc);
    auto indicator = th::indicator_element();
    indicator.object.indicator_gap = 2.0;
    th::add_element(design.song, indicator);
    th::use_design(oc, design);
    auto in = song_input("---[Verse:1]---\nOne\n\n---[Chorus:1]---\nTwo\n", "v1 c1", {oc});

    const auto built = build_slides(in, measurer);
    REQUIRE(built.outputs.size() == 1);
    const auto frame = build_scene_frame({built.outputs[0], SceneMode::Song, 1920, 1080, 0, {}});
    const auto* shown = object(frame, "te_indicator");
    REQUIRE(shown != nullptr);
    REQUIRE(shown->text.has_value());
    REQUIRE(shown->text->lines.size() == 1);
    CHECK(shown->text->lines[0]
          == seventhslide::scene::indicator_line({{"V1", true}, {"C1", false}}, 2.0));
}

TEST_CASE("A title design shows its indicator beside its text", "[scene][indicator]")
{
    ApproxTextMeasurer measurer;
    auto oc = make_song_oc();
    auto design = th::design_of(oc);
    auto title = th::title_text_element();
    title.object.id = "te_title";
    design.titles = {title, th::indicator_element()};
    th::use_design(oc, design);
    auto in = song_input("---[Verse:1]---\nOne\n", "t1 v1", {oc});
    in.song.title = "A title";

    const auto built = build_slides(in, measurer);
    const auto frame = build_scene_frame({built.outputs.at(0), SceneMode::Song, 1920, 1080, 0,
                                          song_extras(in.song)});
    REQUIRE_FALSE(frame.overlay.empty());
    CHECK(element_text(frame, "te_indicator") == "T1 V1");
}

TEST_CASE("An output that shows none of the passage names the verse the cursor is on",
          "[scene][bible_ref]")
{
    ApproxTextMeasurer measurer;
    auto oc = make_song_oc();
    auto design = th::design_of(oc);
    std::erase_if(design.bible, [](const auto& el) { return el.object.id == "te_bible_text"; });
    th::element_in(design.bible, "te_bible_ref").object.text = "{current-verse}|{next-verse-num}";
    th::use_design(oc, design);
    auto in = input_for(ContentKind::Bible, {oc});
    in.bible.chapter = 3;
    in.bible.verses = {{16, "One"}, {17, "Two"}};
    const auto built = build_slides(in, measurer);
    const auto& rt = built.outputs.at(0);
    REQUIRE_FALSE(rt.theme.bible.shown);
    REQUIRE(rt.line_to_slide.size() == 2);
    const auto text_at = [&](int line) {
        return element_text(
            build_scene_frame({rt, SceneMode::Bible, 1920, 1080, 0, {}, &measurer, line}),
            "te_bible_ref");
    };
    CHECK(text_at(-1) == "Verse 16|17");
    CHECK(text_at(0) == "Verse 16|17");
    CHECK(text_at(1) == "Verse 17|");
}

TEST_CASE("A theme indicator numbers every slide its design paints once", "[scene][indicator]")
{
    ApproxTextMeasurer measurer;
    auto in = song_input("---[Verse:1]---\nOne\n\n---[Chorus:1]---\nTwo\n", "t1 v1 c1");
    in.song.title = "A Mighty Fortress";
    auto oc = make_song_oc();
    auto design = th::design_of(oc);
    auto indicator = th::indicator_element();
    indicator.object.indicator_shows = seventhslide::canvas::IndicatorShows::SlideNumber;
    th::add_element(design.song, indicator);
    const auto numbers = [&](bool title_slides) {
        th::use_song_theme(oc, th::with_titles(json{{"show_title_slides", title_slides}}, design,
                                               {th::title_text_element()}));
        in.outputs = {oc};
        const auto built = build_slides(in, measurer);
        REQUIRE(built.outputs.at(0).slide_count() == 3);
        std::vector<std::string> out;
        for (int s = 0; s < 3; ++s) {
            out.push_back(element_text(
                build_scene_frame({built.outputs[0], SceneMode::Song, 1920, 1080, s, {}}),
                "te_indicator"));
        }
        return out;
    };
    using Numbers = std::vector<std::string>;
    // The Song design paints the title slide too when title slides are off.
    CHECK(numbers(true) == Numbers{"", "1/2", "2/2"});
    CHECK(numbers(false) == Numbers{"1/3", "2/3", "3/3"});
}

namespace {

/// Every box's words on ``frame``: its title text, then its objects'.
[[nodiscard]] std::vector<std::string> box_texts(const seventhslide::scene::SceneFrame& frame)
{
    std::vector<std::string> out;
    const auto add = [&](const seventhslide::layout::OverlayBox& box) {
        out.push_back(seventhslide::model::plain_text_lines(box.lines));
    };
    for (const auto& box : frame.overlay.boxes) {
        add(box);
    }
    for (const auto& so : frame.objects) {
        if (so.text) {
            add(*so.text);
        }
    }
    return out;
}

/// ``req``'s frame with the stage message ``message`` up.
[[nodiscard]] seventhslide::scene::SceneFrame frame_with_message(
    seventhslide::scene::SceneFrameRequest req, std::string message)
{
    req.extras.message = std::move(message);
    return build_scene_frame(req);
}

}  // namespace

TEST_CASE("A theme's box shows the stage message, and goes with it", "[scene][message]")
{
    ApproxTextMeasurer measurer;
    SlideBuildInput in;
    in.kind = BuildKind::Song;
    in.selection.kind = ContentKind::Song;
    in.song.lyrics = "---[Verse:1]---\nOne\n";
    in.song.verse_order = "v1";
    const auto frame_of = [&](const std::string& message, bool ignores_blank = false) {
        auto oc = make_song_oc();
        auto design = th::design_of(oc);
        auto text = th::title_text_element("{alert-message}");
        text.object.id = "te_message";
        text.object.fill.color = "#ff0000";
        text.ignore_blank = ignores_blank;
        th::add_element(design.song, text);
        th::use_design(oc, design);
        in.outputs = {oc};
        const auto built = build_slides(in, measurer);
        return frame_with_message(
            {built.outputs.at(0), SceneMode::Song, 1920, 1080, 0, {}, &measurer}, message);
    };
    const auto has_box = [](const seventhslide::scene::SceneFrame& frame) {
        return std::ranges::any_of(frame.objects,
                                   [](const auto& so) { return so.id == "te_message"; });
    };

    const auto up = frame_of("Please stand");
    CHECK(element_text(up, "te_message") == "Please stand");
    const auto down = frame_of("");
    CHECK_FALSE(has_box(down));
    // The same slide, but for the message.
    CHECK(up.unfilled.has_value());
    CHECK(up.unfilled == down.unfilled);

    auto blank = up;
    seventhslide::scene::apply_scene_blank(blank);
    CHECK(blank.objects.empty());
    // One that ignores Blank stays, and is still the same frame but for the message.
    auto kept = frame_of("Please stand", true);
    auto gone = frame_of("", true);
    seventhslide::scene::apply_scene_blank(kept);
    seventhslide::scene::apply_scene_blank(gone);
    CHECK(element_text(kept, "te_message") == "Please stand");
    CHECK_FALSE(has_box(gone));
    CHECK(kept.unfilled == gone.unfilled);
}

TEST_CASE("A stage message on a title slide is not title text", "[scene][message][title]")
{
    ApproxTextMeasurer measurer;
    SlideBuildInput in;
    in.kind = BuildKind::Song;
    in.selection.kind = ContentKind::Song;
    in.song.title = "A Mighty Fortress";
    in.song.lyrics = "---[Verse:1]---\nOne\n";
    in.song.verse_order = "t1 v1";
    using Texts = std::vector<std::string>;
    struct Shown {
        Texts boxes;
        bool lyrics = false;
        [[nodiscard]] bool operator==(const Shown&) const = default;
    };
    const auto title_slide = [&](const std::string& markup, const std::string& message) {
        auto oc = make_song_oc();
        auto design = th::design_of(oc);
        const ThemeEntry entry{
            .id = "t1", .name = "Message",
            .style = th::with_titles(json::object(), design, {th::title_text_element(markup)})};
        oc.category_defaults = json{{"song", {{"theme", "t1"}}}};
        oc.song_themes = {entry};
        in.outputs = {oc};
        const auto built = build_slides(in, measurer);
        const auto frame = frame_with_message(
            {built.outputs.at(0), SceneMode::Song, 1920, 1080, 0, song_extras(in.song), &measurer},
            message);
        return Shown{box_texts(frame), frame.text && !frame.text->lines.empty()};
    };
    // The song's opening lines show there, with a message up or without.
    CHECK(title_slide("{alert-message}", "") == Shown{{}, true});
    CHECK(title_slide("{alert-message}", "Go") == Shown{{"Go"}, true});
    CHECK(title_slide("{-authors}\n{-alert-message}", "Go") == Shown{{"Go"}, true});
    // Beside the title it is the title's.
    CHECK(title_slide("{song-title}\n{-alert-message}", "")
          == Shown{{"A Mighty Fortress"}, false});
    CHECK(title_slide("{song-title}\n{-alert-message}", "Go")
          == Shown{{"A Mighty Fortress\nGo"}, false});
}

TEST_CASE("A title slide's text box keeps its fill, outline and box shadow", "[scene][title]")
{
    using seventhslide::model::Transition;
    using seventhslide::model::TransitionType;
    ApproxTextMeasurer measurer;
    const Transition fade{TransitionType::Fade, 500};
    auto oc = make_song_oc();
    th::set_look(oc, {{"transitions", th::every_transition(fade)}});
    auto design = th::design_of(oc);
    auto framed = th::title_text_element("{song-title}");
    framed.object.id = "te_framed";
    framed.object.fill.color = "#ff0000";
    framed.object.line = {.color = "#0000ff", .width = 4};
    framed.object.effects.shadow.on = true;
    auto message = th::title_text_element("{alert-message}");
    message.object.id = "te_message";
    message.object.fill.color = "#00ff00";
    message.ignore_blank = true;
    auto plain = th::title_text_element("Plain");
    plain.object.id = "te_plain";
    design.titles = {framed, message, plain};
    th::use_design(oc, design);
    auto in = song_input("---[Verse:1]---\nOne\n", "t1 v1", {oc});
    in.song.title = "A Mighty Fortress";
    const auto built = build_slides(in, measurer);
    const auto title_slide = [&](std::string text) {
        return frame_with_message(
            {built.outputs.at(0), SceneMode::Song, 1920, 1080, 0, song_extras(in.song), &measurer},
            std::move(text));
    };

    auto frame = title_slide("Please stand");
    CHECK(element_text(frame, "te_framed") == "A Mighty Fortress");
    const auto* title = object(frame, "te_framed");
    REQUIRE(title != nullptr);
    REQUIRE(title->object.has_value());
    CHECK(title->object->fill == framed.object.fill);
    CHECK(title->object->line == framed.object.line);
    CHECK(title->object->effects == framed.object.effects);
    CHECK(title->transition == fade);
    // A box with no frame stays a title box.
    REQUIRE(frame.overlay.boxes.size() == 1);
    CHECK(seventhslide::model::plain_text_lines(frame.overlay.boxes[0].lines) == "Plain");

    const auto* sent = object(frame, "te_message");
    REQUIRE(sent != nullptr);
    REQUIRE(sent->object.has_value());
    CHECK(sent->object->fill == message.object.fill);
    CHECK(object(title_slide(""), "te_message") == nullptr);

    seventhslide::scene::apply_scene_blank(frame);
    REQUIRE(frame.objects.size() == 1);
    CHECK(frame.objects[0].id == "te_message");
    CHECK(frame.objects[0].object.has_value());
}

TEST_CASE("A Freeform cue shows the stage message in the box it is linked to", "[scene][message][freeform]")
{
    ApproxTextMeasurer measurer;
    seventhslide::freeform::Document doc;
    doc.line_control = true;
    doc.cues.resize(2);
    doc.cues[0].text = "Welcome";
    doc.cues[1].text = "Now: {-alert-message}";
    doc.decks.push_back({.output_id = "out-main", .line_to_slide = {0, 0}});
    doc.decks[0].slides.emplace_back();
    auto box = seventhslide::freeform::make_text_object(doc, {1920, 1080});
    box.cue_linked = true;
    REQUIRE(th::add_object(doc, "out-main", 0, std::move(box)));
    SlideBuildInput in;
    in.kind = BuildKind::Freeform;
    in.selection.kind = ContentKind::Freeform;
    in.freeform = doc;
    in.outputs = {make_song_oc()};
    const auto built = build_slides(in, measurer);
    const seventhslide::scene::SceneFrameRequest req{
        built.outputs.at(0), SceneMode::Freeform, 1920, 1080, 0, {}, &measurer};
    using Texts = std::vector<std::string>;
    CHECK(box_texts(frame_with_message(req, "Go")) == Texts{"Welcome\nNow: Go"});
    CHECK(box_texts(frame_with_message(req, "")) == Texts{"Welcome"});
}

TEST_CASE("A Freeform slide shows the stage message in its boxes and tables", "[scene][message][freeform]")
{
    ApproxTextMeasurer measurer;
    seventhslide::freeform::Document doc;
    doc.decks.push_back({.output_id = "out-main"});
    doc.decks[0].slides.emplace_back();
    const auto add = [&](seventhslide::freeform::Object obj) {
        REQUIRE(th::add_object(doc, "out-main", 0, std::move(obj)));
    };
    auto box = seventhslide::freeform::make_text_object(doc, {1920, 1080});
    box.text = "Now: {-alert-message}";
    add(box);
    auto empty = seventhslide::freeform::make_text_object(doc, {1920, 1080});
    empty.text = "";
    empty.fill.color = "#ff0000";
    add(empty);
    auto table = seventhslide::freeform::make_table_object(doc, 1, 1, {1920, 1080});
    table.table.cells = {"<b>{ Alert-Message }</b>\nHymn"};
    add(table);

    const auto shown = [&](const std::string& message) {
        SlideBuildInput in;
        in.kind = BuildKind::Freeform;
        in.selection.kind = ContentKind::Freeform;
        in.freeform = doc;
        in.outputs = {make_song_oc()};
        const auto built = build_slides(in, measurer);
        const auto frame = frame_with_message(
            {built.outputs.at(0), SceneMode::Freeform, 1920, 1080, 0, {}, &measurer}, message);
        std::vector<std::string> out;
        for (const auto& so : frame.objects) {
            if (so.object && so.object->type == seventhslide::canvas::ObjectType::Table) {
                out.push_back("table: " + so.object->table.cells.at(0));
            } else {
                out.push_back(so.text ? seventhslide::model::plain_text_lines(so.text->lines) : "");
            }
        }
        return out;
    };
    using Texts = std::vector<std::string>;
    // A box without the token stays, even an empty one.
    CHECK(shown("a <b>x") == Texts{"Now: a <b>x", "", "table: <b>a &lt;b>x</b>\nHymn"});
    CHECK(shown("") == Texts{"", "table: Hymn"});
    // A document's own field of that name is a field.
    doc.decks[0].slides[0].objects.pop_back();
    doc.fields["alert-message"] = "Mine";
    CHECK(shown("Go") == Texts{"Now: Mine", ""});
}

TEST_CASE("Each title slide names itself and the section after it", "[scene][indicator][title]")
{
    ApproxTextMeasurer measurer;
    auto in = input_for(ContentKind::Song);
    in.song.title = "A Mighty Fortress";
    in.song.lyrics = "---[Verse:1]---\nOne\n\n---[Chorus:1]---\nTwo\n";
    auto oc = make_song_oc();
    auto title = th::title_text_element();
    title.object.text = "{current-verse}, then {next-verse}";
    th::use_song_theme(oc, th::with_titles(json::object(), th::design_of(oc), {title}));
    in.outputs.push_back(oc);
    using Texts = std::vector<std::string>;
    const auto titles = [&](const char* order) {
        in.song.verse_order = order;
        const auto built = build_slides(in, measurer);
        Texts out;
        for (int s = 0; s < built.outputs.at(0).slide_count(); ++s) {
            const auto frame =
                build_scene_frame({built.outputs[0], SceneMode::Song, 1920, 1080, s, {}});
            for (const auto& box : frame.overlay.boxes) {
                out.push_back(seventhslide::model::plain_text(box.lines.at(0)));
            }
        }
        return out;
    };
    CHECK(titles("t1 v1 t1 c1") == Texts{"Title 1, then Verse 1", "Title 2, then Chorus 1"});
    // The same section after both, and a theme change between them.
    CHECK(titles("t1 v1 t1 v1") == Texts{"Title 1, then Verse 1", "Title 2, then Verse 1"});
    CHECK(titles("t1 v1 TH1 t1 c1") == Texts{"Title 1, then Verse 1", "Title 2, then Chorus 1"});

    in.song.verse_order = "t1 v1 TH1 t1 c1";
    const auto built = build_slides(in, measurer);
    CHECK(built.player.all_line_labels == Texts{"t1", "v1", "t2", "c1"});
    CHECK(built.outputs.at(0).verse_codes == Texts{"t1", "v1", "t2", "c1"});
}

TEST_CASE("A theme's text and indicators name the slide's verse and the next", "[scene][indicator]")
{
    ApproxTextMeasurer measurer;
    auto oc = make_song_oc();
    auto design = th::design_of(oc);
    auto text = th::title_text_element();
    text.object.id = "te_verse";
    text.object.text = "{current-verse}\n{-next-verse} next, {next-verse-type-s}{next-verse-num}";
    th::add_element(design.song, text);
    auto indicator = th::indicator_element();
    indicator.object.indicator_shows = seventhslide::canvas::IndicatorShows::Next;
    indicator.object.indicator_label = seventhslide::canvas::IndicatorLabel::Name;
    th::add_element(design.song, indicator);
    auto title = th::title_text_element();
    title.object.text = "Opens with {next-verse}";
    th::use_song_theme(oc, th::with_titles(json::object(), design, {title, indicator}));
    auto in = song_input("---[Verse:1]---\nOne\n\n---[Chorus:1]---\nTwo\n", "t1 v1 c1", {oc});
    in.song.title = "A Mighty Fortress";

    const auto built = build_slides(in, measurer);
    REQUIRE(built.outputs.at(0).slide_count() == 3);
    const auto frame_of = [&](int slide) {
        return build_scene_frame({built.outputs[0], SceneMode::Song, 1920, 1080, slide, {}});
    };
    const auto title_frame = frame_of(0);
    REQUIRE(title_frame.overlay.boxes.size() == 1);
    CHECK(seventhslide::model::plain_text(title_frame.overlay.boxes[0].lines.at(0))
          == "Opens with Verse 1");
    CHECK(element_text(title_frame, "te_indicator") == "Verse 1");

    const auto verse = frame_of(1);
    CHECK(element_text(verse, "te_verse") == "Verse 1\nChorus 1 next, C1");
    CHECK(element_text(verse, "te_indicator") == "Chorus 1");
    // No next section: the {-next-verse} line and the indicator are gone.
    const auto chorus = frame_of(2);
    CHECK(element_text(chorus, "te_verse") == "Chorus 1");
    CHECK(object(chorus, "te_indicator") == nullptr);
}

TEST_CASE("A theme indicator shows a verse played twice running twice", "[scene][indicator]")
{
    ApproxTextMeasurer measurer;
    auto oc = make_song_oc();
    auto design = th::design_of(oc);
    th::add_element(design.song, th::indicator_element());
    th::use_design(oc, design);
    auto in = song_input(
        "---[Verse:1]---\nOne\n\n---[Verse:2]---\nTwo\n\n---[Verse:3]---\nThree\n\n"
        "---[Verse:4]---\nFour\n",
        "V1 V2 V3 V3 V4", {oc});

    const auto built = build_slides(in, measurer);
    REQUIRE(built.outputs.size() == 1);
    const auto& rt = built.outputs[0];
    REQUIRE(rt.verse_codes == std::vector<std::string>{"v1", "v2", "v3", "v3", "v4"});

    // The slide each V3 starts on.
    const auto slide_of_section = [&rt](int section) {
        for (std::size_t i = 0; i < rt.verse_indices.size() && i < rt.line_to_slide.size(); ++i) {
            if (rt.verse_indices[i] == section) {
                return rt.line_to_slide[i];
            }
        }
        return -1;
    };
    const auto indicator_on = [&](int slide) {
        return first_line_on(build_scene_frame({rt, SceneMode::Song, 1920, 1080, slide, {}}),
                             "te_indicator");
    };
    using seventhslide::scene::indicator_line;
    const int first = slide_of_section(2);
    const int again = slide_of_section(3);
    REQUIRE(first >= 0);
    REQUIRE(again > first);
    CHECK(indicator_on(first)
          == indicator_line({{"V1", false}, {"V2", false}, {"V3", true}, {"V3", false}, {"V4", false}}));
    CHECK(indicator_on(again)
          == indicator_line({{"V1", false}, {"V2", false}, {"V3", false}, {"V3", true}, {"V4", false}}));

    // The slide's first line is marked, not a title after it on the slide.
    auto opened = rt;
    opened.verse_codes = {"i1", "t1", "v3", "v3", "v4"};
    std::ranges::replace(opened.line_to_slide, slide_of_section(1), slide_of_section(0));
    CHECK(first_line_on(build_scene_frame({opened, SceneMode::Song, 1920, 1080, 0, {}}), "te_indicator")
          == indicator_line({{"I1", true}, {"T1", false}, {"V3", false}, {"V3", false}, {"V4", false}}));
}

TEST_CASE("A Freeform indicator shows a verse played twice running twice", "[scene][indicator][freeform]")
{
    // V1 V2 V3 V3 V4 as cues: each V3 is two lines on one slide, and the
    // repeat's first line starts a section of its own.
    const auto cue = [](const char* id, const char* text, int number, bool starts = false) {
        json j = {{"id", id}, {"text", text}, {"verse_type", "Verse"}, {"verse_number", number}};
        if (starts) {
            j["section_start"] = true;
        }
        return j;
    };
    json slides = json::array();
    for (int i = 1; i <= 5; ++i) {
        slides.push_back({{"id", "s" + std::to_string(i)}, {"objects", json::array()}});
    }
    auto doc = seventhslide::freeform::Document::from_json({
        {"schema", "seventhslide.freeform"},
        {"schema_version", seventhslide::freeform::k_schema_version},
        {"name", "Repeat"},
        {"line_control", true},
        {"next_id", 100},
        {"cues",
         {cue("c1", "one", 1), cue("c2", "two", 2), cue("c3", "three", 3), cue("c4", "more", 3),
          cue("c5", "three", 3, true), cue("c6", "more", 3), cue("c7", "four", 4)}},
        {"decks",
         {{{"output", "out-main"},
           {"canvas", {{"width", 1920}, {"height", 1080}}},
           {"line_to_slide", {0, 1, 2, 2, 3, 3, 4}},
           {"slides", slides}}}},
    });
    // One indicator per slide, all with one id: a frame has its slide's.
    for (int slide = 0; slide < 5; ++slide) {
        auto indicator = seventhslide::freeform::make_indicator_object(doc, {1920, 1080});
        indicator.id = "indicator";
        REQUIRE(seventhslide::test::add_object(doc, "out-main", slide, std::move(indicator)));
    }
    seventhslide::freeform::normalize(doc);
    REQUIRE(doc.cues[4].section_start);

    ApproxTextMeasurer measurer;
    OutputConfig oc{.id = "out-main", .name = "Main"};
    const auto indicator_at = [&](const seventhslide::freeform::Document& d, int line) {
        auto in = input_for(ContentKind::Freeform, {oc});
        in.freeform = d;
        const auto built = build_slides(in, measurer);
        REQUIRE(built.outputs.size() == 1);
        const auto& rt = built.outputs[0];
        REQUIRE(line < static_cast<int>(rt.line_to_slide.size()));
        const auto frame = build_scene_frame(
            {rt, SceneMode::Freeform, 1920, 1080,
             rt.line_to_slide[static_cast<std::size_t>(line)], {}, &measurer, line});
        return first_line_on(frame, "indicator");
    };

    using seventhslide::scene::indicator_line;
    // Both lines of the first V3 light the first; both of the repeat, the second.
    for (const int line : {2, 3}) {
        CHECK(indicator_at(doc, line)
              == indicator_line({{"V1", false}, {"V2", false}, {"V3", true}, {"V3", false}, {"V4", false}}));
    }
    for (const int line : {4, 5}) {
        CHECK(indicator_at(doc, line)
              == indicator_line({{"V1", false}, {"V2", false}, {"V3", false}, {"V3", true}, {"V4", false}}));
    }

    // Without the mark the four V3 lines are one section, as before.
    REQUIRE(seventhslide::freeform::set_cue_section_start(doc, 4, false));
    CHECK(indicator_at(doc, 4)
          == indicator_line({{"V1", false}, {"V2", false}, {"V3", true}, {"V4", false}}));
}

TEST_CASE("show_lyrics hides the song body and keeps the chrome", "[scene][show_lyrics]")
{
    ApproxTextMeasurer measurer;
    auto oc = make_song_oc();
    seventhslide::test::set_look(oc, {{"show_lyrics", false}});
    auto design = th::design_of(oc);
    th::add_element(design.song, th::indicator_element());
    th::use_design(oc, design);
    auto in = song_input("---[Verse:1]---\nOne\n[---][---]\nTwo\n", "v1", {oc});

    const auto built = build_slides(in, measurer);
    REQUIRE(built.outputs.size() == 1);
    // Layout still runs: hiding the box must not renumber lines for the other
    // outputs, which share one global line index.
    REQUIRE(built.outputs[0].layout.groups.size() >= 1);

    const auto frame =
        build_scene_frame({built.outputs[0], SceneMode::Song, 1920, 1080, 0,
                           song_extras({.authors = {"Writer"}, .show_copyright = true})});
    REQUIRE_FALSE(frame.text.has_value());
    REQUIRE(frame.background.color == "#010203");
    REQUIRE_FALSE(element_text(frame, "te_indicator").empty());
    REQUIRE_FALSE(element_text(frame, "te_copyright").empty());
}

TEST_CASE("Follow-lines sets the active line and the other lines in their own types", "[scene][lines]")
{
    ApproxTextMeasurer measurer;
    auto oc = make_song_oc();
    seventhslide::test::set_look(
        oc, {{"font_size", 48},  // a body key: the look's elements are made again
             {"follow_lines", 2},
             {"active_line", {{"family", "Georgia"}, {"bold", true}, {"underline", true}}},
             {"other_lines", {{"size", 24}, {"italic", true}, {"color", "#777777"}}}});
    auto in = song_input("---[Verse:1]---\nOne\n[---][---]\nTwo\n[---][---]\nThree\n", "v1", {oc});

    const auto built = build_slides(in, measurer);
    REQUIRE(built.outputs.size() == 1);
    auto frame = build_scene_frame({built.outputs[0], SceneMode::Song, 1920, 1080, 0, {}});
    REQUIRE(frame.text.has_value());
    REQUIRE(frame.text->lines.size() >= 2);
    const auto& box = frame.text->box;
    const auto& active = frame.text->lines[0];
    const auto& other = frame.text->lines[1];
    REQUIRE(active.role == SceneLineRole::Active);
    REQUIRE(active.type.family == "Georgia");
    REQUIRE(active.type.bold == true);
    REQUIRE(other.role == SceneLineRole::Follow);
    REQUIRE(other.type.size == 24);
    REQUIRE(other.type.italic == true);
    REQUIRE(other.type.color == "#777777");

    // Over the box: the active line keeps its size and colour; the other
    // lines keep its family.
    const auto a = seventhslide::canvas::painted_type(box, active.type);
    REQUIRE(a.size == 48);
    REQUIRE(a.color == "#ffffff");
    REQUIRE(a.underline);
    const auto o = seventhslide::canvas::painted_type(box, other.type);
    REQUIRE(o.family == "Helvetica");
    REQUIRE_FALSE(o.bold);

    // Each line is measured in its own type: the other lines' rows are half
    // the active line's.
    seventhslide::scene::measure_text_content(*frame.text, measurer);
    REQUIRE(active.metrics.has_value());
    REQUIRE(other.metrics.has_value());
    REQUIRE(other.metrics->height < active.metrics->height);
}

TEST_CASE("An audio frame cuts what its stack showed, whatever the themes say",
          "[scene][transitions][audio]")
{
    ApproxTextMeasurer measurer;
    OutputConfig oc = make_song_oc();
    // Every content type fades, and so does the background.
    seventhslide::test::set_look(
        oc, {{"transitions", seventhslide::test::every_transition(
                                 {seventhslide::model::TransitionType::Fade, 600})}});
    oc.bg_themes.front().style["bg_enable_fade"] = true;
    oc.bg_themes.front().style["bg_fade_duration"] = 900;
    auto in = input_for(ContentKind::Audio, {oc});
    const auto built = build_slides(in, measurer);
    const auto audio = build_scene_frame({built.outputs[0], SceneMode::Audio, 1920, 1080, 0, {}});
    // Audio is no theme context: it paints nothing, and comes in as a stack
    // cleared goes, by a cut.
    CHECK_FALSE(audio.content_transition.plays());
    CHECK(audio.background.type == seventhslide::scene::SceneBackground{}.type);
    const auto video = build_scene_frame({built.outputs[0], SceneMode::Video, 1920, 1080, 0, {}});
    CHECK(video.content_transition.plays());
}

TEST_CASE("A frame changes by its own content type's transition", "[scene][transitions][contexts]")
{
    ApproxTextMeasurer measurer;
    OutputConfig oc = make_song_oc();
    seventhslide::test::set_look(oc, {{"transitions", seventhslide::test::every_transition({})}});
    auto& style = oc.media_themes.front().style;
    seventhslide::theme::set_context_transition(
        style, seventhslide::theme::ElementContext::Video,
        {seventhslide::model::TransitionType::Fade, 700});
    // The Live area is its own: a source goes in the right half.
    auto set = seventhslide::theme::ElementSet::from_json(seventhslide::theme::element_model(style));
    for (auto& el : set.live) {
        el.object.x = 960;
        el.object.w = 960;
    }
    style["elements"] = set.to_json();
    oc.bg_themes.front().style["bg_enable_fade"] = true;
    oc.bg_themes.front().style["bg_fade_duration"] = 900;

    auto in = input_for(ContentKind::Video, {oc});
    const auto built = build_slides(in, measurer);
    seventhslide::scene::SceneExtras extras;
    extras.video = seventhslide::scene::SceneVideoMedia{.url = "/static/videos/clip.mp4"};
    const auto video = build_scene_frame({built.outputs[0], SceneMode::Video, 1920, 1080, 0, extras});
    CHECK(video.content_transition
          == seventhslide::model::Transition{seventhslide::model::TransitionType::Fade, 700});
    // The black under a video is part of it: it comes in as the video does,
    // and no background theme's fade reaches it (media takes none).
    CHECK(video.background_transition == video.content_transition);
    const auto image = build_scene_frame({built.outputs[0], SceneMode::Image, 1920, 1080, 0, {}});
    CHECK_FALSE(image.content_transition.plays());
    const auto empty = build_scene_frame({built.outputs[0], SceneMode::Empty, 1920, 1080, 0, {}});
    CHECK_FALSE(empty.content_transition.plays());

    extras = {};
    extras.live = seventhslide::scene::SceneLiveMedia{};
    const auto live = build_scene_frame({built.outputs[0], SceneMode::Live, 1920, 1080, 0, extras});
    REQUIRE(live.live.has_value());
    CHECK(live.live->area.x == 960);
    CHECK(live.live->area.width == 960);
    REQUIRE(video.video.has_value());
    CHECK(video.video->area.x == 0);
}

TEST_CASE("A live source's frame takes what it shows once lost from its media theme",
          "[scene][live]")
{
    ApproxTextMeasurer measurer;
    OutputConfig oc = make_song_oc();
    auto in = input_for(ContentKind::Live);
    const auto live_frame = [&](const OutputConfig& output) {
        in.outputs = {output};
        const auto built = build_slides(in, measurer);
        seventhslide::scene::SceneExtras extras;
        extras.live = seventhslide::scene::SceneLiveMedia{.source = "ndi:CAM"};
        return build_scene_frame({built.outputs[0], SceneMode::Live, 1920, 1080, 0, extras});
    };

    // Held, as a theme is made.
    auto held = live_frame(oc);
    REQUIRE(held.live.has_value());
    CHECK_FALSE(held.live->clear_when_lost);

    // Clear, when the media theme says so.
    oc.media_themes.front().style["live_signal_loss"] = "clear";
    const auto clear = live_frame(oc);
    REQUIRE(clear.live.has_value());
    CHECK(clear.live->clear_when_lost);
    CHECK(clear.live->area == held.live->area);
}

TEST_CASE("Each slot of a theme carries its element's place in the stack onto the frame",
          "[scene][paint_order]")
{
    using seventhslide::theme::ElementBinding;
    ApproxTextMeasurer measurer;
    OutputConfig oc = make_song_oc();
    auto set = seventhslide::theme::default_elements();
    const auto set_z = [](std::vector<seventhslide::theme::Element>& list, ElementBinding binding,
                          int z) {
        for (auto& el : list) {
            if (el.binding == binding) {
                el.object.z = z;
            }
        }
    };
    set_z(set.song, ElementBinding::Lyrics, 7);
    set_z(set.bible, ElementBinding::BibleText, 8);
    set_z(set.image, ElementBinding::ImageArea, 10);
    set_z(set.video, ElementBinding::VideoArea, 11);
    set_z(set.web, ElementBinding::WebArea, 12);
    set_z(set.live, ElementBinding::VideoArea, 13);
    auto title = seventhslide::theme::make_element(seventhslide::freeform::ObjectType::Text,
                                                   ElementBinding::Static, "te_title", {1920, 1080});
    title.object.text = "{song-title}";
    title.object.z = 14;
    set.titles.push_back(title);
    seventhslide::test::set_look(oc, {{"elements", set.to_json()}});

    const json style = {{"elements", set.to_json()}};
    const auto theme = seventhslide::theme::resolve_styles(style, {}, {1920, 1080});
    CHECK(theme.song.z == 7);
    CHECK(theme.bible.z == 8);
    CHECK(theme.image.z == 10);
    CHECK(theme.video.z == 11);
    CHECK(theme.web.z == 12);
    CHECK(theme.live.z == 13);
    const auto titles = seventhslide::theme::title_boxes(
        seventhslide::theme::visible_elements(theme.elements.titles, 0, 1, {}));
    REQUIRE(titles.size() == 1);
    CHECK(titles.front().z == 14);

    const auto song = frame_playing(oc, SceneMode::Song);
    REQUIRE(song.text.has_value());
    CHECK(song.text->z == 7);

    // A passage, and a song's title slide.
    {
        auto in = input_for(ContentKind::Bible, {oc});
        in.bible.chapter = 3;
        in.bible.verses = {{16, "For God so loved"}};
        const auto built = build_slides(in, measurer);
        const auto bible = build_scene_frame({built.outputs[0], SceneMode::Bible, 1920, 1080, 0, {}});
        REQUIRE(bible.text.has_value());
        CHECK(bible.text->z == 8);
    }
    {
        auto in = song_input("---[Verse:1]---\nLine one\n", "t1 v1", {oc});
        in.song.title = "We Have This Hope";
        const auto built = build_slides(in, measurer);
        REQUIRE(built.outputs[0].layout.groups[0].is_title);
        const auto title_slide =
            build_scene_frame({built.outputs[0], SceneMode::Song, 1920, 1080, 0,
                               song_extras(in.song)});
        const auto it = std::ranges::find_if(title_slide.overlay.boxes, [](const auto& box) {
            return seventhslide::model::plain_text_lines(box.lines).find("Hope")
                   != std::string::npos;
        });
        REQUIRE(it != title_slide.overlay.boxes.end());
        CHECK(it->z == 14);
    }

    const auto media_frame = [&](SceneMode mode) {
        auto in = input_for(content_kind_of(mode), {oc});
        const auto built = build_slides(in, measurer);
        seventhslide::scene::SceneExtras extras;
        extras.image = seventhslide::scene::SceneImageMedia{.url = "/static/images/a.png"};
        extras.video = seventhslide::scene::SceneVideoMedia{.url = "/static/videos/a.mp4"};
        extras.web = seventhslide::scene::SceneWebMedia{.url = "https://example.org"};
        extras.live = seventhslide::scene::SceneLiveMedia{};
        return build_scene_frame({built.outputs[0], mode, 1920, 1080, 0, extras});
    };
    CHECK(media_frame(SceneMode::Image).image->area.z == 10);
    CHECK(media_frame(SceneMode::Video).video->area.z == 11);
    CHECK(media_frame(SceneMode::Web).web->area.z == 12);
    CHECK(media_frame(SceneMode::Live).live->area.z == 13);

    // A design preview's area is the same, in the stack too.
    const auto card = seventhslide::scene::build_theme_draft_frame(
        style, seventhslide::scene::DraftContext::Image, measurer);
    REQUIRE(card.image.has_value());
    CHECK(card.image->area.z == 10);
}

TEST_CASE("An upcoming lines box shows the lines after the slide", "[scene][upcoming]")
{
    using seventhslide::freeform::ObjectType;
    using seventhslide::model::Transition;
    using seventhslide::model::TransitionType;
    using seventhslide::theme::ElementBinding;
    using seventhslide::theme::make_element;
    ApproxTextMeasurer measurer;
    const Transition fade{TransitionType::Fade, 500};

    // Two verses, a slide each; a song design with a box of the next slide, a
    // box of the next line, and in its title design one of the next slide.
    const auto build_with = [&](bool upcoming, std::string_view order,
                                std::optional<Transition> own = std::nullopt) {
        OutputConfig oc = make_song_oc();
        seventhslide::test::set_look(
            oc, {{"follow_lines", 0}, {"transitions", seventhslide::test::every_transition(fade)}});
        auto design = th::design_of(oc);
        if (upcoming) {
            auto next = make_element(ObjectType::Text, ElementBinding::Upcoming, "te_next", {1920, 1080});
            if (own) {
                next.object.transition = *own;
            }
            th::add_element(design.song, next);
            auto line = make_element(ObjectType::Text, ElementBinding::Upcoming, "te_line", {1920, 1080});
            line.body.upcoming_shows = seventhslide::theme::UpcomingShows::NextLines;
            line.body.upcoming_count = 1;
            line.object.fill.color = "#80000000";
            th::add_element(design.song, line);
            next.object.id = "te_title_next";
            th::add_element(design.titles, next);
            auto title = th::title_text_element("A title");
            title.object.id = "te_title_name";
            th::add_element(design.titles, title);
        }
        th::use_design(oc, design);
        auto in = song_input("---[Verse:1]---\nOne\nTwo\n---[Verse:2]---\nThree\nFour\n",
                             std::string(order), {oc});
        return build_slides(in, measurer);
    };
    const auto frame_at = [&](const seventhslide::build::SlideBuildResult& built, int slide) {
        return build_scene_frame(
            {built.outputs[0], SceneMode::Song, 1920, 1080, slide, {}, &measurer});
    };
    const auto built = build_with(true, "v1 v2");
    REQUIRE(built.outputs[0].layout.groups.size() == 2);
    const auto first = frame_at(built, 0);
    CHECK(element_text(first, "te_next") == "Three\nFour");
    CHECK(element_text(first, "te_line") == "Three");
    // It changes as the slide's words do.
    REQUIRE(object(first, "te_next") != nullptr);
    CHECK(first.content_transition == fade);
    CHECK(object(first, "te_next")->transition == fade);
    // Nothing is still to come on the last slide: a box with a fill keeps
    // it, its words gone.
    const auto last = frame_at(built, 1);
    CHECK(object(last, "te_next") == nullptr);
    REQUIRE(object(last, "te_line") != nullptr);
    CHECK(object(last, "te_line")->object.has_value());
    CHECK_FALSE(object(last, "te_line")->text.has_value());
    // The lyrics box is as it is without one.
    CHECK(frame_at(build_with(false, "v1 v2"), 0).text == first.text);

    // A transition of its own is its own.
    const Transition push{TransitionType::Push, 300};
    const auto own = frame_at(build_with(true, "v1 v2", push), 0);
    REQUIRE(object(own, "te_next") != nullptr);
    CHECK(object(own, "te_next")->transition == push);

    // A title slide, with title boxes of its own, shows the first lyric slide.
    const auto titled = build_with(true, "t1 v1 v2");
    REQUIRE(titled.outputs[0].layout.groups[0].is_title);
    const auto title = frame_at(titled, 0);
    CHECK_FALSE(title.overlay.empty());
    CHECK(element_text(title, "te_title_next") == "One\nTwo");
    CHECK(object(title, "te_next") == nullptr);
}

TEST_CASE("An app that does not know a box's binding paints nothing for it", "[scene][upcoming]")
{
    // What an older app reads of an upcoming lines box: a static text box
    // with no words.
    auto stored = json(seventhslide::theme::make_element(seventhslide::freeform::ObjectType::Text,
                                                         seventhslide::theme::ElementBinding::Upcoming,
                                                         "te_next", {1920, 1080}));
    stored["binding"] = "a_binding_from_later";
    const auto el = stored.get<seventhslide::theme::Element>();
    CHECK(el.binding == seventhslide::theme::ElementBinding::Static);
    CHECK(el.object.text.empty());
    CHECK(seventhslide::scene::build_theme_element_objects({el}, {}).empty());
}

TEST_CASE("An upcoming lines box in a Bible design shows the verses after the slide",
          "[scene][bible][upcoming]")
{
    using seventhslide::freeform::ObjectType;
    using seventhslide::model::Transition;
    using seventhslide::model::TransitionType;
    using seventhslide::theme::ElementBinding;
    using seventhslide::theme::make_element;
    ApproxTextMeasurer measurer;
    const Transition fade{TransitionType::Fade, 500};

    const auto build_with = [&](bool numbers) {
        OutputConfig oc = make_song_oc();
        seventhslide::test::set_look(
            oc, {{"bible_fluid_verses", false},
                 {"transitions", seventhslide::test::every_transition(fade)}});
        auto design = th::design_of(oc);
        th::element_in(design.bible, "te_bible_text").body.show_verse_numbers = numbers;
        th::add_element(design.bible, make_element(ObjectType::Text, ElementBinding::Upcoming,
                                                   "te_next", {1920, 1080}));
        th::use_design(oc, design);
        auto in = input_for(ContentKind::Bible, {oc});
        in.bible.chapter = 1;
        in.bible.verses = {{1, "In the beginning"}, {2, "And the earth"}};
        return build_slides(in, measurer);
    };
    const auto frame_at = [&](const seventhslide::build::SlideBuildResult& built, int slide) {
        return build_scene_frame(
            {built.outputs[0], SceneMode::Bible, 1920, 1080, slide, {}, &measurer});
    };

    const auto built = build_with(false);
    REQUIRE(built.outputs[0].slide_texts.size() == 2);
    const auto first = frame_at(built, 0);
    CHECK(element_text(first, "te_next") == "And the earth");
    REQUIRE(object(first, "te_next") != nullptr);
    CHECK(object(first, "te_next")->transition == fade);
    CHECK(element_text(frame_at(built, 1), "te_next").empty());
    // With the verse numbers the Bible box shows.
    CHECK(element_text(frame_at(build_with(true), 0), "te_next") == "1:2 And the earth");
}
