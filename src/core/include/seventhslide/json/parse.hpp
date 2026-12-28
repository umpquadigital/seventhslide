#pragma once

// JSON that another program or another computer wrote, parsed only when it
// nests no deeper than a bound. nlohmann parses and frees a value without
// recursing, but copying, comparing and dumping one recurse once a level, as
// do this program's own walks over a value: one nested a million deep, which
// a few megabytes of brackets make, would overflow a thread's stack there. So
// the depth is measured first, by a scan that reads strings as strings, and a
// text nested deeper is refused before a parser sees it.

#include <nlohmann/json.hpp>

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace seventhslide::json {

/// How deep JSON another program or computer wrote may nest. Far deeper than
/// anything this program writes.
inline constexpr int k_max_depth = 200;

/// ``text`` parsed as JSON nested at most ``max_depth`` deep (a top-level
/// object or array is 1 deep); nullopt for anything else, JSON with more after
/// its end too.
[[nodiscard]] std::optional<nlohmann::json> parse_limited(std::string_view text, int max_depth);

/// Whether some object in ``text``, which ``parse_limited`` read as ``parsed``,
/// names one member twice. A parser keeps the one or the other, so two programs
/// may read two things of such a text.
[[nodiscard]] bool repeats_a_member(std::string_view text, const nlohmann::json& parsed);

/// ``value`` written out for a message, cut to about ``most`` bytes: what
/// another computer sent is not repeated whole.
[[nodiscard]] std::string brief(const nlohmann::json& value, std::size_t most = 200);

}  // namespace seventhslide::json
