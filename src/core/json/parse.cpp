#include "seventhslide/json/parse.hpp"

#include "seventhslide/util/strings.hpp"

#include <cstddef>

namespace seventhslide::json {
namespace {

/// Calls ``on`` with each character of ``text``, JSON, that is in no string,
/// until it says false.
template <class On>
void outside_strings(std::string_view text, On on)
{
    bool in_string = false;
    bool escaped = false;
    for (const char c : text) {
        if (in_string) {
            if (escaped) {
                escaped = false;
            } else if (c == '\\') {
                escaped = true;
            } else if (c == '"') {
                in_string = false;
            }
        } else if (c == '"') {
            in_string = true;
        } else if (!on(c)) {
            return;
        }
    }
}

/// How many members the objects in ``value`` have, at every depth.
std::size_t members_in(const nlohmann::json& value)
{
    std::size_t out = value.is_object() ? value.size() : 0;
    for (const auto& inner : value) {
        if (inner.is_structured()) {
            out += members_in(inner);
        }
    }
    return out;
}

}  // namespace

std::optional<nlohmann::json> parse_limited(std::string_view text, int max_depth)
{
    if (text.find('\0') != std::string_view::npos) {
        return std::nullopt;  // the parser would stop there, and leave the rest unread
    }
    int depth = 0;
    bool within = true;
    outside_strings(text, [&](char c) {
        if (c == '[' || c == '{') {
            within = ++depth <= max_depth;
        } else if (c == ']' || c == '}') {
            within = --depth >= 0;  // else it closes what never opened: no JSON
        }
        return within;
    });
    if (!within) {
        return std::nullopt;
    }
    auto j = nlohmann::json::parse(text, nullptr, /*allow_exceptions=*/false);
    if (j.is_discarded()) {
        return std::nullopt;
    }
    return j;
}

bool repeats_a_member(std::string_view text, const nlohmann::json& parsed)
{
    // Outside strings a colon stands after a member's name and nowhere else. Of
    // those of one name the parser keeps one.
    std::size_t named = 0;
    outside_strings(text, [&](char c) {
        named += c == ':' ? 1 : 0;
        return true;
    });
    return named != members_in(parsed);
}

std::string brief(const nlohmann::json& value, std::size_t most)
{
    const auto text = value.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    return text.size() <= most ? text : std::string(util::utf8_prefix(text, most)) + "...";
}

}  // namespace seventhslide::json
