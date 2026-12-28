#pragma once

// Freeform library folders and items.

#include "seventhslide/db/database.hpp"
#include "seventhslide/db/foldered_rows.hpp"
#include "seventhslide/model/library.hpp"

#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::db {

/// A browser row. No document: the thumb URL is built from the stored key.
struct FreeformBrowserRow {
    std::int64_t id = 0;
    std::string name;
    std::string thumb_output_id;
    std::string thumb_key;
};

/// The places ("<owner>/<name>") of every Freeform document's own file that a
/// document still names: a library item, or a service's or a program's copy
/// of one (freeform/own_media.hpp). Whatever else is in those folders is no one's.
[[nodiscard]] std::set<std::string, std::less<>> own_media_named(Database& db);

/// ``create_item`` and ``update_item`` refuse one too large to sync
/// (``write_sendable``).
class FreeformRepository : public FolderedRepository {
public:
    explicit FreeformRepository(Database& db)
        : FolderedRepository(db, "freeform_items", "freeform_folders", "freeform item")
    {
    }

    /// Stores ``item`` as a new item, under ``uid`` when one is given (the
    /// owner its files were put under) and a new one otherwise; ``item.uid``
    /// is never read, so an item read back and stored again is a new one.
    /// Sets ``item``'s id and uid.
    [[nodiscard]] std::int64_t create_item(model::FreeformItem& item, std::string_view uid = {});
    /// Its folder and place are moved by ``move_item`` and ``reorder_items``.
    void update_item(const model::FreeformItem& item);
    [[nodiscard]] std::optional<model::FreeformItem> get_item(std::int64_t id);
    /// Items whose ``folder_id`` is ``folder_id`` (nullopt = library root).
    [[nodiscard]] std::vector<model::FreeformItem> list_items_in_folder(
        std::optional<std::int64_t> folder_id);
    /// Every item, whatever its folder, documents included: for a walk over
    /// all of them (an output's canvas changing).
    [[nodiscard]] std::vector<model::FreeformItem> list_items();
    /// Same rows as ``list_items_in_folder``, without the document column.
    [[nodiscard]] std::vector<FreeformBrowserRow> list_browser_rows(
        std::optional<std::int64_t> folder_id);
};

}  // namespace seventhslide::db
