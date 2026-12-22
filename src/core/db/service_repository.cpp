#include "seventhslide/db/service_repository.hpp"

#include "seventhslide/db/query.hpp"

#include "seventhslide/db/json_codec.hpp"
#include "seventhslide/db/list_order.hpp"
#include "seventhslide/db/timer_repository.hpp"
#include "seventhslide/json/read.hpp"
#include "seventhslide/model/audio_fades.hpp"
#include "seventhslide/util/strings.hpp"

#include <algorithm>
#include <optional>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include <QDateTime>
#include <QSqlQuery>
#include <QVariant>

namespace seventhslide::db {
namespace {

model::ServiceItem item_from_row(QSqlQuery& q)
{
    model::ServiceItem item;
    item.item_id = q.value(0).toLongLong();
    item.order_num = q.value(1).toLongLong();
    item.item_type = q.value(2).toString().toStdString();
    item.data = parse_json_object(q.value(3).toString());
    return item;
}

/// How a service's date is held.
constexpr QLatin1StringView k_service_at{"yyyy-MM-ddTHH:mm:ss"};

QString now_iso()
{
    return QDateTime::currentDateTime().toString(k_service_at);
}

// The service columns service_from_row reads, in its order.
constexpr QLatin1StringView k_service_columns{
    "id, name, theme_map, tags, created_at, service_at, audio_fades"};

model::Service service_from_row(QSqlQuery& q)
{
    model::Service s;
    s.id = q.value(0).toLongLong();
    s.name = q.value(1).toString().toStdString();
    s.theme_map = parse_json_object(q.value(2).toString());
    const auto tags = parse_json_text(q.value(3).toString(), nlohmann::json::array());
    s.tags = model::normalize_service_tags(json::strings_in(tags));
    s.created_at = q.value(4).toString().toStdString();
    s.service_at = q.value(5).toString().toStdString();  // NULL: no date
    s.audio_fades = model::set_service_audio_fades(
        parse_json_text(q.value(6).toString(), nlohmann::json::object()));
    return s;
}

}  // namespace

QDateTime service_date(std::string_view service_at)
{
    return QDateTime::fromString(sql_text(service_at), k_service_at);
}

std::optional<std::string> service_at_from_text(std::string_view text)
{
    const auto trimmed = sql_text(text).trimmed();
    if (trimmed.isEmpty()) {
        return std::string();
    }
    QDateTime dt = QDateTime::fromString(trimmed, k_service_at);
    if (!dt.isValid()) {
        dt = QDateTime::fromString(trimmed, Qt::ISODate);
    }
    if (!dt.isValid()) {
        dt = QDateTime::fromString(trimmed, QStringLiteral("yyyy-MM-dd HH:mm:ss"));
    }
    if (!dt.isValid()) {
        return std::nullopt;
    }
    return dt.toLocalTime().toString(k_service_at).toStdString();
}

std::int64_t ServiceRepository::create_service(std::string_view name)
{
    const auto stamp = now_iso();
    const auto sql = QStringLiteral(
        "INSERT INTO services (name, theme_map, created_at, service_at) VALUES (?, ?, ?, ?)");
    exec(db_, sql, {sql_text(name), QStringLiteral("{}"), stamp, stamp}, "create service");
    return db_.last_insert_id();
}

std::optional<std::int64_t> ServiceRepository::duplicate_service(std::int64_t id,
                                                                 std::string_view name)
{
    Transaction tx(db_);
    const auto from = get_service(id);
    if (!from) {
        return std::nullopt;
    }
    const auto copy = create_service(name);
    set_service_tags(copy, from->tags);
    set_service_theme_map(copy, from->theme_map);
    set_service_audio_fades(copy, from->audio_fades);
    // The clocks on its slides look for them by name.
    TimerRepository timers(db_);
    for (auto timer : timers.list(id)) {
        timer.service_id = copy;
        (void)timers.create(timer);
    }

    auto items = list_items(id);
    std::unordered_map<std::int64_t, std::int64_t> copy_of;  // an item -> its copy
    for (const auto& item : items) {
        if (item.item_id) {
            copy_of.emplace(*item.item_id, add_item(copy, item.item_type, item.data));
        }
    }
    // Also play names items by id: the copy's name the copy's own.
    for (auto& item : items) {
        const auto also = model::service_item_also_play(item);
        if (!item.item_id || also.empty()) {
            continue;
        }
        std::vector<std::int64_t> ids;
        for (const auto other : also) {
            if (const auto it = copy_of.find(other); it != copy_of.end()) {
                ids.push_back(it->second);
            }
        }
        model::set_service_item_also_play(item, std::move(ids));
        replace_item_data(copy_of.at(*item.item_id), item.data);
    }
    tx.commit();
    return copy;
}

void ServiceRepository::rename_service(std::int64_t id, std::string_view name)
{
    exec(db_, QStringLiteral("UPDATE services SET name = ? WHERE id = ?"),
         {sql_text(name), static_cast<qint64>(id)}, "rename service");
}

void ServiceRepository::set_service_at(std::int64_t id, std::string_view iso)
{
    const auto at = service_at_from_text(iso);
    if (!at) {
        throw std::runtime_error("Invalid date/time");
    }
    // Empty: the service has no date.
    const QVariant stamp = at->empty() ? QVariant(QMetaType(QMetaType::QString))
                                       : QVariant(QString::fromStdString(*at));
    exec(db_, QStringLiteral("UPDATE services SET service_at = ? WHERE id = ?"),
         {stamp, static_cast<qint64>(id)}, "set service_at");
}

void ServiceRepository::set_service_tags(std::int64_t id, const std::vector<std::string>& tags)
{
    exec(db_, QStringLiteral("UPDATE services SET tags = ? WHERE id = ?"),
         {json_to_qstring(nlohmann::json(model::normalize_service_tags(tags))),
          static_cast<qint64>(id)},
         "set service tags");
}

void ServiceRepository::set_service_theme_map(std::int64_t id, const nlohmann::json& theme_map)
{
    exec(db_, QStringLiteral("UPDATE services SET theme_map = ? WHERE id = ?"),
         {json_to_qstring(theme_map.is_object() ? theme_map : nlohmann::json::object()),
          static_cast<qint64>(id)},
         "set service theme_map");
}

void ServiceRepository::set_service_audio_fades(std::int64_t id, const nlohmann::json& fades)
{
    exec(db_, QStringLiteral("UPDATE services SET audio_fades = ? WHERE id = ?"),
         {json_to_qstring(model::set_service_audio_fades(fades)), static_cast<qint64>(id)},
         "set service audio fades");
}

bool ServiceRepository::delete_service(std::int64_t id)
{
    auto q = exec(db_, QStringLiteral("DELETE FROM services WHERE id = ?"),
                  {static_cast<qint64>(id)}, "delete service");
    return q.numRowsAffected() > 0;
}

std::optional<model::Service> ServiceRepository::get_service(std::int64_t id)
{
    const QString sql = QStringLiteral("SELECT ") + k_service_columns
                        + QStringLiteral(" FROM services WHERE id = ?");
    auto q = exec(db_, sql, {static_cast<qint64>(id)}, "get service");
    if (!q.next()) {
        return std::nullopt;
    }
    return service_from_row(q);
}

std::vector<model::Service> ServiceRepository::list_services()
{
    // Newest first; a service with no date after every one with.
    const QString sql = QStringLiteral("SELECT ") + k_service_columns
                        + QStringLiteral(" FROM services ORDER BY (service_at IS NULL), "
                                         "service_at DESC, id DESC");
    auto q = exec(db_, sql, {}, "list services");
    return rows_of(q, service_from_row);
}

std::int64_t ServiceRepository::add_item(std::int64_t service_id,
                                         std::string_view item_type,
                                         const nlohmann::json& data,
                                         std::optional<int> at_index)
{
    Transaction tx(db_);
    const auto orders = insert_orders(db_, {"service_items", "order_num", "service_id", service_id},
                                      at_index, 1);
    const auto sql = QStringLiteral(
        "INSERT INTO service_items (service_id, order_num, item_type, data) "
        "VALUES (?, ?, ?, ?)");
    exec(db_, sql,
         {static_cast<qint64>(service_id),
          static_cast<qint64>(orders.front()),
          sql_text(item_type),
          json_to_qstring(data)},
         "add item");
    const auto id = db_.last_insert_id();
    tx.commit();
    return id;

}

bool ServiceRepository::remove_item(std::int64_t item_id)
{
    Transaction tx(db_);
    // Rows of the same service that list this one as a companion forget it,
    // so no also-play list keeps an id that no longer exists.
    std::vector<std::pair<std::int64_t, nlohmann::json>> updates;
    {
        const auto sql = QStringLiteral(
            "SELECT id, data FROM service_items WHERE id != ? AND service_id = "
            "(SELECT service_id FROM service_items WHERE id = ?)");
        auto q = exec(db_, sql,
                      {static_cast<qint64>(item_id),
                       static_cast<qint64>(item_id)},
                      "remove item companions");
        while (q.next()) {
            model::ServiceItem row;
            row.data = parse_json_text(q.value(1).toString(), nlohmann::json::object());
            auto ids = model::service_item_also_play(row);
            const auto end = std::remove(ids.begin(), ids.end(), item_id);
            if (end == ids.end()) {
                continue;
            }
            ids.erase(end, ids.end());
            model::set_service_item_also_play(row, std::move(ids));
            updates.emplace_back(q.value(0).toLongLong(), std::move(row.data));
        }
    }
    if (!updates.empty()) {
        auto upd = prepare(db_, QStringLiteral("UPDATE service_items SET data = ? WHERE id = ?"),
                           "forget companion");
        for (const auto& [id, data] : updates) {
            exec(upd, {json_to_qstring(data), static_cast<qint64>(id)}, "forget companion");
        }
    }

    auto q = exec(db_, QStringLiteral("DELETE FROM service_items WHERE id = ?"),
                  {static_cast<qint64>(item_id)}, "remove item");
    const bool removed = q.numRowsAffected() > 0;
    tx.commit();
    return removed;
}

void ServiceRepository::reorder_items(std::int64_t service_id,
                                      const std::vector<std::int64_t>& ordered_item_ids)
{
    reorder_rows(db_, {"service_items", "order_num", "service_id", service_id}, ordered_item_ids);
}

void ServiceRepository::replace_item_data(std::int64_t item_id, const nlohmann::json& data)
{
    exec(db_, QStringLiteral("UPDATE service_items SET data = ? WHERE id = ?"),
         {json_to_qstring(data), static_cast<qint64>(item_id)}, "replace item data");
}

std::optional<model::ServiceItem> ServiceRepository::get_item(std::int64_t item_id)
{
    const auto sql = QStringLiteral(
        "SELECT id, order_num, item_type, data FROM service_items WHERE id = ?");
    auto q = exec(db_, sql, {static_cast<qint64>(item_id)}, "get item");
    if (!q.next()) {
        return std::nullopt;
    }
    return item_from_row(q);
}

std::vector<model::ServiceItem> ServiceRepository::list_items(std::int64_t service_id)
{
    const auto sql = QStringLiteral(
        "SELECT id, order_num, item_type, data FROM service_items "
        "WHERE service_id = ? ORDER BY order_num ASC, uid ASC");
    auto q = exec(db_, sql, {static_cast<qint64>(service_id)}, "list items");
    return rows_of(q, item_from_row);
}

int ServiceRepository::item_count(std::int64_t service_id)
{
    auto q = exec(db_,
                  QStringLiteral("SELECT COUNT(*) FROM service_items "
                                 "WHERE service_id = ? AND item_type <> ?"),
                  {static_cast<qint64>(service_id),
                   QString::fromUtf8(model::k_item_type_divider)},
                  "count items");
    return q.next() ? q.value(0).toInt() : 0;
}

}  // namespace seventhslide::db
