#include "seventhslide/json/parse.hpp"

namespace seventhslide::json {

std::optional<nlohmann::json> parse_limited(std::string_view text, int max_depth)
{
    int depth = 0;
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
            continue;
        }
        if (c == '"') {
            in_string = true;
        } else if (c == '[' || c == '{') {
            if (++depth > max_depth) {
                return std::nullopt;
            }
        } else if ((c == ']' || c == '}') && --depth < 0) {
            return std::nullopt;  // closes what never opened: no JSON
        }
    }
    auto j = nlohmann::json::parse(text, nullptr, /*allow_exceptions=*/false);
    if (j.is_discarded()) {
        return std::nullopt;
    }
    return j;
}

std::string brief(const nlohmann::json& value, std::size_t most)
{
    auto text = value.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    if (text.size() <= most) {
        return text;
    }
    // Not within a character.
    while (most > 0 && (static_cast<unsigned char>(text[most]) & 0xC0) == 0x80) {
        --most;
    }
    text.resize(most);
    return text + "...";
}

}  // namespace seventhslide::json
