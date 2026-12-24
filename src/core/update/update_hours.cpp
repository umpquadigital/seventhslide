#include "seventhslide/update/update_hours.hpp"

#include "seventhslide/json/read.hpp"
#include "seventhslide/util/strings.hpp"

#include <nlohmann/json.hpp>

#include <string_view>

namespace seventhslide::update {
namespace {

/// The minute after midnight ``HH:MM`` is; none for what is not one.
[[nodiscard]] std::optional<int> clock_minute(std::string_view text)
{
    const auto digit = [&text](std::size_t at) { return text[at] - '0'; };
    if (text.size() != 5 || text[2] != ':') {
        return std::nullopt;
    }
    for (const std::size_t at : {0U, 1U, 3U, 4U}) {
        if (!util::is_digit(text[at])) {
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

}  // namespace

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
    const auto from = clock_minute(json::str_or(j, "from"));
    const auto to = clock_minute(json::str_or(j, "to"));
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

}  // namespace seventhslide::update
