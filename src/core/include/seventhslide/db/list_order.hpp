#pragma once

// Lists kept in the order the operator sets: a service's items, a folder's
// folders, Freeform documents and media files. Each row has a number (its
// ``order_num`` or ``sort_order``) and its list reads in that order.
//
// The numbers are a gap apart. A row added or moved takes a number between its
// new neighbours', so no other row's changes. Lists sync row by row, so two
// computers adding or moving different rows of one list never write the same
// rows, and both changes stand. Numbering 0..n-1 would rewrite the whole list
// on every insert or drag, and one computer's renumbering could undo another's
// move. A list whose gap fills up is spaced out again.
//
// Rows with the same number are listed by something every computer has alike
// (a uid, a file's name), never by their local id.

#include "seventhslide/db/database.hpp"

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace seventhslide::db {

/// The room left between neighbours. A dozen rows can go into one gap before
/// the list is spaced out again.
inline constexpr std::int64_t k_order_gap = 4096;

/// The numbers for rows numbered ``now`` (a new row has none yet), listed in
/// the order wanted, that put them in that order changing as few as can be: the
/// longest run already in order keeps its numbers, and each row between takes
/// one between theirs. When there is no room, every row is spaced out afresh.
[[nodiscard]] std::vector<std::int64_t> reordered(const std::vector<std::optional<std::int64_t>>& now);

/// Where ``table``'s rows of one list keep their order: the number column, the
/// column naming the list (NULL for the root), and that list. With no such
/// column, the whole table is one list.
struct OrderedList {
    std::string_view table;
    std::string_view order_column;
    std::string_view parent_column;
    std::optional<std::int64_t> parent;
};

/// The number that puts a new row last in ``list``: a gap past the largest,
/// or 0 for the first.
[[nodiscard]] std::int64_t next_order(Database& db, const OrderedList& list);

/// Put ``list``'s rows ``ids`` (every one of them) in that order, writing only
/// the rows that move. An id not in the list is ignored.
void reorder_rows(Database& db, const OrderedList& list, const std::vector<std::int64_t>& ids);

/// The number for a new row of ``list`` at ``at_index`` (nullopt, or past the
/// end: last), between its neighbors'. When there is no room the list is
/// spaced out first, a gap apart in its order. For a list whose rows have
/// uids, which list rows with the same number alike everywhere.
[[nodiscard]] std::int64_t insert_order(Database& db, const OrderedList& list, std::optional<int> at_index);

/// Row ``id``, of this list or another, to ``at_index`` among ``list``'s other
/// rows (nullopt, or past the end: last). Writes that row alone, unless the
/// list must be spaced out, and nothing when it is there already. False when
/// there is no such row. ``list`` must have a parent column, and its rows uids.
bool place_row(Database& db, const OrderedList& list, std::int64_t id, std::optional<int> at_index);

/// Rows of a list and their numbers, in its order.
struct OrderedRows {
    std::vector<std::int64_t> ids;
    std::vector<std::int64_t> orders;
};

/// The same, among ``rows`` the caller has read: for a table without uids, or
/// a list that shows only some of its rows, which ``at_index`` then counts.
bool place_row(Database& db, const OrderedList& list, OrderedRows rows, std::int64_t id,
               std::optional<int> at_index);

}  // namespace seventhslide::db
