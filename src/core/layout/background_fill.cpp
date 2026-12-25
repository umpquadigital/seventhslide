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

std::optional<BackgroundFill> background_fill_from_style(const nlohmann::json& style)
{
    if (!style.is_object()) {
        return std::nullopt;
    }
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

BackgroundFade background_fade_from_style(const nlohmann::json& style)
{
    BackgroundFade fade;
    fade.enabled = json::bool_or(style, "bg_enable_fade", fade.enabled);
    fade.duration_ms = json::style_int(style, "bg_fade_duration", fade.duration_ms);
    return fade;
}

}  // namespace seventhslide::layout
