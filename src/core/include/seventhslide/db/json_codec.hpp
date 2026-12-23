#pragma once

// JSON <-> SQLite TEXT helpers for core/db repositories.
// Seam: nlohmann/json + Qt QString (db layer only).

#include "seventhslide/json/parse.hpp"

#include <nlohmann/json.hpp>

#include <string>
#include <string_view>
#include <utility>

#include <QString>

namespace seventhslide::db {

/// The JSON a column holds as ``text``; ``fallback`` when it is none, or
/// nests deeper than any file may (``json::k_max_depth``): another computer
/// may have written it.
[[nodiscard]] inline nlohmann::json parse_json_text(std::string_view text,
                                                    nlohmann::json fallback)
{
    auto parsed = seventhslide::json::parse_limited(text, seventhslide::json::k_max_depth);
    return parsed ? std::move(*parsed) : fallback;
}

[[nodiscard]] inline nlohmann::json parse_json_text(const QString& text,
                                                    nlohmann::json fallback)
{
    return parse_json_text(text.toStdString(), std::move(fallback));
}

/// The JSON object a column holds; an empty one when it holds anything else.
[[nodiscard]] inline nlohmann::json parse_json_object(const QString& text)
{
    auto parsed = parse_json_text(text, nlohmann::json::object());
    if (!parsed.is_object()) {
        parsed = nlohmann::json::object();
    }
    return parsed;
}

[[nodiscard]] inline QString json_to_qstring(const nlohmann::json& j)
{
    return QString::fromStdString(j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
}

}  // namespace seventhslide::db
