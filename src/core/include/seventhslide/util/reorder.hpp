#pragma once

// Put a list into a caller-given order without ever losing an element.

#include <cstddef>
#include <unordered_map>
#include <utility>
#include <vector>

namespace seventhslide::util {

/**
 * Rearrange ``items`` so that element ``i`` is the one whose ``key_of`` equals
 * ``order[i]``.
 *
 * False, with nothing moved, unless ``order`` names every element exactly once.
 */
template <typename T, typename Key, typename KeyOf>
[[nodiscard]] bool reorder_by_key(std::vector<T>& items,
                                  const std::vector<Key>& order,
                                  KeyOf&& key_of)
{
    if (order.size() != items.size()) {
        return false;
    }

    std::unordered_map<Key, std::size_t> position;
    position.reserve(items.size());
    for (std::size_t i = 0; i < items.size(); ++i) {
        position.try_emplace(key_of(items[i]), i);
    }

    std::vector<std::size_t> source;
    source.reserve(order.size());
    for (const auto& key : order) {
        const auto it = position.find(key);
        if (it == position.end()) {
            return false;
        }
        source.push_back(it->second);
        position.erase(it);  // each key once
    }

    std::vector<T> next;
    next.reserve(items.size());
    for (const std::size_t i : source) {
        next.push_back(std::move(items[i]));
    }
    items = std::move(next);
    return true;
}

}  // namespace seventhslide::util
