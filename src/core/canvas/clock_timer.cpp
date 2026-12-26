#include "seventhslide/canvas/clock_timer.hpp"

#include "seventhslide/json/read.hpp"
#include "seventhslide/json/write.hpp"

#include <nlohmann/json.hpp>

namespace seventhslide::canvas {

void to_json(nlohmann::json& j, const ClockTimer& v)
{
    static const ClockTimer plain;
    j = nlohmann::json::object();
    json::put_unless(j, "follows", v.follows, plain.follows);
    json::put_unless(j, "name", v.name, plain.name);
    json::put_unless(j, "at_end", v.at_end, plain.at_end);
    json::put_unless(j, "over_color", v.over_color, plain.over_color);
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
