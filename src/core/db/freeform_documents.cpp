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

void write_rows(Database& db, const QString& sql,
                const std::vector<std::pair<qint64, nlohmann::json>>& rows, std::string_view context)
{
    if (rows.empty()) {
        return;
    }
    auto update = prepare(db, sql, context);
    for (const auto& [id, value] : rows) {
        exec(update, {json_to_qstring(value), QVariant::fromValue(id)}, context);
    }
}

void for_each_freeform_document(Database& db,
                                const std::function<void(const nlohmann::json& doc)>& visit)
{
    (void)edit_freeform_documents(db, [&](nlohmann::json& doc) {
        visit(doc);
        return false;
    });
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
                             in_table(table, "SELECT id, data FROM %1 "
                                             "WHERE item_type = 'freeform'"),
                             {}, "read Freeform copies");
            while (rows.next()) {
                auto data = parse_json_text(rows.value(1).toString(), nlohmann::json::object());
                auto* doc = json::member(data, "document");
                if (doc != nullptr && edit(*doc)) {
                    rewrites.emplace_back(rows.value(0).toLongLong(), std::move(data));
                }
            }
        }
        write_rows(db, in_table(table, "UPDATE %1 SET data = ? WHERE id = ?"), rewrites,
                   "write a Freeform document");
        changed += rewrites.size();
    }
    std::vector<std::pair<qint64, nlohmann::json>> rewrites;
    {
        auto rows = exec(db, QStringLiteral("SELECT id, document FROM freeform_items"), {},
                         "read Freeform items");
        while (rows.next()) {
            auto doc = parse_json_text(rows.value(1).toString(), nlohmann::json::object());
            if (edit(doc)) {
                rewrites.emplace_back(rows.value(0).toLongLong(), std::move(doc));
            }
        }
    }
    write_rows(db, QStringLiteral("UPDATE freeform_items SET document = ? WHERE id = ?"), rewrites,
               "write a Freeform document");
    return changed + rewrites.size();
}

}  // namespace seventhslide::db
