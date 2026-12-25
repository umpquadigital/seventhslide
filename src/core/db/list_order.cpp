#include "seventhslide/db/list_order.hpp"

#include "seventhslide/db/query.hpp"

#include <QSqlQuery>
#include <QVariant>

#include <algorithm>
#include <stdexcept>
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
    std::vector<std::int64_t> out;
    for (int i = 0; i < count; ++i) {
        if (!low && !high) {
            out.push_back(i * k_order_gap);
        } else if (!high) {
            out.push_back(*low + (i + 1) * k_order_gap);
        } else if (!low) {
            out.push_back(*high - (count - i) * k_order_gap);
        } else {
            const auto step = (*high - *low) / (count + 1);
            if (step < 1) {
                return std::nullopt;
            }
            out.push_back(*low + (i + 1) * step);
        }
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
    return NextOrder(db, list)();
}

NextOrder::NextOrder(Database& db, const OrderedList& list)
    : query_(prepare(db,
                     QStringLiteral("SELECT MAX(%1) FROM %2 WHERE %3")
                         .arg(sql_text(list.order_column), sql_text(list.table), in_list(list)),
                     "next order"))
    , parent_(list.parent)
{
}

std::int64_t NextOrder::operator()()
{
    exec(query_, {sql_id(parent_)}, "next order");
    const bool found = query_.next() && !query_.value(0).isNull();
    const auto next = found ? query_.value(0).toLongLong() + k_order_gap : 0;
    // Done with: no statement stays open over the list while the caller
    // writes to it.
    query_.finish();
    return next;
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
            numbers.emplace(q.value(0).toLongLong(), q.value(1).toLongLong());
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
            exec(set, {static_cast<qint64>(wanted[i]), static_cast<qint64>(rows[i])}, "reorder");
        }
    }
    tx.commit();
}

namespace {

/// Number ``list``'s rows a gap apart, in their order.
void space_out(Database& db, const OrderedList& list)
{
    std::vector<std::int64_t> ids;
    {
        auto q = exec(db,
                      QStringLiteral("SELECT id FROM %1 WHERE %2 ORDER BY %3 ASC, uid ASC")
                          .arg(sql_text(list.table), in_list(list), sql_text(list.order_column)),
                      {sql_id(list.parent)}, "space out a list");
        ids = rows_of(q, row_id);
    }
    auto set = prepare(db,
                       QStringLiteral("UPDATE %1 SET %2 = ? WHERE id = ?")
                           .arg(sql_text(list.table), sql_text(list.order_column)),
                       "space out a list");
    for (std::size_t i = 0; i < ids.size(); ++i) {
        exec(set, {static_cast<qint64>(static_cast<std::int64_t>(i) * k_order_gap),
                   static_cast<qint64>(ids[i])},
             "space out a list");
    }
}

}  // namespace

std::int64_t insert_order(Database& db, const OrderedList& list, std::optional<int> at_index)
{
    for (int attempt = 0;; ++attempt) {
        auto rows = exec(db,
                         QStringLiteral("SELECT %1 FROM %2 WHERE %3 ORDER BY %1 ASC, uid ASC")
                             .arg(sql_text(list.order_column), sql_text(list.table), in_list(list)),
                         {sql_id(list.parent)}, "list orders");
        const auto orders = rows_of(
            rows, [](const QSqlQuery& row) -> std::int64_t { return row.value(0).toLongLong(); });
        std::optional<std::int64_t> low;
        std::optional<std::int64_t> high;
        if (!at_index || *at_index >= static_cast<int>(orders.size())) {
            if (!orders.empty()) {
                low = orders.back();
            }
        } else {
            const auto index = static_cast<std::size_t>(std::max(*at_index, 0));
            if (index > 0) {
                low = orders[index - 1];
            }
            high = orders[index];
        }
        if (const auto between = orders_between(low, high, 1)) {
            return between->front();
        }
        if (attempt > 0) {
            throw std::runtime_error("No room in the list's order");
        }
        space_out(db, list);
    }
}

}  // namespace seventhslide::db
