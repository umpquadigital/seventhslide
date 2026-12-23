#pragma once

// Rows of their own kept in a folder tree: Freeform items and web pages. A row
// is in one folder at a time (its ``folder_id``; NULL for the library's root),
// in the order its ``sort_order`` gives, and goes when its folder is deleted.
//
// Only that shared handling is here. What a row holds, how one is made, read
// and written, and what else goes when one is deleted (a Freeform item's
// thumbnails) stay with its repository and its controller: a Freeform item
// and a web page are different things that happen to be filed alike.
//
// Image, video and audio folders are not like this: they list files by name,
// and one file can be in several folders (``MediaRepository``).
//
// Qt SQL seam.

#include "seventhslide/db/database.hpp"
#include "seventhslide/db/folder_tree.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace seventhslide::db {

/// A repository whose rows are filed so: what its controllers call to file
/// them. The repository adds how a row is made, read and written.
class FolderedRepository {
public:
    /// The folders. Deleting one goes through ``delete_folder_tree``.
    [[nodiscard]] FolderTree folders() const;
    /// Folder ``id``, the folders under it and every row in them, all or
    /// none. Returns the rows' ids.
    std::vector<std::int64_t> delete_folder_tree(std::int64_t id);
    /// Row count of every folder that has any; the root is not a folder.
    [[nodiscard]] std::unordered_map<std::int64_t, int> folder_item_counts();
    /// Row ``id`` into ``folder_id`` (nullopt = the root), at its end. False
    /// when there is no such row.
    bool move_item(std::int64_t id, std::optional<std::int64_t> folder_id);
    /// Every row of ``ids`` into ``folder_id``, at its end in that order, all
    /// or none. Returns how many there were.
    int move_items(const std::vector<std::int64_t>& ids, std::optional<std::int64_t> folder_id);
    /// The rows of ``folder_id`` (nullopt = the root) in this order; only
    /// those that move are written (``list_order.hpp``).
    void reorder_items(std::optional<std::int64_t> folder_id,
                       const std::vector<std::int64_t>& ordered_ids);
    /// False when there is no such row.
    bool remove_item(std::int64_t id);

protected:
    /// ``table`` holds the rows and ``folder_table`` their folders; both are
    /// names from the code, never user input. ``noun`` names one row in
    /// error messages ("web page").
    FolderedRepository(Database& db, std::string_view table, std::string_view folder_table,
                       std::string_view noun);

    Database& db_;

private:
    std::string table_;
    std::string folder_table_;
    std::string noun_;
};

}  // namespace seventhslide::db
