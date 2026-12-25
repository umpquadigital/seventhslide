#include <seventhslide/model/app_settings.hpp>

#include "seventhslide/json/read.hpp"
#include "seventhslide/util/strings.hpp"

namespace seventhslide::model {

// The JSON object is also the ``app_settings`` table: one row per top-level
// key, which is why the keys are the ``k_setting_*`` names.

nlohmann::json AppSettings::to_json() const
{
    return {
        {k_setting_organization_name, organization_name},
        {k_setting_ccli_licence, ccli_licence_number},
        {k_setting_theme_priority, theme_priority},
        {k_setting_blank_backgrounds, blank_backgrounds},
        {k_setting_autoplay_videos, autoplay_videos},
        {k_setting_stacks, stacks},
        {k_setting_stack_type_defaults, stack_type_defaults.to_json()},
    };
}

AppSettings AppSettings::from_json(const nlohmann::json& j)
{
    AppSettings s;
    s.organization_name = util::trim(json::str_or(j, k_setting_organization_name));
    s.ccli_licence_number = util::trim(json::str_or(j, k_setting_ccli_licence));
    s.theme_priority =
        normalize_theme_priority(json::strings_or_empty(j, k_setting_theme_priority));
    s.blank_backgrounds = json::bool_or(j, k_setting_blank_backgrounds, false);
    s.autoplay_videos = json::bool_or(j, k_setting_autoplay_videos, true);
    if (const auto* stacks = json::find(j, k_setting_stacks);
        stacks != nullptr && stacks->is_array()) {
        s.stacks = stacks->get<std::vector<StackDef>>();
    }
    s.stacks = normalize_stacks(std::move(s.stacks));
    if (const auto* defaults = json::find(j, k_setting_stack_type_defaults);
        defaults != nullptr && defaults->is_object()) {
        s.stack_type_defaults = StackTypeDefaults::from_json(*defaults);
    }
    s.stack_type_defaults = normalize_type_defaults(s.stack_type_defaults, s.stacks);
    return s;
}

} // namespace seventhslide::model
