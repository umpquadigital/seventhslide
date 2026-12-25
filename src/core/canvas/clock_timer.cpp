#include "seventhslide/canvas/clock_timer.hpp"

#include "seventhslide/json/read.hpp"

#include <nlohmann/json.hpp>

namespace seventhslide::canvas {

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
    v.follows = from_string<ClockFollows>(json::str_or(j, "follows", ""));
    v.name = json::str_or(j, "name", "");
    v.at_end = from_string<ClockEnd>(json::str_or(j, "at_end", ""));
    v.over_color = json::str_or(j, "over_color", k_clock_over_color);
}

}  // namespace seventhslide::canvas
