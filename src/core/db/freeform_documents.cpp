#include "freeform_documents_internal.hpp"

#include "seventhslide/db/json_codec.hpp"
#include "seventhslide/db/query.hpp"
#include "seventhslide/db/sync_tables.hpp"
#include "seventhslide/json/read.hpp"

#include <QString>

#include <string_view>

namespace seventhslide::db {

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
    constexpr std::string_view context = "walk the Freeform documents";
    std::size_t changed = 0;
    for (const auto table : k_item_data_tables) {
        changed += edit_json_rows(
            db, in_table(table, "SELECT id, data FROM %1 WHERE item_type = 'freeform'"), {},
            in_table(table, "UPDATE %1 SET data = ? WHERE id = ?"), context, [&](nlohmann::json& data) {
                auto* doc = json::member(data, "document");
                return doc != nullptr && edit(*doc);
            });
    }
    return changed
           + edit_json_rows(db, QStringLiteral("SELECT id, document FROM freeform_items"), {},
                            QStringLiteral("UPDATE freeform_items SET document = ? WHERE id = ?"),
                            context, edit);
}

}  // namespace seventhslide::db
