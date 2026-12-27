#pragma once

// A display name no other row in a list already has, compared without case.

#include "seventhslide/util/strings.hpp"

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace seventhslide::util {

/**
 * ``candidate`` when none of ``items`` has it (``name_of`` each); otherwise the
 * first free one of ``suffix_base`` + " 2", " 3", .... The row at ``skip`` is
 * left out, so a row being renamed may keep its own name.
 *
 * The suffix base is separate because a list may shorten a taken name before
 * numbering it (outputs do) while still keeping a free name whole.
 */
template <class Item, class NameOf>
[[nodiscard]] std::string unique_name(std::string candidate,
                                      std::string_view suffix_base,
                                      const std::vector<Item>& items,
                                      NameOf name_of,
                                      std::optional<std::size_t> skip = {})
{
    std::unordered_set<std::string> taken;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (skip != i) {
            taken.insert(to_lower(std::invoke(name_of, items[i])));
        }
    }
    for (int n = 2; taken.contains(to_lower(candidate)); ++n) {
        candidate = std::string(suffix_base) + " " + std::to_string(n);
    }
    return candidate;
}

}  // namespace seventhslide::util
