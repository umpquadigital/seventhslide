#include "seventhslide/json/parse.hpp"

#include "seventhslide/util/strings.hpp"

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
    const auto text = value.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    return text.size() <= most ? text : std::string(util::utf8_prefix(text, most)) + "...";
}

}  // namespace seventhslide::json
