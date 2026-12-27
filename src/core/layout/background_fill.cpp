#include "seventhslide/layout/background_fill.hpp"

#include "seventhslide/json/read.hpp"
#include "seventhslide/util/enum_names.hpp"

#include <algorithm>
#include <iterator>

namespace seventhslide::layout {

namespace {

constexpr util::Named<BackgroundType> k_background_types[] = {
    {BackgroundType::Transparent, "transparent"},
    {BackgroundType::Color, "color"},
    {BackgroundType::Image, "image"},
    {BackgroundType::Video, "video"},
};
static_assert(std::size(k_background_types) == static_cast<std::size_t>(BackgroundType::Video) + 1);

}  // namespace

std::string_view to_string(BackgroundType type) noexcept
{
    return util::name_of(k_background_types, type);
}

BackgroundFill background_fill_from_style(const nlohmann::json& style)
{
    using seventhslide::json::str_or;
    BackgroundFill fill;
    // A style that does not name a type lets the stack underneath show through.
    fill.type = util::value_of(k_background_types, str_or(style, "background_type"));
    fill.color = str_or(style, "background_color", fill.color);
    // An empty color string is a real value for a video poster (no plate).
    // A color fill has to paint something; the painters already treat a
    // missing hex as black, so store the black they will paint.
    if (fill.type == BackgroundType::Color && fill.color.empty()) {
        fill.color = k_default_fill_color;
    }
    if (fill.type == BackgroundType::Image) {
        fill.image = str_or(style, "background_image", "");
    }
    if (fill.type == BackgroundType::Video) {
        fill.video = str_or(style, "background_video", "");
        fill.video_loop_fade_ms =
            std::max(0, json::style_int(style, "background_video_loop_fade", 0));
    }
    return fill;
}

model::Transition background_transition_from_style(const nlohmann::json& style)
{
    return model::transition_from_fade(
        json::bool_or(style, "bg_enable_fade", false),
        json::style_int(style, "bg_fade_duration", model::k_default_transition_ms));
}

}  // namespace seventhslide::layout
