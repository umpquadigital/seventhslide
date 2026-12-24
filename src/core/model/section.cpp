#include "seventhslide/model/section.hpp"

#include "seventhslide/json/read.hpp"

#include <algorithm>

namespace seventhslide::model {

Section section_of(const ServiceItem& item)
{
    Section s;
    if (item.item_type != k_item_type_divider || !item.data.is_object()) {
        return s;
    }
    s.advance_ms = std::clamp(json::int_or(item.data, "advance_ms", k_section_advance_ms),
                              k_section_advance_min_ms, k_section_advance_max_ms);
    s.loop = json::bool_or(item.data, "loop", false);
    s.play_next = json::bool_or(item.data, "play_next", false);
    return s;
}

void set_section(nlohmann::json& data, const Section& section)
{
    if (!data.is_object()) {
        data = nlohmann::json::object();
    }
    const auto keep = [&data](const char* key, auto value, auto fallback) {
        if (value == fallback) {
            data.erase(key);
        } else {
            data[key] = value;
        }
    };
    keep("advance_ms",
         std::clamp(section.advance_ms, k_section_advance_min_ms, k_section_advance_max_ms),
         k_section_advance_ms);
    keep("loop", section.loop, false);
    keep("play_next", section.play_next, false);
}

}  // namespace seventhslide::model
