#pragma once

// When a theme element shows, by the values of the slide it is on: "current
// verse number is more than 1". Beside its slide rule (``SlideRule``).

#include "seventhslide/canvas/enum_names.hpp"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::theme {

using canvas::from_string;
using canvas::to_string;

/// How a condition compares its value. Letters match whatever their case (ASCII).
/// ``More`` and ``Less`` read the whole number each side starts with, and are
/// never met where one has none.
enum class Comparison {
    Is,
    IsNot,
    More,
    Less,
    Contains,
    Empty,
    NotEmpty,
};

inline constexpr util::Named<Comparison> k_comparison_names[] = {
    {Comparison::Is, "is"},
    {Comparison::IsNot, "is_not"},
    {Comparison::More, "more"},
    {Comparison::Less, "less"},
    {Comparison::Contains, "contains"},
    {Comparison::Empty, "empty"},
    {Comparison::NotEmpty, "not_empty"},
};
static_assert(std::size(k_comparison_names) == static_cast<std::size_t>(Comparison::NotEmpty) + 1);
[[nodiscard]] constexpr const auto& enum_names(Comparison) noexcept { return k_comparison_names; }

/// One test of a value (``value_pool``).
struct Condition {
    /// The value's name, as in a ``{token}``. One not known is never met,
    /// whatever the comparison; the default, with no name, never is.
    std::string value;
    Comparison comparison = Comparison::Is;
    /// What ``value`` is compared with; not read for ``Empty`` and ``NotEmpty``.
    std::string to;

    [[nodiscard]] bool operator==(const Condition&) const noexcept = default;
};

/// An element's conditions. With none, it shows.
struct ShowConditions {
    std::vector<Condition> list;
    /// One of them met is enough; otherwise all must be.
    bool any = false;

    [[nodiscard]] bool operator==(const ShowConditions&) const noexcept = default;
};

/// The most conditions one element has, and the longest name or text in one.
inline constexpr std::size_t k_max_conditions = 16;
inline constexpr std::size_t k_max_condition_text = 200;

[[nodiscard]] bool conditions_met(const ShowConditions& conditions,
                                  const std::map<std::string, std::string>& values);

/// Met by a song set to show its copyright.
[[nodiscard]] ShowConditions when_song_shows_copyright();

/// ``{"any": true, "list": [{"value", "compare", "to"}]}``.
[[nodiscard]] nlohmann::json conditions_to_json(const ShowConditions& conditions);
/// What ``conditions_to_json`` wrote; none when any part is not that, or is
/// past the limits above.
[[nodiscard]] std::optional<ShowConditions> conditions_from_json(const nlohmann::json& j);

}  // namespace seventhslide::theme
