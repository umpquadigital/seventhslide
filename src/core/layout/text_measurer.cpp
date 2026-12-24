#include "seventhslide/layout/text_measurer.hpp"

#include "seventhslide/util/strings.hpp"

#include <algorithm>

namespace seventhslide::layout {

double approx_text_width(std::string_view text, const FontStyle& style) noexcept
{
    if (text.empty()) {
        return 0.0;
    }
    const double size = style.size_px > 0.0 ? style.size_px : 1.0;
    const auto n = static_cast<double>(util::utf8_length(text));
    return n * size * 0.5
        + std::max(0.0, n - 1.0) * clamp_letter_spacing_px(style.letter_spacing);
}

}  // namespace seventhslide::layout
