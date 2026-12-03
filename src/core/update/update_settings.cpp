#include "seventhslide/update/update_settings.hpp"

#include <nlohmann/json.hpp>

namespace seventhslide::update {

nlohmann::json UpdateSettings::to_json() const
{
    return {{"automatic", automatic}, {"hours", hours ? hours->to_json() : nlohmann::json(nullptr)}};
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
    return out;
}

}  // namespace seventhslide::update
