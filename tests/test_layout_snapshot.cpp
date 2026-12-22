// Three outputs built together, with songs and a passage: every slide's
// frame and the designer's previews match the snapshot in
// fixtures/layout/builds.expected.json. A Slide breaks setting that cannot
// take effect changes nothing.
//
// After a change meant to alter layout, write the snapshot again with
// SEVENTHSLIDE_UPDATE_LAYOUT_SNAPSHOT=1 set, and review its diff with the
// change. The text is measured by ApproxTextMeasurer, which uses no fonts,
// so the snapshot is the same on every platform.

#include <catch2/catch_test_macros.hpp>

#include "fixture_files.hpp"
#include "theme_test_helpers.hpp"

#include <seventhslide/build/slide_builder.hpp>
#include <seventhslide/layout/overlays.hpp>
#include <seventhslide/layout/text_measurer.hpp>
#include <seventhslide/model/rich_text.hpp>
#include <seventhslide/scene/scene_builder.hpp>
#include <seventhslide/scene/theme_draft_preview.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <ostream>
#include <string>
#include <utility>
#include <vector>

using nlohmann::json;
using seventhslide::build::BuildKind;
using seventhslide::build::OutputRuntime;
using seventhslide::build::SlideBuildInput;
using seventhslide::build::SlideBuildResult;
using seventhslide::layout::ApproxTextMeasurer;
using seventhslide::model::ContentKind;
using seventhslide::model::OutputConfig;
using seventhslide::model::ThemeEntry;
using seventhslide::scene::DraftContext;
using seventhslide::scene::SceneFrame;
using seventhslide::scene::SceneLineRole;
using seventhslide::scene::SceneTextContent;
using seventhslide::scene::SceneTextLine;

