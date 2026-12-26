#pragma once

// Words someone types into a list - theme tags, song topics, service tags:
// tidied the same way everywhere.

#include "seventhslide/util/strings.hpp"

#include <cstddef>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace seventhslide::util {

/// Words a theme's tags, a song's topics or a service's tags may have, and
/// the bytes one may take.
inline constexpr std::size_t k_max_list_words = 24;
inline constexpr std::size_t k_max_list_word_bytes = 40;

/// ``raw`` tidied: inner spaces collapsed and the ends trimmed, each word cut to
/// ``k_max_list_word_bytes`` without splitting a UTF-8 sequence, empty words
/// dropped, and a word that repeats an earlier one (ignoring case) dropped,
/// keeping the first spelling. Order is kept; at most ``k_max_list_words``
/// remain. Words are stored as typed (topics people read) or, with
/// ``lower_case``, in lower case (filter tags).
[[nodiscard]] inline std::vector<std::string> normalize_word_list(
    const std::vector<std::string>& raw, bool lower_case = false)
{
    std::vector<std::string> out;
    std::unordered_set<std::string> seen;
    for (const auto& part : raw) {
        std::string word = collapse_ws(part);
        if (lower_case) {
            word = to_lower(word);
        }
        if (word.size() > k_max_list_word_bytes) {
            word = trim(utf8_prefix(word, k_max_list_word_bytes));
        }
        if (word.empty() || !seen.insert(to_lower(word)).second) {
            continue;
        }
        out.push_back(std::move(word));
        if (out.size() >= k_max_list_words) {
            break;
        }
    }
    return out;
}

}  // namespace seventhslide::util
