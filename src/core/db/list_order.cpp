#include "seventhslide/db/list_order.hpp"

#include "seventhslide/db/query.hpp"

#include <QSqlQuery>

#include <algorithm>
#include <unordered_map>

namespace seventhslide::db {
namespace {

/// The positions in ``values`` of a longest run, in order, of rising values;
/// never that of an absent one.
std::vector<bool> longest_rising(const std::vector<std::optional<std::int64_t>>& values)
{
    const auto n = values.size();
    std::vector<std::size_t> length(n, 1);
    std::vector<std::size_t> before(n, n);
    std::size_t best = n;
    for (std::size_t i = 0; i < n; ++i) {
        if (!values[i]) {
            continue;
        }
        for (std::size_t j = 0; j < i; ++j) {
            if (values[j] && values[j] < values[i] && length[j] + 1 > length[i]) {
                length[i] = length[j] + 1;
                before[i] = j;
            }
        }
        if (best == n || length[i] > length[best]) {
            best = i;
        }
    }
    std::vector<bool> keep(n, false);
    for (auto i = best; i < n; i = before[i]) {
        keep[i] = true;
    }
    return keep;
}

/// ``count`` numbers, rising, strictly between ``low`` and ``high`` (either
/// absent: no neighbor on that side); nullopt when there is no room.
std::optional<std::vector<std::int64_t>> orders_between(std::optional<std::int64_t> low,
                                                        std::optional<std::int64_t> high,
                                                        int count)
{
    const auto step = low && high ? (*high - *low) / (count + 1) : k_order_gap;
    if (step < 1) {
        return std::nullopt;
    }
    const auto first = low ? *low + step : high ? *high - count * step : 0;
    std::vector<std::int64_t> out;
    for (int i = 0; i < count; ++i) {
        out.push_back(first + i * step);
    }
    return out;
}

/// The condition that picks ``list``'s rows, taking ``sql_id(list.parent)``
/// as its one value: the rows naming that list, or, for a list that is the
/// whole table, every row (its value is then always NULL).
QString in_list(const OrderedList& list)
{
    return list.parent_column.empty() ? QStringLiteral("? IS NULL")
                                      : sql_text(list.parent_column) + QStringLiteral(" IS ?");
}

OrderedRows rows_in(Database& db, const OrderedList& list)
{
    OrderedRows rows;
    auto q = exec(db,
                  QStringLiteral("SELECT id, %1 FROM %2 WHERE %3 ORDER BY %1 ASC, uid ASC")
                      .arg(sql_text(list.order_column), sql_text(list.table), in_list(list)),
                  {sql_id(list.parent)}, "list orders");
    while (q.next()) {
        rows.ids.push_back(row_id(q));
        rows.orders.push_back(q.value(1).toLongLong());
    }
    return rows;
}

/// The place ``at_index`` names in a list of ``count`` rows.
std::size_t place_of(std::optional<int> at_index, std::size_t count)
{
    const auto end = static_cast<int>(count);
    return static_cast<std::size_t>(std::clamp(at_index.value_or(end), 0, end));
}

/// The number for a row at ``at`` among ``rows`` of ``list``, which are spaced
/// out first when there is no room.
std::int64_t order_at(Database& db, const OrderedList& list, const OrderedRows& rows, std::size_t at)
{
    const auto& orders = rows.orders;
    const auto low = at > 0 ? std::optional(orders[at - 1]) : std::nullopt;
    const auto high = at < orders.size() ? std::optional(orders[at]) : std::nullopt;
    if (const auto between = orders_between(low, high, 1)) {
        return between->front();
    }
    auto set = prepare(db,
                       QStringLiteral("UPDATE %1 SET %2 = ? WHERE id = ?")
                           .arg(sql_text(list.table), sql_text(list.order_column)),
                       "space out a list");
    std::int64_t order = 0;
    for (std::size_t i = 0; i < rows.ids.size(); ++i) {
        if (orders[i] != order) {
            exec(set, {static_cast<qint64>(order), sql_id(rows.ids[i])}, "space out a list");
        }
        order += k_order_gap;
    }
    // Only between two rows can there be no room: halfway between them.
    return static_cast<std::int64_t>(at) * k_order_gap - k_order_gap / 2;
}

}  // namespace

std::vector<std::int64_t> reordered(const std::vector<std::optional<std::int64_t>>& now)
{
    const auto keep = longest_rising(now);
    std::vector<std::int64_t> wanted(now.size());
    for (std::size_t i = 0; i < now.size();) {
        if (const auto& number = now[i]; number && keep[i]) {
            wanted[i] = *number;
            ++i;
            continue;
        }
        auto end = i;
        while (end < now.size() && !keep[end]) {
            ++end;
        }
        std::optional<std::int64_t> low;
        std::optional<std::int64_t> high;
        if (i > 0) {
            low = wanted[i - 1];
        }
        if (end < now.size()) {
            high = now[end];
        }
        const auto between = orders_between(low, high, static_cast<int>(end - i));
        if (!between) {
            for (std::size_t j = 0; j < now.size(); ++j) {
                wanted[j] = static_cast<std::int64_t>(j) * k_order_gap;
            }
            return wanted;
        }
        for (auto j = i; j < end; ++j) {
            wanted[j] = (*between)[j - i];
        }
        i = end;
    }
    return wanted;
}

std::int64_t next_order(Database& db, const OrderedList& list)
{
    auto q = exec(db,
                  QStringLiteral("SELECT MAX(%1) FROM %2 WHERE %3")
                      .arg(sql_text(list.order_column), sql_text(list.table), in_list(list)),
                  {sql_id(list.parent)}, "next order");
    return q.next() && !q.value(0).isNull() ? q.value(0).toLongLong() + k_order_gap : 0;
}

void reorder_rows(Database& db, const OrderedList& list, const std::vector<std::int64_t>& ids)
{
    if (ids.empty()) {
        return;
    }
    Transaction tx(db);
    std::unordered_map<std::int64_t, std::int64_t> numbers;
    {
        auto q = exec(db,
                      QStringLiteral("SELECT id, %1 FROM %2 WHERE %3")
                          .arg(sql_text(list.order_column), sql_text(list.table), in_list(list)),
                      {sql_id(list.parent)}, "reorder");
        while (q.next()) {
            numbers.emplace(row_id(q), q.value(1).toLongLong());
        }
    }
    std::vector<std::int64_t> rows;
    std::vector<std::optional<std::int64_t>> now;
    for (const auto id : ids) {
        if (const auto it = numbers.find(id); it != numbers.end()) {
            rows.push_back(id);
            now.push_back(it->second);
        }
    }
    const auto wanted = reordered(now);
    auto set = prepare(db,
                       QStringLiteral("UPDATE %1 SET %2 = ? WHERE id = ?")
                           .arg(sql_text(list.table), sql_text(list.order_column)),
                       "reorder");
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (wanted[i] != now[i]) {
            exec(set, {static_cast<qint64>(wanted[i]), sql_id(rows[i])}, "reorder");
        }
    }
    tx.commit();
}

