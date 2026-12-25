#pragma once

// A rundown row's actions: what else happens as it is played. Each plays
// another row of the same service (a divider: the section under it) or clears
// a stack.
//
// Seam: plain C++20 + nlohmann/json (no Qt).

#include "seventhslide/model/content.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace seventhslide::model {

struct PlayAction {
    std::int64_t item_id = 0;

    [[nodiscard]] bool operator==(const PlayAction&) const = default;
};

struct ClearAction {
    std::string stack_id;

    [[nodiscard]] bool operator==(const ClearAction&) const = default;
};

using Action = std::variant<PlayAction, ClearAction>;

/// The most actions a row has. They all run at once as it goes live, and a
/// list from a file or another computer can be any length.
inline constexpr std::size_t k_max_actions = 100;

/// ``item``'s actions, in the order they run: the first ``k_max_actions``.
/// Anything else in its list is passed over.
[[nodiscard]] std::vector<Action> actions_of(const ServiceItem& item);

/// ``item`` keeping ``actions``, in ``data["actions"]``: ``{"play": 12}`` and
/// ``{"clear": "main"}``. With none it keeps no list.
void set_actions(ServiceItem& item, const std::vector<Action>& actions);

/// Change the row each Play action of ``item`` names to what ``row_for``
/// gives, or drop the action when it gives none. True when anything changed.
bool repoint_plays(ServiceItem& item,
                   const std::function<std::optional<std::int64_t>(std::int64_t)>& row_for);

}  // namespace seventhslide::model
