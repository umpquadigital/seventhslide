#include "seventhslide/parse/feed.hpp"

#include "seventhslide/model/rich_text.hpp"
#include "seventhslide/parse/xml_safe.hpp"
#include "seventhslide/util/enum_names.hpp"
#include "seventhslide/util/strings.hpp"
#include "seventhslide/util/text_encoding.hpp"
#include "xml_text_internal.hpp"

#include <algorithm>
#include <optional>
#include <stdexcept>
#include <utility>

namespace seventhslide::parse {
namespace {

/// ``html`` without its tags. One that ends a line or a block leaves a space.
[[nodiscard]] std::string without_tags(std::string_view html)
{
    std::string out;
    out.reserve(html.size());
    std::size_t at = 0;
    while (at < html.size()) {
        const auto open = html.find('<', at);
        const auto next = open == std::string_view::npos || open + 1 >= html.size() ? '\0' : html[open + 1];
        const bool tag = util::is_alpha(next) || next == '/' || next == '!';
        const auto close = tag ? html.find('>', open) : std::string_view::npos;
        if (close == std::string_view::npos) {
            // Not a tag: a bare ``<``, or the end of the text.
            const auto end = tag || open == std::string_view::npos ? html.size() : open + 1;
            out += html.substr(at, end - at);
            at = end;
            continue;
        }
        out += html.substr(at, open - at);
        const auto name_at = open + (next == '/' ? 2 : 1);
        auto name_end = name_at;
        while (name_end < close && util::is_alnum(html[name_end])) {
            ++name_end;
        }
        if (!is_one_of({"a", "b", "i", "u", "em", "strong", "span", "sup", "sub", "small", "font"},
                       html.substr(name_at, name_end - name_at))) {
            out += ' ';
        }
        at = close + 1;
    }
    return out;
}

/// HTML's named characters that are common in feeds and that
/// ``normalize_imported_markup`` leaves as they are.
constexpr util::Named<std::string_view> k_named[] = {
    {" ", "nbsp"},       {"\u2013", "ndash"}, {"\u2014", "mdash"}, {"\u2018", "lsquo"},
    {"\u2019", "rsquo"}, {"\u201C", "ldquo"}, {"\u201D", "rdquo"}, {"\u2026", "hellip"},
};

[[nodiscard]] std::string with_named_characters(std::string_view html)
{
    std::string out;
    out.reserve(html.size());
    std::size_t at = 0;
    while (at < html.size()) {
        const auto amp = std::min(html.find('&', at), html.size());
        out += html.substr(at, amp - at);
        const auto name = html.substr(amp, 8);
        const auto end = name.find(';');
        const auto character = end != std::string_view::npos
                                   ? util::find_value(k_named, name.substr(1, end - 1))
                                   : std::nullopt;
        out += character ? *character : name.substr(0, 1);
        at = amp + (character ? end + 1 : 1);
    }
    return out;
}

/// ``node``'s own ``name``; without one, another namespace's (``media:title``).
[[nodiscard]] pugi::xml_node part_of(pugi::xml_node node, const char* name)
{
    const auto own = node.child(name);
    return own ? own : child_named(node, name);
}

/// What ``node`` says, which may be HTML, as a line of plain text.
[[nodiscard]] std::string plain(pugi::xml_node node)
{
    const auto html = xml_text(node, {}, {"br"});
    const auto text = model::strip_markup_tags(
        model::normalize_imported_markup(with_named_characters(without_tags(html))));
    return util::printable(util::collapse_ws(text), k_most_feed_text);
}

}  // namespace

std::vector<FeedItem> parse_feed(std::string_view bytes, std::size_t most)
{
    const auto text = util::decode_text(bytes);
    const auto doc = load_xml(text, pugi::parse_default, pugi::encoding_utf8);
    auto list = doc.document_element();
    const auto kind = util::to_lower(xml_local_name(list.name()));
    if (kind == "rss") {
        list = child_named(list, "channel");
    } else if (kind != "rdf" && kind != "feed") {
        throw std::runtime_error("Not an RSS or Atom feed");
    }
    const bool atom = kind == "feed";
    std::vector<FeedItem> items;
    for (const auto node : list.children()) {
        if (items.size() >= most) {
            break;
        }
        if (xml_local_name(node.name()) != (atom ? "entry" : "item")) {
            continue;
        }
        FeedItem item{.title = plain(part_of(node, "title")),
                      .description = plain(part_of(node, atom ? "summary" : "description"))};
        if (atom && item.description.empty()) {
            item.description = plain(part_of(node, "content"));
        }
        if (item.title.empty()) {
            item.title = std::exchange(item.description, {});
        }
        if (!item.title.empty()) {
            items.push_back(std::move(item));
        }
    }
    return items;
}

}  // namespace seventhslide::parse
