#pragma once

// Layout dump: an output's layout as structured JSON, which the tests compare
// against the oracle fixtures. Not part of the app.

#include "seventhslide/build/slide_builder.hpp"
#include "seventhslide/build/song_layout.hpp"

#include <nlohmann/json.hpp>

#include <map>
#include <string>
#include <vector>

namespace seventhslide::devsupport {

/// One output's layout dump record. ``overlay_nonempty`` and
/// ``bg_override_present`` are the flags below; ``line_to_slide`` has
/// ``total_lines`` entries, as another output may have more lines.
[[nodiscard]] nlohmann::json serialize_output_layout(
    const build::LayoutResult& result,
    const std::vector<bool>& overlay_nonempty,
    const std::vector<bool>& bg_override_present,
    int total_lines);

/// Per-slide flags for a song's dump: which slides show title text, and which
/// have a background of their own. ``values`` are the song's
/// (``layout::song_template_vars``).
[[nodiscard]] std::vector<bool> overlay_nonempty_flags(
    const build::OutputRuntime& rt, const std::map<std::string, std::string>& values);
[[nodiscard]] std::vector<bool> bg_override_present_flags(const build::OutputRuntime& rt);

}  // namespace seventhslide::devsupport
