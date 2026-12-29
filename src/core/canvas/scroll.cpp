#include "seventhslide/canvas/scroll.hpp"

#include "seventhslide/json/read.hpp"
#include "seventhslide/json/write.hpp"

#include <nlohmann/json.hpp>

namespace seventhslide::canvas {

void to_json(nlohmann::json& j, const Scroll& v)
{
    static const Scroll plain;
    j = nlohmann::json::object();
    json::put_unless(j, "on", v.on, plain.on);
    json::put_unless(j, "direction", v.direction, plain.direction);
    json::put_unless(j, "start", v.start, plain.start);
    json::put_unless(j, "speed", v.speed, plain.speed);
    json::put_unless(j, "repeat", v.repeat, plain.repeat);
    json::put_unless(j, "distance", v.distance, plain.distance);
    json::put_unless(j, "separator", v.separator, plain.separator);
}

void from_json(const nlohmann::json& j, Scroll& v)
{
    v = Scroll();
    v.on = json::bool_or(j, "on", v.on);
    v.direction = from_string<ScrollDirection>(json::str_or(j, "direction", ""));
    v.start = from_string<ScrollStart>(json::str_or(j, "start", ""));
    v.speed = k_scroll_speed_range.clamp(json::num_or(j, "speed", v.speed));
    v.repeat = json::bool_or(j, "repeat", v.repeat);
    v.distance = k_scroll_distance_range.clamp(json::num_or(j, "distance", v.distance));
    v.separator = json::str_or(j, "separator", v.separator);
}

}  // namespace seventhslide::canvas
