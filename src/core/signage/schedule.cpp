#include "seventhslide/signage/schedule.hpp"

#include "seventhslide/model/content.hpp"

#include <chrono>

namespace seventhslide::signage {
namespace {

/// The number ``text`` spells in digits alone; none for anything else.
[[nodiscard]] std::optional<int> digits(std::string_view text)
{
    int out = 0;
    for (const char c : text) {
        if (c < '0' || c > '9') {
            return std::nullopt;
        }
        out = out * 10 + (c - '0');
    }
    return out;
}

/// "8 seconds", "1 second".
[[nodiscard]] std::string seconds(std::int64_t ms)
{
    const auto s = ms / 1000;
    return std::to_string(s) + (s == 1 ? " second" : " seconds");
}

}  // namespace

std::optional<Pace> pace_of(std::string_view item_type)
{
    switch (model::content_kind_from_string(item_type)) {
    case model::ContentKind::Song:
    case model::ContentKind::Bible:
    case model::ContentKind::Freeform:
    case model::ContentKind::ImageFolder:
        return Pace::Steps;
    case model::ContentKind::Image:
    case model::ContentKind::Web:
    case model::ContentKind::Live:
        return Pace::Hold;
    case model::ContentKind::Video:
    case model::ContentKind::Audio:
        return Pace::Media;
    default:
        return std::nullopt;
    }
}

std::int64_t default_speed_ms(std::string_view item_type)
{
    switch (pace_of(item_type).value_or(Pace::Media)) {
    case Pace::Steps:
        return 8000;
    case Pace::Hold:
        return 10000;
    case Pace::Media:
        return 0;
    }
    return 0;
}

std::string speed_refusal(std::string_view item_type, std::int64_t speed_ms)
{
    const auto pace = pace_of(item_type);
    if (!pace) {
        return "A divider is not an entry of a schedule.";
    }
    if (speed_ms > k_max_speed_ms) {
        return "A speed is at most 24 hours.";
    }
    if (speed_ms == 0 && *pace != Pace::Steps) {
        return {};
    }
    if (speed_ms < k_min_speed_ms) {
        return *pace == Pace::Steps ? "Each step shows for " + seconds(k_min_speed_ms) + " or more."
                                    : "A time is " + seconds(k_min_speed_ms) + " or more.";
    }
    if (speed_ms % 1000 != 0) {
        return "A speed is a whole number of seconds.";
    }
    return {};
}

bool is_local_time(std::string_view text)
{
    // yyyy-MM-ddTHH:mm:ss
    if (text.size() != 19 || text[4] != '-' || text[7] != '-' || text[10] != 'T'
        || text[13] != ':' || text[16] != ':') {
        return false;
    }
    const auto year = digits(text.substr(0, 4));
    const auto month = digits(text.substr(5, 2));
    const auto day = digits(text.substr(8, 2));
    const auto hour = digits(text.substr(11, 2));
    const auto minute = digits(text.substr(14, 2));
    const auto second = digits(text.substr(17, 2));
    if (!year || !month || !day || !hour || !minute || !second) {
        return false;
    }
    const std::chrono::year_month_day date{std::chrono::year{*year},
                                           std::chrono::month{static_cast<unsigned>(*month)},
                                           std::chrono::day{static_cast<unsigned>(*day)}};
    return date.ok() && *hour < 24 && *minute < 60 && *second < 60;
}

std::string times_refusal(std::string_view starts_at, std::string_view ends_at)
{
    if (!starts_at.empty() && !is_local_time(starts_at)) {
        return "The start is not a date and time.";
    }
    if (!ends_at.empty() && !is_local_time(ends_at)) {
        return "The end is not a date and time.";
    }
    // Both local times of one zone, in one fixed layout: their text sorts as
    // they do.
    if (!starts_at.empty() && !ends_at.empty() && ends_at <= starts_at) {
        return "The end must be after the start.";
    }
    return {};
}

bool holds_forever(std::string_view item_type, std::int64_t speed_ms, bool has_end)
{
    return pace_of(item_type) == Pace::Hold && speed_ms == 0 && !has_end;
}

nlohmann::json play_data(const model::SignageEntry& entry)
{
    auto data = content_data(entry.data);
    if (pace_of(entry.item_type) == Pace::Media) {
        data["autoplay"] = true;
        data["loop"] = entry.speed_ms > 0;
    }
    return data;
}

nlohmann::json content_data(nlohmann::json data)
{
    if (!data.is_object()) {
        return nlohmann::json::object();
    }
    data.erase("autoplay");
    data.erase("loop");
    return data;
}

}  // namespace seventhslide::signage
