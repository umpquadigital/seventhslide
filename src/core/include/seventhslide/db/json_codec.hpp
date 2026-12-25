#pragma once

// JSON <-> SQLite TEXT helpers for core/db repositories.
// Seam: nlohmann/json + Qt SQL through query.hpp (db layer only).

#include "seventhslide/db/query.hpp"
#include "seventhslide/json/parse.hpp"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <QSqlQuery>
#include <QString>
#include <QVariant>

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

/// ``edit(value)`` for the JSON of each row ``select`` finds (its id, then its
/// JSON, ``{}`` for text that is none); ``edit`` says whether it changed it.
/// Once every row is read, the changed ones are written with ``update`` (the
/// JSON, then the id), so no query is open over a table while it changes.
/// Returns how many were written. A failure is a DatabaseError with
/// ``context``.
template <class Edit>
std::size_t edit_json_rows(Database& db, const QString& select,
                           std::initializer_list<QVariant> binds, const QString& update,
                           std::string_view context, Edit edit)
{
    std::vector<std::pair<std::int64_t, nlohmann::json>> changed;
    {
        auto rows = exec(db, select, binds, context);
        while (rows.next()) {
            auto value = parse_json_text(rows.value(1).toString(), nlohmann::json::object());
            if (edit(value)) {
                changed.emplace_back(row_id(rows), std::move(value));
            }
        }
    }
    if (!changed.empty()) {
        auto write = prepare(db, update, context);
        for (const auto& [id, value] : changed) {
            exec(write, {json_to_qstring(value), sql_id(id)}, context);
        }
    }
    return changed.size();
}

}  // namespace seventhslide::db
