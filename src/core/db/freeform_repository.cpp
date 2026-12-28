#include "seventhslide/db/freeform_repository.hpp"

#include "freeform_documents_internal.hpp"

#include "seventhslide/db/list_order.hpp"
#include "seventhslide/db/query.hpp"
#include "seventhslide/db/record_uids.hpp"
#include "seventhslide/db/sync_records.hpp"

#include "seventhslide/db/json_codec.hpp"
#include "seventhslide/freeform/compile.hpp"
#include "seventhslide/freeform/doc_edit.hpp"
#include "seventhslide/freeform/own_media.hpp"
#include "seventhslide/json/read.hpp"

#include <stdexcept>

#include <QSqlQuery>
#include <QVariant>

namespace seventhslide::db {
namespace {

// The columns item_from_row reads, in its order.
constexpr QLatin1StringView k_item_columns{
    "id, name, folder_id, tags, document, thumb_output_id, thumb_key, uid"};

model::FreeformItem item_from_row(QSqlQuery& q)
{
    model::FreeformItem item;
    item.id = row_id(q);
    item.name = row_text(q, 1);
    if (!q.value(2).isNull()) {
        item.folder_id = q.value(2).toLongLong();
    }
    item.tags = json::strings_in(parse_json_text(q.value(3).toString(), nlohmann::json::array()));
    item.document = parse_json_object(q.value(4).toString());
    item.thumb_output_id = row_text(q, 5);
    item.thumb_key = row_text(q, 6);
    item.uid = row_text(q, 7);
    return item;
}

void stamp_thumb(model::FreeformItem& item)
{
    const auto doc = freeform::load_document(item.document, item.name);
    const auto thumb = doc ? freeform::library_thumb_ref(*doc) : std::nullopt;
    item.thumb_output_id = thumb ? thumb->output_id : std::string();
    item.thumb_key = thumb ? thumb->preview_key : std::string();
}

}  // namespace

std::set<std::string, std::less<>> own_media_named(Database& db)
{
    std::set<std::string, std::less<>> named;
    for_each_freeform_document(
        db, [&](const nlohmann::json& doc) { freeform::note_own_media(doc, named); });
    return named;
}

std::int64_t FreeformRepository::create_item(model::FreeformItem& item, std::string_view uid)
{
    stamp_thumb(item);
    const auto sort_order = next_order(db_, {"freeform_items", "sort_order", "folder_id", item.folder_id});

    // No uid given: the table's trigger gives it one.
    const auto sql = QStringLiteral(
        "INSERT INTO freeform_items (name, folder_id, sort_order, tags, document, "
        "thumb_output_id, thumb_key, uid) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?)");
    write_sendable(db_, "freeform_items", std::nullopt, [&] {
        return exec(db_, sql,
                    {QString::fromStdString(item.name),
                     sql_id(item.folder_id),
                     static_cast<qint64>(sort_order),
                     json_to_qstring(nlohmann::json(item.tags)),
                     json_to_qstring(item.document),
                     QString::fromStdString(item.thumb_output_id),
                     QString::fromStdString(item.thumb_key),
                     uid.empty() ? QVariant() : QVariant(QString::fromUtf8(uid))},
                    "create freeform item");
    });
    item.id = db_.last_insert_id();
    item.uid = RecordUids(db_).uid_of("freeform_items", *item.id).value_or("");
    return *item.id;
}

void FreeformRepository::update_item(const model::FreeformItem& item)
{
    if (!item.id) {
        throw std::invalid_argument("update_item requires id");
    }
    model::FreeformItem stamped = item;
    stamp_thumb(stamped);
    const auto sql = QStringLiteral(
        "UPDATE freeform_items SET name=?, tags=?, document=?, "
        "thumb_output_id=?, thumb_key=? WHERE id=?");
    write_sendable(db_, "freeform_items", item.id, [&] {
        return exec(db_, sql,
                    {QString::fromStdString(stamped.name),
                     json_to_qstring(nlohmann::json(stamped.tags)),
                     json_to_qstring(stamped.document),
                     QString::fromStdString(stamped.thumb_output_id),
                     QString::fromStdString(stamped.thumb_key),
                     sql_id(item.id)},
                    "update freeform item");
    });
}

std::optional<model::FreeformItem> FreeformRepository::get_item(std::int64_t id)
{
    const QString sql = QStringLiteral("SELECT ") + k_item_columns
                        + QStringLiteral(" FROM freeform_items WHERE id = ?");
    return first_row(exec(db_, sql, {sql_id(id)}, "get freeform item"), item_from_row);
}

std::vector<model::FreeformItem> FreeformRepository::list_items_in_folder(
    std::optional<std::int64_t> folder_id)
{
    const QString sql = QStringLiteral("SELECT ") + k_item_columns
                        + QStringLiteral(" FROM freeform_items WHERE folder_id IS ? ORDER BY sort_order ASC, uid ASC");
    auto q = exec(db_, sql, {sql_id(folder_id)}, "list freeform items in folder");
    return rows_of(q, item_from_row);
}

std::vector<model::FreeformItem> FreeformRepository::list_items()
{
    const QString sql = QStringLiteral("SELECT ") + k_item_columns
                        + QStringLiteral(" FROM freeform_items ORDER BY folder_id, sort_order ASC, uid ASC");
    auto q = exec(db_, sql, {}, "list freeform items");
    return rows_of(q, item_from_row);
}

std::vector<FreeformBrowserRow> FreeformRepository::list_browser_rows(
    std::optional<std::int64_t> folder_id)
{
    const auto sql = QStringLiteral(
        "SELECT id, name, thumb_output_id, thumb_key "
        "FROM freeform_items WHERE folder_id IS ? ORDER BY sort_order ASC, uid ASC");
    auto q = exec(db_, sql, {sql_id(folder_id)}, "list freeform browser rows");
    return rows_of(q, [](const QSqlQuery& row) {
        return FreeformBrowserRow{row_id(row), row_text(row, 1), row_text(row, 2),
                                  row_text(row, 3)};
    });
}

}  // namespace seventhslide::db
