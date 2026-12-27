#pragma once

// What the slide, scene and session tests share: the outputs the oracle
// files describe, the names of a list of outputs, what a build starts from,
// the text a frame paints for one element, a measurer that counts characters,
// the slides and lines a golden fixture lists, the designer's sample song, and
// a song item pinned to a stack. The fixtures themselves are
// fixture_files.hpp's.

#include "fixture_files.hpp"
#include "flat_style.hpp"

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/build/slide_builder.hpp>
#include <seventhslide/build/song_layout.hpp>
#include <seventhslide/layout/overlays.hpp>
#include <seventhslide/layout/text_measurer.hpp>
#include <seventhslide/model/content.hpp>
#include <seventhslide/model/output_config.hpp>
#include <seventhslide/model/rich_text.hpp>
#include <seventhslide/scene/chrome_text.hpp>
#include <seventhslide/scene/scene_builder.hpp>
#include <seventhslide/scene/scene_frame.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::test {

/// The song the theme designer draws a text theme with, chords and all.
inline constexpr const char* k_sample_song_lyrics =
    "---[Verse:1]---\n"
    "[G]Soon the heavens will [C]open [G]wide,\n"
    "Christ will [D]come to claim His [G]bride.\n"
    "All the [C]universe will [G]sing,\n"
    "Halle[Em]lujah! [D]Christ is [G]King!\n"
    "We have this hope, this faith and God's great love.\n"
    "We are united in Christ.\n";

/// The output one of the oracle files describes: its name, canvas and look.
[[nodiscard]] inline model::OutputConfig oc_from_oracle(const nlohmann::json& o)
{
    model::OutputConfig oc{.name = o.at("name").get<std::string>(),
                           .canvas_width = o.at("canvas").at("width").get<int>(),
                           .canvas_height = o.at("canvas").at("height").get<int>()};
    install_flat_style(oc, o.at("resolved_style"));
    return oc;
}

/// The names of ``outputs``, in order.
[[nodiscard]] inline std::vector<std::string> output_names(
    const std::vector<model::OutputConfig>& outputs)
{
    std::vector<std::string> names;
    for (const auto& oc : outputs) {
        names.push_back(oc.name);
    }
    return names;
}

/// What a build of ``kind`` for ``outputs`` starts from, its content still
/// to fill in.
[[nodiscard]] inline build::SlideBuildInput input_for(model::ContentKind kind,
                                                      std::vector<model::OutputConfig> outputs = {})
{
    return {.selection = {.kind = kind}, .outputs = std::move(outputs)};
}

/// ``input_for`` a song of ``lyrics`` played in ``order``.
[[nodiscard]] inline build::SlideBuildInput song_input(std::string lyrics, std::string order,
                                                       std::vector<model::OutputConfig> outputs = {})
{
    auto in = input_for(model::ContentKind::Song, std::move(outputs));
    in.song.lyrics = std::move(lyrics);
    in.song.verse_order = std::move(order);
    return in;
}

/// ``input_for`` the passage ``verses`` of ``chapter``.
[[nodiscard]] inline build::SlideBuildInput bible_input(int chapter,
                                                        std::vector<model::PassageVerse> verses,
                                                        std::vector<model::OutputConfig> outputs)
{
    auto in = input_for(model::ContentKind::Bible, std::move(outputs));
    in.bible.chapter = chapter;
    in.bible.verses = std::move(verses);
    return in;
}

/// ``frame``'s object with ``id``, or null.
[[nodiscard]] inline const scene::SceneObject* object(const scene::SceneFrame& frame,
                                                      std::string_view id)
{
    const auto it = std::ranges::find(frame.objects, id, &scene::SceneObject::id);
    return it != frame.objects.end() ? &*it : nullptr;
}

/// Painted text of one theme element on a frame. Copyright, reference, indicator
/// and the clocks are canvas objects, each with its theme element's id
/// (``te_copyright``, ``te_bible_ref``, ``te_indicator``, ...).
[[nodiscard]] inline std::string element_text(const scene::SceneFrame& frame, std::string_view id)
{
    const auto* so = object(frame, id);
    return so != nullptr && so->text ? model::plain_text_lines(so->text->lines) : std::string();
}

/// The first line of ``id``'s text on ``frame``, empty when it has none.
[[nodiscard]] inline model::RichLine first_line_on(const scene::SceneFrame& frame,
                                                   std::string_view id)
{
    const auto* so = object(frame, id);
    return so != nullptr && so->text && !so->text->lines.empty() ? so->text->lines[0]
                                                                 : model::RichLine{};
}

/// ``rt``'s whole play order as a song's indicator shows it on ``slide``.
[[nodiscard]] inline std::vector<scene::IndicatorItem> order_indicator(
    const build::OutputRuntime& rt, int slide)
{
    const auto at = scene::section_at_line({.codes = rt.verse_codes,
                                            .line_section = rt.verse_indices,
                                            .line_to_slide = rt.line_to_slide},
                                           -1, slide);
    return scene::build_indicator_items(rt.verse_codes, at.current);
}

/// What a frame showing ``song`` is told of it.
[[nodiscard]] inline scene::SceneExtras song_extras(const model::Song& song,
                                                    std::string_view ccli_licence = {})
{
    scene::SceneExtras extras;
    extras.values = layout::song_template_vars(song, ccli_licence);
    return extras;
}

/// A measurer whose width is the number of bytes: layout rules checked
/// without fonts.
class LenTextMeasurer final : public layout::ITextMeasurer {
public:
    [[nodiscard]] double measure_width(std::string_view text, const layout::FontStyle&) override
    {
        return static_cast<double>(text.size());
    }
};

/// ``groups`` are the slide groups ``expected`` (a golden fixture) lists.
template <typename Groups>
void require_slide_groups(const nlohmann::json& expected, const Groups& groups)
{
    REQUIRE(groups.size() == expected.size());
    for (std::size_t i = 0; i < groups.size(); ++i) {
        REQUIRE(groups[i].indices == expected[i].at("indices").get<std::vector<int>>());
        REQUIRE(groups[i].active_count == expected[i].at("active_count").get<int>());
        REQUIRE(groups[i].is_title == expected[i].value("is_title", false));
    }
}

/// ``lines`` read as ``expected`` (a golden fixture) lists them: each line's
/// text, its section's label and that section's place in the play order.
inline void require_song_lines(const nlohmann::json& expected, const std::vector<build::LayoutLine>& lines)
{
    std::vector<std::string> texts;
    std::vector<std::string> labels;
    std::vector<int> verse_indices;
    for (const auto& line : lines) {
        texts.push_back(line.text);
        labels.push_back(line.label);
        verse_indices.push_back(line.verse_index);
    }
    REQUIRE(texts == expected.at("all_lines").get<std::vector<std::string>>());
    REQUIRE(labels == expected.at("line_labels").get<std::vector<std::string>>());
    REQUIRE(verse_indices == expected.at("verse_indices").get<std::vector<int>>());
}

/// A two-verse song item ``title`` that plays on stack ``stack``.
[[nodiscard]] inline model::ServiceItem song_item_on_stack(std::int64_t id, const std::string& title,
                                                           const std::string& stack)
{
    return {.item_id = id,
            .item_type = "song",
            .data = {{"title", title},
                     {"lyrics", "[V1]\nOne\n\n[V2]\nTwo"},
                     {"verse_order", "v1 v2"},
                     {"stack_id", stack}}};
}

}  // namespace seventhslide::test
