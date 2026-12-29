#include "seventhslide/canvas/text_link.hpp"

#include "seventhslide/json/read.hpp"
#include "seventhslide/json/write.hpp"
#include "seventhslide/util/strings.hpp"
#include "seventhslide/util/text_encoding.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>

namespace seventhslide::canvas {

std::vector<parse::FeedItem> text_file_items(std::string_view bytes)
{
    std::vector<parse::FeedItem> items;
    const auto text = util::replace_all(util::decode_text(bytes), "\t", " ");
    for (const auto line : util::split(text, "\n")) {
        items.push_back({.title = util::printable(line, k_most_linked_text), .description = {}});
    }
    while (!items.empty() && util::trim_view(items.back().title).empty()) {
        items.pop_back();
    }
    return items;
}

void add_link(Links& links, const LinkKey& link, int seconds)
{
    const auto [it, added] = links.try_emplace(link, seconds);
    it->second = std::min(it->second, seconds);
}

std::vector<std::string> linked_lines(const TextLink& link, const LinkedWords& read)
{
    std::vector<std::string> lines;
    const auto it = read.find(link.key());
    if (it == read.end()) {
        return lines;
    }
    std::size_t room = k_most_linked_text;
    const auto add = [&](const std::string& line) {
        lines.emplace_back(util::utf8_prefix(line, room));
        // A blank line takes room too.
        room -= std::min(room, line.size() + 1);
    };
    const bool feed = link.source == LinkSource::Feed;
    std::size_t taken = 0;
    for (const auto& item : it->second) {
        if (room == 0 || (feed && taken++ == static_cast<std::size_t>(link.items))) {
            break;
        }
        add(item.title);
        if (feed && link.descriptions && !item.description.empty() && room > 0) {
            add(item.description);
        }
    }
    return lines;
}

void to_json(nlohmann::json& j, const TextLink& v)
{
    static const TextLink plain;
    j = nlohmann::json::object();
    json::put_unless(j, "source", v.source, plain.source);
    json::put_unless(j, "file", v.file, plain.file);
    json::put_unless(j, "url", v.url, plain.url);
    json::put_unless(j, "descriptions", v.descriptions, plain.descriptions);
    json::put_unless(j, "items", v.items, plain.items);
    json::put_unless(j, "seconds", v.seconds, plain.seconds);
}

void from_json(const nlohmann::json& j, TextLink& v)
{
    v = TextLink();
    v.source = from_string<LinkSource>(json::str_or(j, "source", ""));
    v.file = json::str_or(j, "file", "");
    v.url = json::str_or(j, "url", "");
    v.descriptions = json::bool_or(j, "descriptions", v.descriptions);
    v.items = k_link_items_range.clamp(json::int_or(j, "items", v.items));
    v.seconds = k_link_seconds_range.clamp(json::int_or(j, "seconds", v.seconds));
}

}  // namespace seventhslide::canvas
