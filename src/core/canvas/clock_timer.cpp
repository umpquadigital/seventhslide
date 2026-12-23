#include "seventhslide/canvas/clock_timer.hpp"

#include "seventhslide/json/read.hpp"
#include "seventhslide/util/enum_names.hpp"

#include <nlohmann/json.hpp>

namespace seventhslide::canvas {
namespace {

using util::Named;

constexpr Named<ClockFollows> k_clock_follows[] = {
    {ClockFollows::ServiceStart, "service_start"},
    {ClockFollows::Service, "service"},
    {ClockFollows::Library, "library"},
};

constexpr Named<ClockEnd> k_clock_ends[] = {
    {ClockEnd::Stop, "stop"},
    {ClockEnd::KeepCounting, "keep_counting"},
    {ClockEnd::Hide, "hide"},
};

}  // namespace

std::string_view to_string(ClockFollows follows) noexcept
{
    return util::name_of(k_clock_follows, follows);
}

ClockFollows clock_follows_from_string(std::string_view name) noexcept
{
    return util::value_of(k_clock_follows, name);
}

std::string_view to_string(ClockEnd end) noexcept
{
    return util::name_of(k_clock_ends, end);
}

ClockEnd clock_end_from_string(std::string_view name) noexcept
{
    return util::value_of(k_clock_ends, name);
}

void to_json(nlohmann::json& j, const ClockTimer& v)
{
    static const ClockTimer plain;
    j = nlohmann::json::object();
    if (v.follows != plain.follows) {
        j["follows"] = std::string(to_string(v.follows));
    }
    if (!v.name.empty()) {
        j["name"] = v.name;
    }
    if (v.at_end != plain.at_end) {
        j["at_end"] = std::string(to_string(v.at_end));
    }
    if (v.over_color != plain.over_color) {
        j["over_color"] = v.over_color;
    }
}

void from_json(const nlohmann::json& j, ClockTimer& v)
{
    v = {};
    v.follows = clock_follows_from_string(json::str_or(j, "follows", ""));
    v.name = json::str_or(j, "name", "");
    v.at_end = clock_end_from_string(json::str_or(j, "at_end", ""));
    v.over_color = json::str_or(j, "over_color", k_clock_over_color);
}

}  // namespace seventhslide::canvas
