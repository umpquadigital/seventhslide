#include "seventhslide/json/parse.hpp"

#include "seventhslide/util/strings.hpp"

#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

namespace seventhslide::json {
namespace {

/// Hears a text's values as it is parsed, and stops at an object that names a
/// member twice.
class MemberNames : public nlohmann::json_sax<nlohmann::json> {
public:
    [[nodiscard]] bool repeated() const { return repeated_; }

    bool start_object(std::size_t /*size*/) override
    {
        open_.emplace_back();
        return true;
    }
    bool key(std::string& name) override
    {
        open_.back().push_back(std::move(name));
        return true;
    }
    bool end_object() override
    {
        auto& names = open_.back();
        std::ranges::sort(names);
        repeated_ = std::ranges::adjacent_find(names) != names.end();
        open_.pop_back();
        return !repeated_;
    }

    bool null() override { return true; }
    bool boolean(bool /*value*/) override { return true; }
    bool number_integer(std::int64_t /*value*/) override { return true; }
    bool number_unsigned(std::uint64_t /*value*/) override { return true; }
    bool number_float(double /*value*/, const std::string& /*text*/) override { return true; }
    bool string(std::string& /*value*/) override { return true; }
    bool binary(binary_t& /*value*/) override { return true; }
    bool start_array(std::size_t /*size*/) override { return true; }
    bool end_array() override { return true; }
    bool parse_error(std::size_t /*at*/, const std::string& /*token*/,
                     const nlohmann::json::exception& /*why*/) override
    {
        return false;
    }

private:
    /// The names in each object not closed yet, the innermost last.
    std::vector<std::vector<std::string>> open_;
    bool repeated_ = false;
};

}  // namespace

std::optional<nlohmann::json> parse_limited(std::string_view text, int max_depth)
{
    if (text.find('\0') != std::string_view::npos) {
        return std::nullopt;  // the parser would stop there, and leave the rest unread
    }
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

bool repeats_a_member(std::string_view text)
{
    MemberNames names;
    nlohmann::json::sax_parse(text, &names);
    return names.repeated();
}

std::string brief(const nlohmann::json& value, std::size_t most)
{
    const auto text = value.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    return text.size() <= most ? text : std::string(util::utf8_prefix(text, most)) + "...";
}

}  // namespace seventhslide::json
