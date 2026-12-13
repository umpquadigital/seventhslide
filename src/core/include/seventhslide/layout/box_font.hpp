#pragma once

// The font a line of a text box is measured and painted in. Layout fits the
// rows with it and paint draws them with it, so both take it from here: rows
// measured in one font and drawn in another wrap differently.
//
// Seam: plain C++20.

#include "seventhslide/canvas/box.hpp"
#include "seventhslide/layout/text_measurer.hpp"

#include <algorithm>

namespace seventhslide::layout {

/// A line in ``type`` over ``box`` (``canvas::painted_type``): its family,
/// size (1 pixel at least), weight and slant, with the box's line height,
/// letter spacing and case.
[[nodiscard]] inline FontStyle make_font_style(const canvas::TextBox& box,
                                               const canvas::LineType& type = {})
{
    const auto painted = canvas::painted_type(box, type);
    return FontStyle{
        .family = painted.family,
        .size_px = static_cast<double>(std::max(1, painted.size)),
        .bold = painted.bold,
        .italic = painted.italic,
        .line_height = box.line_height,
        .letter_spacing = box.letter_spacing,
        .text_case = box.text_case,
    };
}

}  // namespace seventhslide::layout