namespace {

std::filesystem::path snapshot_file()
{
    return seventhslide::test::fixtures_dir("layout") / "builds.expected.json";
}

[[nodiscard]] bool update_snapshot()
{
    const char* v = std::getenv("SEVENTHSLIDE_UPDATE_LAYOUT_SNAPSHOT");
    return v != nullptr && v[0] != '\0' && std::string(v) != "0";
}

/// A measurement as the snapshot keeps it: to a thousandth of a pixel.
json px(double v)
{
    return std::round(v * 1000.0) / 1000.0;
}

std::string role_name(SceneLineRole role)
{
    if (role == SceneLineRole::Active) {
        return "active";
    }
    return role == SceneLineRole::Follow ? "follow" : "normal";
}

json line_json(const SceneTextLine& line)
{
    json j = {{"text", seventhslide::model::format_inline_markup(line.runs)},
              {"role", role_name(line.role)}};
    if (!line.type.empty()) {
        j["type"] = line.type;
    }
    if (line.margin_top_px != 0) {
        j["gap"] = line.margin_top_px;
    }
    std::string wrap;
    wrap += line.wrap_continue ? "c" : "";
    wrap += line.wrap_in_word ? "w" : "";
    wrap += line.wrap_kept ? "k" : "";
    if (!wrap.empty()) {
        j["wrap"] = wrap;
    }
    if (line.has_chords) {
        std::string names;
        for (const auto& item : line.chords.items) {
            if (item.cell.chord) {
                names += (names.empty() ? "" : " ") + *item.cell.chord;
            }
        }
        j["chords"] = names;
    }
    if (line.metrics) {
        const auto& m = *line.metrics;
        j["size"] = {px(m.width), px(m.height), px(m.baseline), px(m.chord_baseline)};
    }
    return j;
}

json text_json(const SceneTextContent& text)
{
    const auto& box = text.box;
    json lines = json::array();
    for (const auto& line : text.lines) {
        lines.push_back(line_json(line));
    }
    return {{"box", {box.x, box.y, box.width, box.height, box.font_size}},
            {"z", text.z},
            {"lines", std::move(lines)}};
}

json overlay_box_json(const seventhslide::layout::OverlayBox& box)
{
    json lines = json::array();
    for (const auto& line : box.lines) {
        lines.push_back(seventhslide::model::format_inline_markup(line));
    }
    json j = {{"box", {px(box.x), px(box.y), px(box.w), px(box.h), box.font_size}},
              {"lines", std::move(lines)}};
    if (box.layout) {
        json rows = json::array();
        for (const auto& row : box.layout->rows) {
            rows.push_back({px(row.x), px(row.y), px(row.width), px(row.height)});
        }
        j["rows"] = std::move(rows);
        j["height"] = px(box.layout->height);
        j["scale"] = px(box.layout->font_scale);
    }
    return j;
}

json frame_json(const SceneFrame& frame)
{
    json j = {{"slide", frame.slide_index},
              {"mode", static_cast<int>(frame.mode)},
              {"background", frame.background.color},
              {"transition", frame.content_transition}};
    if (frame.text) {
        j["text"] = text_json(*frame.text);
    }
    if (!frame.overlay.empty()) {
        json boxes = json::array();
        for (const auto& box : frame.overlay.boxes) {
            boxes.push_back(overlay_box_json(box));
        }
        j["overlay"] = std::move(boxes);
    }
    json objects = json::array();
    for (const auto& obj : frame.objects) {
        json o = {{"id", obj.id}, {"z", obj.z}};
        if (obj.text) {
            o["text"] = overlay_box_json(*obj.text);
        }
        objects.push_back(std::move(o));
    }
    if (!objects.empty()) {
        j["objects"] = std::move(objects);
    }
    return j;
}

/// One output's slides as the build made them, and each slide's frame.
json runtime_json(const OutputRuntime& rt,
                  BuildKind kind,
                  const OutputConfig& oc,
                  const seventhslide::scene::SceneExtras& extras,
                  ApproxTextMeasurer& measurer)
{
    json groups = json::array();
    for (const auto& g : rt.layout.groups) {
        json group = {{"lines", g.indices}, {"active", g.active_count}};
        if (g.is_title) {
            group["title"] = true;
        }
        if (g.owner_line >= 0) {
            group["owner"] = g.owner_line;
        }
        groups.push_back(std::move(group));
    }
    json frames = json::array();
    for (int i = 0; i < rt.slide_count(); ++i) {
        seventhslide::scene::SceneFrameRequest req{
            rt, seventhslide::scene::scene_mode_from_build_kind(kind), oc.canvas_width,
            oc.canvas_height, i, extras};
        req.measurer = &measurer;
        frames.push_back(frame_json(seventhslide::scene::build_scene_frame(req)));
    }
    json j = {{"output", rt.output_id},
              {"slides", rt.slide_count()},
              {"line_to_slide", rt.line_to_slide},
              {"verse_codes", rt.verse_codes},
              {"verse_indices", rt.verse_indices},
              {"frames", std::move(frames)}};
    if (!groups.empty()) {
        j["groups"] = std::move(groups);
        j["row_lines"] = rt.layout.row_lines;
    }
    if (!rt.slide_style_index.empty()) {
        j["slide_style_index"] = rt.slide_style_index;
    }
    if (!rt.slide_texts.empty()) {
        j["slide_texts"] = rt.slide_texts;
        j["slide_citations"] = rt.slide_citations;
    }
    return j;
}

json build_json(const SlideBuildInput& in, const seventhslide::scene::SceneExtras& extras)
{
    ApproxTextMeasurer measurer;
    const SlideBuildResult built = seventhslide::build::build_slides(in, measurer);
    json outputs = json::array();
    for (std::size_t i = 0; i < built.outputs.size(); ++i) {
        outputs.push_back(runtime_json(built.outputs[i], built.kind, in.outputs.at(i), extras,
                                       measurer));
    }
    return {{"lines", built.player.all_lines},
            {"labels", built.player.all_line_labels},
            {"chords", built.player.all_line_chords},
            {"outputs", std::move(outputs)}};
}

OutputConfig output(std::string id, int width, int height, const json& look)
{
    OutputConfig oc;
    oc.name = id;
    oc.id = std::move(id);
    oc.canvas_width = width;
    oc.canvas_height = height;
    seventhslide::test::set_look(oc, look);
    return oc;
}

/// The three outputs every case builds for: the audience's, with a verse
/// indicator and a title slide design; a band's stage screen, smaller, with
/// two lines ahead, chords as capo shapes and verse numbers; a lower third of
/// one row, too small for a wrapped line, that shows no passage. Main and
/// Stage have a larger song theme a theme chip can pick.
std::vector<OutputConfig> outputs()
{
    auto audience = output("out-main", 1920, 1080,
                       {{"font_size", 60},
                        {"width_px", 1600},
                        {"height_px", 700},
                        {"fluid_slides", true},
                        {"show_bible_text", true},
                        {"bible_main_font_size", 56},
                        {"show_bible_verse_numbers", false}});
    auto design = seventhslide::test::design_of(audience);
    seventhslide::test::add_element(design.song, seventhslide::test::indicator_element());
    auto title = seventhslide::test::title_text_element();
    title.object.id = "te_title1";
    seventhslide::test::add_element(design.titles, title);
    seventhslide::test::use_design(audience, design);
    audience.song_themes.front().style["show_title_slides"] = true;

    auto stage = output("out-stage", 1280, 720,
                        {{"font_size", 40},
                         {"width_px", 1200},
                         {"height_px", 300},
                         {"follow_lines", 2},
                         {"show_chords", true},
                         {"chord_shapes", "capo"},
                         {"show_bible_text", true},
                         {"bible_text_box_width", 1200},
                         {"bible_text_box_height", 300},
                         {"bible_main_font_size", 36},
                         {"show_bible_verse_numbers", true}});

    auto lower = output("out-lower", 1920, 1080,
                        {{"font_size", 48},
                         {"width_px", 1700},
                         {"height_px", 70},
                         {"box_y", 920},
                         {"show_bible_text", false}});

    for (auto* oc : {&audience, &stage}) {
        oc->song_themes.push_back(ThemeEntry{
            "t-big", "Big", seventhslide::test::flat_style({{"font_size", 80}})});
    }
    return {audience, stage, lower};
}

struct SongCase {
    const char* name;
    const char* title;
    const char* lyrics;
    const char* order;
};

constexpr SongCase k_songs[] = {
    {"chords", "We Have This Hope",
     "---[Verse:1]---\n"
     "[G]Soon the heavens will [C]open [G]wide,\n"
     "Christ will [D]come to claim His [G]bride.\n"
     "All the [C]universe will [G]sing,\n"
     "Halle[Em]lujah! [D]Christ is [G]King!\n"
     "We have this hope, this faith and God's great love.\n"
     "We are united in Christ.\n",
     "v1"},
    {"long_lines", "Amazing Grace",
     "---[Verse:1]---\n"
     "[G]Amazing [D/F#]grace how [Cmaj7]sweet the [G]sound that [Dsus4]saved a "
     "[Em7]wretch like [C]me. I [G]once was [D]lost, but [G]now am [Am7]found; was "
     "[Bb]blind but [F#m7b5]now I [G]see[D]\n"
     "[G] [D] [Em] [C]\n"
     "<b>[G]Twas grace that</b> [D]taught my [F] <i>heart to [C]fear</i>\n"
     "---[Chorus:1]---\n"
     "[C]How [G]pre[Am]cious [F]did that [C]grace ap[G]pear [C]\n"
     "Supercalifragilistic[G]expialidocious[D]antidisestablishmentarianism\n"
     "No chords on this line, which is long enough to wrap in most of the boxes here\n",
     "v1 c1 v1"},
    {"forced_breaks", "Forced Break",
     "---[Verse:1]---\nLine A\n[---]\nLine B\nLine C\n[---][---]\nLine D\n"
     "---[Verse:2]---\nLine E\nLine F\n",
     "v1 v2 v1"},
    {"title_slide", "A Mighty Fortress",
     "---[Verse:1]---\nA mighty fortress is our God\nA bulwark never failing\n"
     "---[Verse:2]---\nDid we in our own strength confide\nOur striving would be losing\n",
     "t1 v1 v2"},
    {"theme_chip", "Holy Holy Holy",
     "---[Verse:1]---\nHoly, holy, holy! Lord God Almighty!\nEarly in the morning\n"
     "---[Chorus:1]---\nHoly, holy, holy, merciful and mighty\nGod in three persons\n",
     "v1 TH1 c1"},
};

json song_case(const SongCase& c, const std::vector<OutputConfig>& outs)
{
    SlideBuildInput in;
    in.kind = BuildKind::Song;
    in.selection.kind = ContentKind::Song;
    in.outputs = outs;
    in.ccli_licence_number = "1234567";
    in.song.title = c.title;
    in.song.lyrics = c.lyrics;
    in.song.verse_order = c.order;
    in.song.key = "G";
    in.song.transpose = 2;
    in.song.capo = 2;
    in.song.copyright = "Public domain";
    in.song.ccli_song_number = "22025";
    in.song.authors = {"Wayne Hooper"};
    in.song.show_copyright = true;
    in.song.theme_map = {
        {"active", "a1"},
        {"arrangements",
         json::array({json{{"id", "a1"},
                           {"name", "Default"},
                           {"order", c.order},
                           {"chips",
                            {{"TH1",
                              {{"out-main", {{"song", {{"theme", "t-big"}}}}},
                               {"out-stage", {{"song", {{"theme", "t-big"}}}}}}}}}}})}};

    seventhslide::scene::SceneExtras extras;
    extras.copyright_vars =
        seventhslide::layout::song_template_vars(in.song, in.ccli_licence_number);
    extras.song_copyright = true;
    return build_json(in, extras);
}

json passage_case(const std::vector<OutputConfig>& outs)
{
    SlideBuildInput in;
    in.kind = BuildKind::Bible;
    in.selection.kind = ContentKind::Bible;
    in.outputs = outs;
    in.bible.chapter = 23;
    in.bible.verses = {
        {1, "The Lord is my shepherd;\nI shall not want."},
        {2, "He makes me to lie down in green pastures;\nHe leads me beside the still waters."},
        {3, "He restores my soul;\nHe leads me in the paths of righteousness\nFor His name's sake."},
        {4, "Yea, though I walk through the valley of the shadow of death, I will fear no "
            "evil; for You are with me; Your rod and Your staff, they comfort me. You "
            "prepare a table before me in the presence of my enemies; You anoint my head "
            "with oil; my cup runs over."},
        {6, "Surely goodness and mercy shall follow me\nAll the days of my life;\n"
            "And I will dwell in the house of the Lord\nForever."},
    };
    seventhslide::scene::SceneExtras extras;
    extras.bible_ref_vars = {{"reference", "Psalm 23:1-6"}, {"version", "NKJV"}};
    return build_json(in, extras);
}

/// The designer's preview of Main's design in its song, passage and title
/// contexts.
json previews()
{
    const auto audience = outputs().front();
    ApproxTextMeasurer measurer;
    json out = json::object();
    const std::pair<const char*, DraftContext> contexts[] = {
        {"song", DraftContext::Song},
        {"bible", DraftContext::Bible},
        {"titles", DraftContext::Titles},
    };
    for (const auto& [name, context] : contexts) {
        const auto& style = context == DraftContext::Bible ? audience.bible_themes.front().style
                                                           : audience.song_themes.front().style;
        out[name] = frame_json(seventhslide::scene::build_theme_draft_frame(
            seventhslide::scene::isolate_text_preview_style(style), context, audience.canvas_width,
            audience.canvas_height, "preview", &measurer));
    }
    return out;
}

/// Every case: the songs built for ``song_outputs``, the passage for
/// ``passage_outputs``.
json snapshot(const std::vector<OutputConfig>& song_outputs,
              const std::vector<OutputConfig>& passage_outputs)
{
    json songs = json::object();
    for (const auto& c : k_songs) {
        songs[c.name] = song_case(c, song_outputs);
    }
    return {{"songs", std::move(songs)},
            {"passage", passage_case(passage_outputs)},
            {"previews", previews()}};
}

/// ``j`` as the snapshot file holds it, so a change shows in its diff: a value
/// that fits in 120 columns on one line, a longer one split, a space of
/// indent a level.
void write_json(std::ostream& out, const json& j, int indent = 0)
{
    constexpr std::size_t k_line = 120;
    const auto flat = j.dump();
    if (!j.is_structured() || j.empty() || flat.size() + indent <= k_line) {
        out << flat;
        return;
    }
    const std::string pad(static_cast<std::size_t>(indent) + 1, ' ');
    out << (j.is_array() ? "[\n" : "{\n");
    bool first = true;
    for (const auto& [key, value] : j.items()) {
        out << (first ? "" : ",\n") << pad;
        if (j.is_object()) {
            out << json(key).dump() << ": ";
        }
        write_json(out, value, indent + 1);
        first = false;
    }
    out << '\n' << std::string(static_cast<std::size_t>(indent), ' ') << (j.is_array() ? ']' : '}');
}

/// Where ``now`` first parts from ``was``: its path, or empty when they match.
/// Measurements may differ by a hundredth of a pixel; nothing else may.
std::string first_difference(const json& was, const json& now, const std::string& path)
{
    if (was.is_number() && now.is_number()) {
        const bool same = was.is_number_float() || now.is_number_float()
                              ? std::abs(was.get<double>() - now.get<double>()) <= 0.01
                              : was.get<std::int64_t>() == now.get<std::int64_t>();
        return same ? std::string{} : path + ": " + was.dump() + " -> " + now.dump();
    }
    if (was.type() != now.type()) {
        return path + ": " + was.dump() + " -> " + now.dump();
    }
    if (was.is_object()) {
        for (const auto& [key, value] : was.items()) {
            if (!now.contains(key)) {
                return path + "/" + key + ": gone";
            }
            auto diff = first_difference(value, now.at(key), path + "/" + key);
            if (!diff.empty()) {
                return diff;
            }
        }
        for (const auto& [key, value] : now.items()) {
            if (!was.contains(key)) {
                return path + "/" + key + ": new, " + value.dump();
            }
        }
        return {};
    }
    if (was.is_array()) {
        for (std::size_t i = 0; i < std::min(was.size(), now.size()); ++i) {
            auto diff = first_difference(was[i], now[i], path + "/" + std::to_string(i));
            if (!diff.empty()) {
                return diff;
            }
        }
        if (was.size() != now.size()) {
            return path + ": " + std::to_string(was.size()) + " entries -> "
                   + std::to_string(now.size());
        }
        return {};
    }
    return was == now ? std::string{} : path + ": " + was.dump() + " -> " + now.dump();
}

}  // namespace

TEST_CASE("Three outputs built together lay out as the snapshot holds", "[layout][snapshot]")
{
    const json now = snapshot(outputs(), outputs());
    const auto file = snapshot_file();
    if (update_snapshot()) {
        std::ofstream out(file, std::ios::binary);
        write_json(out, now);
        out << '\n';
        out.close();
        REQUIRE(out);
    }
    const json was = seventhslide::test::load_json(file);
    INFO("Rerun with SEVENTHSLIDE_UPDATE_LAYOUT_SNAPSHOT=1 to write "
         << file.string() << " again, for a change meant to alter layout; review its diff.");
    CHECK(first_difference(was, now, "") == std::string{});

    // Slide breaks naming an output that is not built, or one that shows no
    // passage, leave an output making its own.
    auto songs = outputs();
    seventhslide::test::set_look(songs[2], {{"slide_breaks_from", "out-gone"}});
    auto passage = outputs();
    seventhslide::test::set_look(passage[1], {{"slide_breaks_from", "out-lower"}});
    CHECK(first_difference(was, snapshot(songs, passage), "") == std::string{});
}
