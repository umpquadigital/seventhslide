#include "seventhslide/model/transition.hpp"

#include "seventhslide/json/read.hpp"
#include "seventhslide/util/enum_names.hpp"

#include <algorithm>

namespace seventhslide::model {
namespace {

constexpr util::Named<TransitionType> k_type_names[] = {
    {TransitionType::Cut, "cut"},
    {TransitionType::Fade, "fade"},
    {TransitionType::FadeThroughBlack, "fade_through_black"},
    {TransitionType::Push, "push"},
    {TransitionType::Wipe, "wipe"},
    {TransitionType::Split, "split"},
    {TransitionType::Zoom, "zoom"},
    {TransitionType::Cover, "cover"},
    {TransitionType::Reveal, "reveal"},
};

constexpr util::Named<TransitionDirection> k_direction_names[] = {
    {TransitionDirection::Right, "right"},
    {TransitionDirection::Left, "left"},
    {TransitionDirection::Up, "up"},
    {TransitionDirection::Down, "down"},
};

constexpr util::Named<TransitionEasing> k_easing_names[] = {
    {TransitionEasing::EaseInOut, "ease_in_out"},
    {TransitionEasing::Linear, "linear"},
};

}  // namespace

Transition transition_from_fade(bool enable, int duration_ms) noexcept
{
    Transition spec;
    spec.duration_ms = std::max(0, duration_ms);
    spec.type = enable && spec.duration_ms > 0 ? TransitionType::Fade : TransitionType::Cut;
    return spec;
}

std::string_view to_string(TransitionType type) noexcept
{
    return util::name_of(k_type_names, type);
}

TransitionType transition_type_from_string(std::string_view s) noexcept
{
    return util::value_of(k_type_names, s);
}

std::string_view to_string(TransitionDirection direction) noexcept
{
    return util::name_of(k_direction_names, direction);
}

TransitionDirection transition_direction_from_string(std::string_view s) noexcept
{
    return util::value_of(k_direction_names, s);
}

std::string_view to_string(TransitionEasing easing) noexcept
{
    return util::name_of(k_easing_names, easing);
}

TransitionEasing transition_easing_from_string(std::string_view s) noexcept
{
    return util::value_of(k_easing_names, s);
}

TransitionBlend blend_at(TransitionType type, double progress) noexcept
{
    const double p = std::clamp(progress, 0.0, 1.0);
    if (type == TransitionType::FadeThroughBlack) {
        return {std::max(0.0, 1.0 - 2.0 * p), std::max(0.0, 2.0 * p - 1.0)};
    }
    if (transition_moves(type) && type != TransitionType::Zoom) {
        // Both stay whole; where each is, is the motion's (render's).
        return {1.0, 1.0};
    }
    return {1.0 - p, p};
}

TransitionBlend still_blend_at(TransitionType type, double progress) noexcept
{
    return blend_at(transition_moves(type) ? TransitionType::Fade : type, progress);
}

double eased(TransitionEasing easing, double linear_t) noexcept
{
    const double t = std::clamp(linear_t, 0.0, 1.0);
    if (easing == TransitionEasing::Linear) {
        return t;
    }
    // In-out quadratic, as QEasingCurve::InOutQuad.
    return t < 0.5 ? 2.0 * t * t : 1.0 - 2.0 * (1.0 - t) * (1.0 - t);
}

void to_json(nlohmann::json& j, const Transition& spec)
{
    j = nlohmann::json{
        {"type", std::string(to_string(spec.type))},
        {"duration_ms", spec.duration_ms},
    };
    if (spec.easing != TransitionEasing::EaseInOut) {
        j["easing"] = std::string(to_string(spec.easing));
    }
    if (spec.direction != TransitionDirection::Right) {
        j["direction"] = std::string(to_string(spec.direction));
    }
}

void from_json(const nlohmann::json& j, Transition& spec)
{
    spec = {};
    if (!j.is_object()) {
        return;
    }
    spec.type = transition_type_from_string(seventhslide::json::str_or(j, "type"));
    spec.duration_ms = std::max(0, seventhslide::json::int_or(j, "duration_ms", k_default_transition_ms));
    spec.easing = transition_easing_from_string(seventhslide::json::str_or(j, "easing"));
    spec.direction = transition_direction_from_string(seventhslide::json::str_or(j, "direction"));
}

std::optional<Transition> optional_transition_from_json(const nlohmann::json& j)
{
    if (j.is_null() || !j.is_object() || j.empty()) {
        return std::nullopt;
    }
    Transition spec;
    from_json(j, spec);
    return spec;
}

void optional_transition_to_json(nlohmann::json& parent,
                                 const char* key,
                                 const std::optional<Transition>& spec)
{
    if (!spec) {
        return;
    }
    parent[key] = *spec;
}

} // namespace seventhslide::model
