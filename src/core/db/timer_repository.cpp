#include "seventhslide/db/timer_repository.hpp"

#include "seventhslide/db/list_order.hpp"
#include "seventhslide/db/query.hpp"
#include "seventhslide/db/record_uids.hpp"

#include <QSqlQuery>
#include <QVariant>

#include <algorithm>
#include <utility>

namespace seventhslide::db {
namespace {

// The columns timer_from_row reads, in its order.
constexpr QLatin1StringView k_columns{
    "id, uid, service_id, name, kind, length_s, limit_s, time_of_day_s"};

model::Timer timer_from_row(QSqlQuery& q)
{
    model::Timer timer;
    timer.id = row_id(q);
    timer.uid = row_text(q, 1);
    if (!q.value(2).isNull()) {
        timer.service_id = q.value(2).toLongLong();
    }
    timer.name = row_text(q, 3);
    timer.kind = model::timer_kind_from_string(row_text(q, 4));
    timer.length_s = q.value(5).toInt();
    timer.limit_s = q.value(6).toInt();
    timer.time_of_day_s = q.value(7).toInt();
    // In range however it was written: another computer's comes in by sync.
    return model::normalized(std::move(timer));
}

}  // namespace

std::int64_t TimerRepository::create(model::Timer& timer)
{
    timer = model::normalized(std::move(timer));
    Transaction tx(db_);
    const auto sort_order = next_order(db_, {"timers", "sort_order", "service_id", timer.service_id});
    exec(db_,
         QStringLiteral("INSERT INTO timers (service_id, name, kind, length_s, limit_s, "
                        "time_of_day_s, sort_order) "
                        "VALUES (?, ?, ?, ?, ?, ?, ?)"),
         {sql_id(timer.service_id), sql_text(timer.name), sql_text(model::to_string(timer.kind)),
          timer.length_s, timer.limit_s, timer.time_of_day_s,
          static_cast<qint64>(sort_order)},
         "create timer");
    const auto id = db_.last_insert_id();
    // The uid is the table's to give.
    timer.uid = RecordUids(db_).uid_of("timers", id).value_or("");
    tx.commit();
    timer.id = id;
    return id;
}

bool TimerRepository::update(const model::Timer& timer)
{
    if (!timer.id) {
        return false;
    }
    const auto t = model::normalized(timer);
    auto q = exec(db_,
                  QStringLiteral("UPDATE timers SET name = ?, kind = ?, length_s = ?, limit_s = ?, "
                                 "time_of_day_s = ? WHERE id = ?"),
                  {sql_text(t.name), sql_text(model::to_string(t.kind)), t.length_s,
                   t.limit_s, t.time_of_day_s, sql_id(timer.id)},
                  "update timer");
    return q.numRowsAffected() > 0;
}

bool TimerRepository::remove(std::int64_t id)
{
    auto q = exec(db_, QStringLiteral("DELETE FROM timers WHERE id = ?"),
                  {sql_id(id)}, "delete timer");
    return q.numRowsAffected() > 0;
}

void TimerRepository::reorder(std::optional<std::int64_t> service_id,
                              const std::vector<std::int64_t>& ids)
{
    reorder_rows(db_, {"timers", "sort_order", "service_id", service_id}, ids);
}

void TimerRepository::save_service(std::int64_t service_id, std::vector<model::Timer> timers,
                                   const std::vector<std::string>& removed)
{
    Transaction tx(db_);
    const auto was = list(service_id);
    std::vector<std::int64_t> order;
    for (auto& timer : timers) {
        const auto old = timer.uid.empty() ? was.end() : std::ranges::find(was, timer.uid, &model::Timer::uid);
        timer.service_id = service_id;
        timer.id = old == was.end() ? std::nullopt : old->id;
        if (timer.id) {
            order.push_back(*timer.id);
            (void)update(timer);
        } else {
            order.push_back(create(timer));
        }
    }
    for (const auto& old : was) {
        if (!old.id || std::ranges::find(order, *old.id) != order.end()) {
            continue;
        }
        if (std::ranges::find(removed, old.uid) != removed.end()) {
            (void)remove(*old.id);
        } else {
            order.push_back(*old.id);
        }
    }
    reorder(service_id, order);
    tx.commit();
}

std::vector<model::Timer> TimerRepository::list_all()
{
    // NULL, the library's own, sorts first.
    auto q = exec(db_,
                  QStringLiteral("SELECT ") + k_columns
                      + QStringLiteral(" FROM timers ORDER BY service_id, sort_order, uid"),
                  {}, "list timers");
    return rows_of(q, timer_from_row);
}

std::vector<model::Timer> TimerRepository::list(std::optional<std::int64_t> service_id)
{
    auto out = list_all();
    std::erase_if(out, [&](const model::Timer& timer) { return timer.service_id != service_id; });
    return out;
}

}  // namespace seventhslide::db
