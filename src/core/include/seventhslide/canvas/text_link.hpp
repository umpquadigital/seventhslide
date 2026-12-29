#pragma once

// A text box whose words are read from a text file or a news feed.

#include "seventhslide/canvas/enum_names.hpp"
#include "seventhslide/canvas/property_value.hpp"
#include "seventhslide/parse/feed.hpp"

#include <nlohmann/json_fwd.hpp>

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::canvas {

enum class LinkSource : std::uint8_t {
    None,
    /// A text file on the computer that shows it.
    File,
    /// An RSS or Atom feed.
    Feed,
};

inline constexpr util::Named<LinkSource> k_link_sources[] = {
    {LinkSource::None, "none"},
    {LinkSource::File, "file"},
    {LinkSource::Feed, "feed"},
};
[[nodiscard]] constexpr const auto& enum_names(LinkSource) noexcept { return k_link_sources; }

/// How many of a feed's items a box shows.
inline constexpr Range k_link_items_range{1, 50};
/// How many seconds after one reading of a feed the next is.
inline constexpr Range k_link_seconds_range{1, 24 * 60 * 60};
/// The most bytes a link fills a box with.
inline constexpr std::size_t k_most_linked_text = 10000;

/// What a link reads: its kind, and the file's path or the feed's address.
using LinkKey = std::pair<LinkSource, std::string>;

/// Links to read, each with the fewest seconds a box asks for between two
/// readings of it. A file's say nothing.
using Links = std::map<LinkKey, int>;
void add_link(Links& links, const LinkKey& link, int seconds);

/// The words read, by what they were read from. A text file's lines are items
/// with a title alone.
using LinkedWords = std::map<LinkKey, std::vector<parse::FeedItem>>;

struct TextLink {
    LinkSource source = LinkSource::None;
    std::string file;
    std::string url;
    /// Each item's description on a line after its title.
    bool descriptions = false;
    int items = 10;
    int seconds = 300;

    [[nodiscard]] bool on() const noexcept { return source != LinkSource::None; }
    [[nodiscard]] LinkKey key() const { return {source, source == LinkSource::File ? file : url}; }
    [[nodiscard]] bool operator==(const TextLink&) const noexcept = default;
};

/// A text file's ``bytes`` as items: its lines, without the blank ones at the
/// end.
[[nodiscard]] std::vector<parse::FeedItem> text_file_items(std::string_view bytes);

/// The lines a box linked by ``link`` shows of ``read``; none when what it
/// links to has not been read, or holds nothing.
[[nodiscard]] std::vector<std::string> linked_lines(const TextLink& link, const LinkedWords& read);

/// The stored form: only what is not the default.
void to_json(nlohmann::json& j, const TextLink& v);
void from_json(const nlohmann::json& j, TextLink& v);

}  // namespace seventhslide::canvas
