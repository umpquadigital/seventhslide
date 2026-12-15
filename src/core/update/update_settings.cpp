#include "seventhslide/update/update_settings.hpp"

#include <nlohmann/json.hpp>

#include <string>

namespace seventhslide::update {

nlohmann::json UpdateSettings::to_json() const
{
    nlohmann::json out{{"automatic", automatic}, {"hours", hours ? hours->to_json() : nlohmann::json(nullptr)}};
    if (channel) {
        out["channel"] = std::string(channel_name(*channel));
    }
    return out;
}

std::optional<UpdateSettings> UpdateSettings::from_json(const nlohmann::json& j)
{
    if (!j.is_object()) {
        return std::nullopt;
    }
    const auto automatic = j.find("automatic");
    const auto hours = j.find("hours");
    if (automatic == j.end() || !automatic->is_boolean() || hours == j.end()) {
        return std::nullopt;
    }
    UpdateSettings out{automatic->get<bool>(), UpdateHours::from_json(*hours)};
    if (!out.hours && !hours->is_null()) {
        return std::nullopt;
    }
    if (const auto channel = j.find("channel"); channel != j.end()) {
        out.channel = channel->is_string() ? parse_channel(channel->get_ref<const std::string&>()) : std::nullopt;
        if (!out.channel) {
            return std::nullopt;
        }
    }
    return out;
}

}  // namespace seventhslide::update
