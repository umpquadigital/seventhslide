#include "seventhslide/devsupport/scene_dump.hpp"

#include "seventhslide/scene/scene_builder.hpp"

#include <algorithm>
#include <cstddef>
#include <string>

namespace seventhslide::devsupport {

namespace {

nlohmann::json serialize_slide_group(const layout::SlideGroup& g)
{
    return nlohmann::json{
        {"indices", g.indices},
        {"active_count", g.active_count},
        {"is_title", g.is_title},
    };
}

}  // namespace

nlohmann::json serialize_output_layout(
    const build::LayoutResult& result,
    const std::vector<bool>& overlay_nonempty,
    const std::vector<bool>& bg_override_present,
    int total_lines)
{
    const int n_slides = static_cast<int>(result.groups.size());

    // Shorter outputs map their missing lines onto the last slide.
    std::vector<int> line_to_slide = result.line_to_slide;
    line_to_slide.resize(static_cast<std::size_t>(total_lines), std::max(0, n_slides - 1));

    std::vector<bool> overlays = overlay_nonempty;
    std::vector<bool> bgs = bg_override_present;
    overlays.resize(static_cast<std::size_t>(std::max(n_slides, 1)), false);
    bgs.resize(static_cast<std::size_t>(std::max(n_slides, 1)), false);

    std::vector<std::string> all_lines;
    std::vector<std::string> line_labels;
    std::vector<int> verse_indices;
    all_lines.reserve(result.lines.size());
    line_labels.reserve(result.lines.size());
    verse_indices.reserve(result.lines.size());
    for (const auto& ln : result.lines) {
        all_lines.push_back(ln.text);
        line_labels.push_back(ln.label);
        verse_indices.push_back(ln.verse_index);
    }

    nlohmann::json groups = nlohmann::json::array();
    for (const auto& g : result.groups) {
        groups.push_back(serialize_slide_group(g));
    }

    return nlohmann::json{
        {"line_to_slide", line_to_slide},
        {"verse_codes", result.verse_codes},
        {"verse_indices", verse_indices},
        {"overlay_nonempty", overlays},
        {"bg_override_present", bgs},
        {"all_lines", all_lines},
        {"line_labels", line_labels},
        {"groups", groups},
    };
}

std::vector<bool> overlay_nonempty_flags(const build::OutputRuntime& rt,
                                         const std::map<std::string, std::string>& values)
{
    const int n = std::max(rt.slide_count(), 1);
    std::vector<bool> flags(static_cast<std::size_t>(n), false);
    for (int i = 0; i < n; ++i) {
        const auto frame = scene::build_scene_frame({
            .runtime = rt,
            .mode = scene::SceneMode::Song,
            .slide_index = i,
            .extras = {.values = values},
        });
        flags[static_cast<std::size_t>(i)] = !frame.overlay.empty();
    }
    return flags;
}

std::vector<bool> bg_override_present_flags(const build::OutputRuntime& rt)
{
    const int n = std::max(rt.slide_count(), 1);
    std::vector<bool> flags(static_cast<std::size_t>(n), false);
    for (std::size_t i = 0; i < rt.slide_bg_overrides.size() && static_cast<int>(i) < n; ++i) {
        flags[i] = rt.slide_bg_overrides[i].has_value();
    }
    return flags;
}

}  // namespace seventhslide::devsupport
