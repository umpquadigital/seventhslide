#include "freeform_documents_internal.hpp"

#include "seventhslide/db/json_codec.hpp"
#include "seventhslide/db/query.hpp"
#include "seventhslide/db/sync_tables.hpp"
#include "seventhslide/json/read.hpp"

#include <QSqlQuery>
#include <QString>
#include <QVariant>

#include <string_view>
#include <utility>
#include <vector>

namespace seventhslide::db {
namespace {

/// ``sql`` with an item data table (``k_item_data_tables``) for ``%1``.
[[nodiscard]] QString in_items(std::string_view table, const char* sql)
{
    return QString::fromLatin1(sql).arg(
        QLatin1String(table.data(), static_cast<qsizetype>(table.size())));
}

/// Write each of ``rows`` (an id and its new JSON) with ``sql``, prepared once.
void write_rows(Database& db, const QString& sql,
                const std::vector<std::pair<qint64, nlohmann::json>>& rows)
{
    if (rows.empty()) {
        return;
    }
    auto update = prepare(db, sql, "write a Freeform document");
    for (const auto& [id, value] : rows) {
        exec(update, {json_to_qstring(value), QVariant::fromValue(id)},
             "write a Freeform document");
    }
}

}  // namespace

void for_each_freeform_document(Database& db,
                                const std::function<void(const nlohmann::json& doc)>& visit)
{
    for (const auto table : k_item_data_tables) {
        auto rows = exec(db, in_items(table, "SELECT data FROM %1 WHERE item_type = 'freeform'"),
                         {}, "read Freeform copies");
        while (rows.next()) {
            const auto data = parse_json_text(rows.value(0).toString(), nlohmann::json::object());
            if (const auto* doc = json::member(data, "document")) {
                visit(*doc);
            }
        }
    }
    auto docs = exec(db, QStringLiteral("SELECT document FROM freeform_items"), {},
                     "read Freeform items");
    while (docs.next()) {
        visit(parse_json_text(docs.value(0).toString(), nlohmann::json::object()));
    }
}

std::size_t edit_freeform_documents(Database& db,
                                    const std::function<bool(nlohmann::json& doc)>& edit)
{
    std::size_t changed = 0;
    // Each table's rows are read in full first, then written: no query is
    // open over a table while it changes.
    for (const auto table : k_item_data_tables) {
        std::vector<std::pair<qint64, nlohmann::json>> rewrites;
        {
            auto rows = exec(db,
                             in_items(table, "SELECT id, data FROM %1 "
                                             "WHERE item_type = 'freeform'"),
                             {}, "read Freeform copies to change");
            while (rows.next()) {
                auto data = parse_json_text(rows.value(1).toString(), nlohmann::json::object());
                auto* doc = json::member(data, "document");
                if (doc != nullptr && edit(*doc)) {
                    rewrites.emplace_back(rows.value(0).toLongLong(), std::move(data));
                }
            }
        }
        write_rows(db, in_items(table, "UPDATE %1 SET data = ? WHERE id = ?"), rewrites);
        changed += rewrites.size();
    }
    std::vector<std::pair<qint64, nlohmann::json>> rewrites;
    {
        auto rows = exec(db, QStringLiteral("SELECT id, document FROM freeform_items"), {},
                         "read Freeform items to change");
        while (rows.next()) {
            auto doc = parse_json_text(rows.value(1).toString(), nlohmann::json::object());
            if (edit(doc)) {
                rewrites.emplace_back(rows.value(0).toLongLong(), std::move(doc));
            }
        }
    }
    write_rows(db, QStringLiteral("UPDATE freeform_items SET document = ? WHERE id = ?"), rewrites);
    return changed + rewrites.size();
}

}  // namespace seventhslide::db
