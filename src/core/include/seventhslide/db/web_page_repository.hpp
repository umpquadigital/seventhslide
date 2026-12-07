#pragma once

// The Browser tab's web pages and their folders.
// Seam: Qt SQL via Database.

#include "seventhslide/db/database.hpp"
#include "seventhslide/db/folder_tree.hpp"
#include "seventhslide/db/foldered_rows.hpp"
#include "seventhslide/model/web_page.hpp"

#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

namespace seventhslide::db {

/// Web pages, filed in folders (``FolderedRepository``).
class WebPageRepository : public FolderedRepository {
public:
    explicit WebPageRepository(Database& db)
        : FolderedRepository(db, "web_pages", "web_folders", "web page")
    {
    }

    /// Stores ``page`` (normalized) at the end of its folder; sets its id.
    std::int64_t create_item(model::WebPage& page);
    /// Writes ``page``'s name, URL, size and zoom (normalized). Its folder and
    /// place are moved by ``move_item`` and ``reorder_items``. False when it
    /// is gone.
    bool update_item(const model::WebPage& page);
    [[nodiscard]] std::optional<model::WebPage> get_item(std::int64_t id);
    /// The pages in ``folder_id`` (nullopt = the root), in order.
    [[nodiscard]] std::vector<model::WebPage> list_items_in_folder(
        std::optional<std::int64_t> folder_id);
    /// Every page, in no particular order.
    [[nodiscard]] std::vector<model::WebPage> all_items();
};

}  // namespace seventhslide::db
