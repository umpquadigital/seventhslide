#include <seventhslide/model/audio_fades.hpp>

#include "seventhslide/json/read.hpp"
#include "seventhslide/model/theme_keys.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace seventhslide::model {

namespace {

/// The fields that are a time, each with its key.
constexpr std::array<std::pair<const char*, int AudioFades::*>, 3> k_fields{{
    {"fade_in_ms", &AudioFades::fade_in_ms},
    {"fade_out_ms", &AudioFades::fade_out_ms},
    {"overlap_ms", &AudioFades::overlap_ms},
}};
constexpr const char* k_on_play_pause = "on_play_pause";

[[nodiscard]] int clamp_ms(int ms) noexcept
{
    return std::clamp(ms, 0, k_audio_fade_max_ms);
}

} // namespace

nlohmann::json AudioFades::to_json() const
{
    return {{"fade_in_ms", clamp_ms(fade_in_ms)},
            {"fade_out_ms", clamp_ms(fade_out_ms)},
            {"overlap_ms", clamp_ms(overlap_ms)},
            {k_on_play_pause, on_play_pause}};
}

AudioFades AudioFades::from_json(const nlohmann::json& j)
{
    return override_audio_fades({}, j);
}

nlohmann::json set_audio_fades(const nlohmann::json& j)
{
    nlohmann::json out = nlohmann::json::object();
    for (const auto& [key, field] : k_fields) {
        if (const auto* v = json::find(j, key); v != nullptr && v->is_number()) {
            out[key] = clamp_ms(json::int_or(j, key, 0));
        }
    }
    if (const auto* v = json::find(j, k_on_play_pause); v != nullptr && v->is_boolean()) {
        out[k_on_play_pause] = v->get<bool>();
    }
    return out;
}

nlohmann::json set_service_audio_fades(const nlohmann::json& j)
{
    nlohmann::json out = nlohmann::json::object();
    if (!j.is_object()) {
        return out;
    }
    for (auto it = j.begin(); it != j.end(); ++it) {
        if (it.key().empty()) {
            continue;
        }
        if (auto fields = set_audio_fades(it.value()); !fields.empty()) {
            out[it.key()] = std::move(fields);
        }
    }
    return out;
}

nlohmann::json service_audio_fades_on(const nlohmann::json& j, std::string_view output_id)
{
    const auto* own = output_id.empty() ? nullptr : json::member(j, output_id);
    return own != nullptr ? set_audio_fades(*own) : nlohmann::json::object();
}

nlohmann::json rekey_service_audio_fades(
    const nlohmann::json& j, const std::map<std::string, std::string, std::less<>>& to)
{
    const auto kept = set_service_audio_fades(j);
    nlohmann::json out = nlohmann::json::object();
    for (auto it = kept.begin(); it != kept.end(); ++it) {
        if (const auto target = to.find(it.key()); target != to.end() && !target->second.empty()) {
            out[target->second] = it.value();
        }
    }
    return out;
}

AudioFades override_audio_fades(AudioFades under, const nlohmann::json& set)
{
    const auto fields = set_audio_fades(set);
    for (const auto& [key, field] : k_fields) {
        under.*field = json::int_or(fields, key, under.*field);
    }
    under.on_play_pause = json::bool_or(fields, k_on_play_pause, under.on_play_pause);
    return under;
}

AudioFades resolve_audio_fades(const AudioFades& output,
                               const nlohmann::json& service,
                               const nlohmann::json& file,
                               std::span<const std::string> priority)
{
    const auto order = normalize_theme_priority(
        std::vector<std::string>(priority.begin(), priority.end()));
    // The furthest first, each nearer one over it.
    AudioFades out = output;
    for (auto tier = order.rbegin(); tier != order.rend(); ++tier) {
        if (*tier == "global") {
            out = output;
        } else if (*tier == "service") {
            out = override_audio_fades(out, service);
        } else if (*tier == "content") {
            out = override_audio_fades(out, file);
        }
    }
    return out;
}

} // namespace seventhslide::model
