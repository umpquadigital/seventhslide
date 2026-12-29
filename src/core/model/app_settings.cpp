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
        {k_setting_repeats_go_to_first, repeats_go_to_first},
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
    s.repeats_go_to_first = json::bool_or(j, k_setting_repeats_go_to_first, false);
    s.stacks = normalize_stacks(json::array_or_empty(j, k_setting_stacks).get<std::vector<StackDef>>());
    s.stack_type_defaults = normalize_type_defaults(
        StackTypeDefaults::from_json(json::object_or_empty(j, k_setting_stack_type_defaults)), s.stacks);
    return s;
}

} // namespace seventhslide::model
