#include "seventhslide/db/service_repository.hpp"

#include "seventhslide/db/query.hpp"

#include "seventhslide/db/json_codec.hpp"
#include "seventhslide/db/list_order.hpp"
#include "seventhslide/db/search_text.hpp"
#include "seventhslide/db/timer_repository.hpp"
#include "seventhslide/json/read.hpp"
#include "seventhslide/model/action.hpp"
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

/// Service ``service_id``'s rows as item_from_row reads them, in the
/// service's order.
QSqlQuery items_of(Database& db, std::int64_t service_id)
{
    const auto sql = QStringLiteral(
        "SELECT id, order_num, item_type, data FROM service_items "
        "WHERE service_id = ? ORDER BY order_num ASC, uid ASC");
    return exec(db, sql, {static_cast<qint64>(service_id)}, "list items");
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
    // Not by a written-out format, which Qt takes far longer to read.
    return QDateTime::fromString(sql_text(service_at), Qt::ISODate);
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

std::vector<TagCount> service_tag_counts(const std::vector<model::Service>& services)
{
    std::vector<TagCount> out;
    std::unordered_map<std::string, std::size_t> at;
    for (const auto& service : services) {
        for (const auto& tag : service.tags) {
            const auto key = util::to_lower(tag);
            if (const auto it = at.find(key); it != at.end()) {
                ++out[it->second].count;
            } else {
                at.emplace(key, out.size());
                out.push_back({tag, 1});
            }
        }
    }
    std::ranges::stable_sort(out, name_collator(),
                             [](const TagCount& tag) { return sql_text(tag.name); });
    return out;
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
    // Actions name rows by id: the copy's name the copy's own.
    for (auto& item : items) {
        const bool repointed = model::repoint_plays(item, [&](std::int64_t row) {
            const auto it = copy_of.find(row);
            return it != copy_of.end() ? std::optional(it->second) : std::nullopt;
        });
        if (item.item_id && repointed) {
            replace_item_data(copy_of.at(*item.item_id), item.data);
        }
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
    return first_row(exec(db_, sql, {static_cast<qint64>(id)}, "get service"), service_from_row);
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
    const auto order = insert_order(db_, {"service_items", "order_num", "service_id", service_id}, at_index);
    const auto sql = QStringLiteral(
        "INSERT INTO service_items (service_id, order_num, item_type, data) "
        "VALUES (?, ?, ?, ?)");
    exec(db_, sql,
         {static_cast<qint64>(service_id),
          static_cast<qint64>(order),
          sql_text(item_type),
          json_to_qstring(data)},
         "add item");
    const auto id = db_.last_insert_id();
    tx.commit();
    return id;

}

bool ServiceRepository::remove_items(const std::vector<std::int64_t>& item_ids)
{
    Transaction tx(db_);
    // Drop the actions of the rows that stay that play one of these.
    const std::unordered_set<std::int64_t> going(item_ids.begin(), item_ids.end());
    std::vector<std::pair<std::int64_t, nlohmann::json>> updates;
    {
        const auto sql = QStringLiteral(
            "SELECT id, data FROM service_items WHERE id NOT IN %1 AND service_id IN "
            "(SELECT service_id FROM service_items WHERE id IN %1)").arg(id_in_list(item_ids));
        auto q = exec(db_, sql, {}, "find what plays the items");
        while (q.next()) {
            model::ServiceItem row;
            row.data = parse_json_text(q.value(1).toString(), nlohmann::json::object());
            const bool played_one = model::repoint_plays(row, [&going](std::int64_t id) {
                return going.contains(id) ? std::nullopt : std::optional(id);
            });
            if (played_one) {
                updates.emplace_back(q.value(0).toLongLong(), std::move(row.data));
            }
        }
    }
    if (!updates.empty()) {
        auto upd = prepare(db_, QStringLiteral("UPDATE service_items SET data = ? WHERE id = ?"),
                           "forget the items");
        for (const auto& [id, data] : updates) {
            exec(upd, {json_to_qstring(data), static_cast<qint64>(id)}, "forget the items");
        }
    }

    auto del = prepare(db_, QStringLiteral("DELETE FROM service_items WHERE id = ?"), "remove items");
    for (const auto id : item_ids) {
        exec(del, {static_cast<qint64>(id)}, "remove items");
        if (del.numRowsAffected() == 0) {
            return false;
        }
    }
    tx.commit();
    return true;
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
    return first_row(exec(db_, sql, {static_cast<qint64>(item_id)}, "get item"), item_from_row);
}

std::vector<model::ServiceItem> ServiceRepository::list_items(std::int64_t service_id)
{
    auto q = items_of(db_, service_id);
    return rows_of(q, item_from_row);
}

std::vector<model::ServiceItem> ServiceRepository::first_items(
    std::int64_t service_id, std::size_t count, const std::function<bool(model::ContentKind)>& wanted)
{
    std::vector<model::ServiceItem> out;
    auto q = items_of(db_, service_id);
    while (out.size() < count && q.next()) {
        if (wanted(model::content_kind_from_string(q.value(2).toString().toStdString()))) {
            out.push_back(item_from_row(q));
        }
    }
    return out;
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
