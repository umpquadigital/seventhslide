#pragma once

// News feeds: RSS and Atom.

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::parse {

/// The most characters kept of a title, and of a description.
inline constexpr std::size_t k_most_feed_text = 500;

struct FeedItem {
    std::string title;
    /// Empty for none, and for an item with no title, which has it as its title.
    std::string description;

    [[nodiscard]] bool operator==(const FeedItem&) const = default;
};

/// The first ``most`` items of the RSS (1.0 or 2.0) or Atom feed in ``bytes``,
/// in its order, as plain text of one line each. One with no words
/// is passed over. Throws std::runtime_error when the bytes are neither.
[[nodiscard]] std::vector<FeedItem> parse_feed(std::string_view bytes, std::size_t most);

}  // namespace seventhslide::parse
