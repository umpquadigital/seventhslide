#pragma once

// Where the words of a box that scrolls are at a given time.

#include "seventhslide/layout/overlays.hpp"

#include <optional>
#include <vector>

namespace seventhslide::layout {

/**
 * Where each copy of ``laid`` (``box``'s words, ``lay_out_overlay``) that is in
 * the box begins ``at_ms`` after they set off: pixels from the box's left edge
 * to the first row's, or from its top. With no time, where they stand in a
 * picture that does not move: in the box, as ``ScrollStart::Inside`` has it.
 */
[[nodiscard]] std::vector<double> scroll_offsets(const OverlayBox& box, const OverlayLayout& laid,
                                                 std::optional<double> at_ms);

/// Whether they have gone through and do not come again, or there are none.
[[nodiscard]] bool scroll_over(const OverlayBox& box, const OverlayLayout& laid, double at_ms);

}  // namespace seventhslide::layout
