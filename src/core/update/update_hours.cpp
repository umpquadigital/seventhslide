#include "seventhslide/update/update_hours.hpp"

#include <nlohmann/json.hpp>

#include <cctype>

namespace seventhslide::update {

bool UpdateHours::contain(int minute) const noexcept
{
    return from < to ? minute >= from && minute < to : minute >= from || minute < to;
}

nlohmann::json UpdateHours::to_json() const
{
    return {{"from", clock_text(from)}, {"to", clock_text(to)}};
}

std::optional<UpdateHours> UpdateHours::from_json(const nlohmann::json& j)
{
    if (!j.is_object()) {
        return std::nullopt;
    }
    const auto minute = [&j](const char* key) -> std::optional<int> {
        const auto it = j.find(key);
        return it != j.end() && it->is_string() ? clock_minute(it->get_ref<const std::string&>()) : std::nullopt;
    };
    const auto from = minute("from");
    const auto to = minute("to");
    if (!from || !to || *from == *to) {
        return std::nullopt;
    }
    return UpdateHours{*from, *to};
}

std::string clock_text(int minute)
{
    const auto two = [](int n) { return (n < 10 ? "0" : "") + std::to_string(n); };
    return two(minute / 60) + ":" + two(minute % 60);
}

std::optional<int> clock_minute(std::string_view text)
{
    const auto digit = [&text](std::size_t at) { return text[at] - '0'; };
    if (text.size() != 5 || text[2] != ':') {
        return std::nullopt;
    }
    for (const std::size_t at : {0U, 1U, 3U, 4U}) {
        if (std::isdigit(static_cast<unsigned char>(text[at])) == 0) {
            return std::nullopt;
        }
    }
    const int hour = digit(0) * 10 + digit(1);
    const int minute = digit(3) * 10 + digit(4);
    if (hour > 23 || minute > 59) {
        return std::nullopt;
    }
    return hour * 60 + minute;
}

}  // namespace seventhslide::update
