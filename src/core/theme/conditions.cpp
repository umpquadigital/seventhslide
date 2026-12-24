#include "seventhslide/theme/conditions.hpp"

#include "seventhslide/json/read.hpp"
#include "seventhslide/layout/overlays.hpp"
#include "seventhslide/util/enum_names.hpp"
#include "seventhslide/util/strings.hpp"

#include <algorithm>
#include <iterator>
#include <utility>

namespace seventhslide::theme {
namespace {

constexpr util::Named<Comparison> k_comparison_names[] = {
    {Comparison::Is, "is"},
    {Comparison::IsNot, "is_not"},
    {Comparison::More, "more"},
    {Comparison::Less, "less"},
    {Comparison::Contains, "contains"},
    {Comparison::Empty, "empty"},
    {Comparison::NotEmpty, "not_empty"},
};
static_assert(std::size(k_comparison_names) == static_cast<std::size_t>(Comparison::NotEmpty) + 1);

[[nodiscard]] bool met(const Condition& condition,
                       const std::map<std::string, std::string>& values)
{
    const auto known = layout::token_value(values, layout::token_key(condition.value));
    if (!known) {
        return false;
    }
    const auto value = util::trim_view(*known);
    const auto to = util::trim_view(condition.to);
    switch (condition.comparison) {
    case Comparison::Is:
        return util::iequals(value, to);
    case Comparison::IsNot:
        return !util::iequals(value, to);
    case Comparison::More:
    case Comparison::Less: {
        const auto a = util::parse_leading_int(value);
        const auto b = util::parse_leading_int(to);
        return a && b && (condition.comparison == Comparison::More ? *a > *b : *a < *b);
    }
    case Comparison::Contains:
        return !to.empty() && util::contains_ci(value, to);
    case Comparison::Empty:
        return value.empty();
    case Comparison::NotEmpty:
        return !value.empty();
    }
    return false;
}

}  // namespace

std::string_view to_string(Comparison comparison) noexcept
{
    return util::name_of(k_comparison_names, comparison);
}

bool conditions_met(const ShowConditions& conditions,
                    const std::map<std::string, std::string>& values)
{
    const auto one = [&values](const Condition& condition) { return met(condition, values); };
    if (conditions.any && !conditions.list.empty()) {
        return std::ranges::any_of(conditions.list, one);
    }
    return std::ranges::all_of(conditions.list, one);
}

ShowConditions when_song_shows_copyright()
{
    return {.list = {{.value = "shows-copyright", .comparison = Comparison::NotEmpty, .to = {}}}};
}

nlohmann::json conditions_to_json(const ShowConditions& conditions)
{
    nlohmann::json list = nlohmann::json::array();
    for (const auto& condition : conditions.list) {
        list.push_back({{"value", condition.value},
                        {"compare", std::string(to_string(condition.comparison))},
                        {"to", condition.to}});
    }
    return {{"any", conditions.any}, {"list", std::move(list)}};
}

std::optional<ShowConditions> conditions_from_json(const nlohmann::json& j)
{
    const auto* any = json::find(j, "any");
    const auto* list = json::find(j, "list");
    if (any == nullptr || !any->is_boolean() || list == nullptr || !list->is_array()
        || list->size() > k_max_conditions) {
        return std::nullopt;
    }
    ShowConditions out{.list = {}, .any = any->get<bool>()};
    for (const auto& entry : *list) {
        const auto* value = json::find(entry, "value");
        const auto* compare = json::find(entry, "compare");
        const auto* to = json::find(entry, "to");
        if (value == nullptr || !value->is_string() || compare == nullptr || !compare->is_string()
            || to == nullptr || !to->is_string()) {
            return std::nullopt;
        }
        const auto comparison =
            util::find_value(k_comparison_names, compare->get_ref<const std::string&>());
        Condition condition{.value = value->get<std::string>(),
                            .comparison = comparison.value_or(Comparison::Is),
                            .to = to->get<std::string>()};
        if (!comparison || condition.value.empty()
            || condition.value.size() > k_max_condition_text
            || condition.to.size() > k_max_condition_text) {
            return std::nullopt;
        }
        out.list.push_back(std::move(condition));
    }
    return out;
}

}  // namespace seventhslide::theme