std::int64_t insert_order(Database& db, const OrderedList& list, std::optional<int> at_index)
{
    const auto rows = rows_in(db, list);
    return order_at(db, list, rows, place_of(at_index, rows.ids.size()));
}

bool place_row(Database& db, const OrderedList& list, std::int64_t id, std::optional<int> at_index)
{
    Transaction tx(db);
    const bool placed = place_row(db, list, rows_in(db, list), id, at_index);
    tx.commit();
    return placed;
}

bool place_row(Database& db, const OrderedList& list, OrderedRows rows, std::int64_t id,
               std::optional<int> at_index)
{
    Transaction tx(db);
    const auto own = std::ranges::find(rows.ids, id);
    const auto was = own - rows.ids.begin();
    const bool listed = own != rows.ids.end();
    if (listed) {
        rows.ids.erase(own);
        rows.orders.erase(rows.orders.begin() + was);
    }
    const auto at = place_of(at_index, rows.ids.size());
    if (listed && static_cast<std::size_t>(was) == at) {
        return true;
    }
    const auto order = order_at(db, list, rows, at);
    const auto q = exec(db,
                        QStringLiteral("UPDATE %1 SET %2 = ?, %3 = ? WHERE id = ?")
                            .arg(sql_text(list.table), sql_text(list.parent_column),
                                 sql_text(list.order_column)),
                        {sql_id(list.parent), static_cast<qint64>(order), sql_id(id)}, "move a row");
    if (q.numRowsAffected() == 0) {
        return false;
    }
    tx.commit();
    return true;
}

}  // namespace seventhslide::db
