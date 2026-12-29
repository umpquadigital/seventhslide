#pragma once

// The open library's settings, persisted in its ``app_settings`` table, so
// every computer that opens it reads the same ones. A setting that describes
// one computer instead (its network, its hardware) belongs in MachineSettings.

#include "seventhslide/model/stack.hpp"
#include "seventhslide/model/theme_keys.hpp"

#include <nlohmann/json.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::model {

/// The church's or organization's name, which themes and Freeform slides show
/// where they have ``layout::k_organization_token``.
inline constexpr std::string_view k_setting_organization_name = "organization_name";
inline constexpr std::string_view k_setting_ccli_licence = "ccli_licence_number";
inline constexpr std::string_view k_setting_theme_priority = "theme_priority";
inline constexpr std::string_view k_setting_blank_backgrounds = "blank_backgrounds";
inline constexpr std::string_view k_setting_autoplay_videos = "autoplay_videos";
inline constexpr std::string_view k_setting_repeats_go_to_first = "repeats_go_to_first";

struct AppSettings {
    std::string organization_name;
    std::string ccli_licence_number;
    std::vector<std::string> theme_priority = normalize_theme_priority({});
    /// A blank takes every output's background themes too, whatever the output
    /// or the theme says.
    bool blank_backgrounds = false;
    /// A video sent live starts by itself, unless its item's ``autoplay`` is
    /// off; when false, every one waits for Play.
    bool autoplay_videos = true;
    /// A move to a section that plays more than once goes to the first of
    /// them; when false, to the next one ahead.
    bool repeats_go_to_first = false;
    std::vector<StackDef> stacks = normalize_stacks({});
    StackTypeDefaults stack_type_defaults{};

    /// Setting key -> JSON value, the shape ``ConfigRepository::save_settings``
    /// stores and ``load_settings`` returns.
    [[nodiscard]] nlohmann::json to_json() const;
    static AppSettings from_json(const nlohmann::json& j);
};

} // namespace seventhslide::model
