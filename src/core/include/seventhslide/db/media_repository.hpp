#pragma once

// Each media kind's registry (``<kind>_files``) and folder tree.
// Deleting the file is the caller's job.

#include "seventhslide/canvas/media_refs.hpp"
#include "seventhslide/db/database.hpp"
#include "seventhslide/db/folder_tree.hpp"
#include "seventhslide/db/media_kind.hpp"
#include "seventhslide/model/library.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace seventhslide::db {

/// The library's kind of a file a Freeform document names.
[[nodiscard]] constexpr MediaKind media_kind_of(canvas::MediaRefKind kind) noexcept
{
    return kind == canvas::MediaRefKind::Video ? MediaKind::Video : MediaKind::Image;
}

/// A file in a listing, of a folder or of the root.
struct FiledMediaFile {
    /// folder_items row id, or -1 for a file loose at the root.
    std::int64_t item_id = -1;
    model::MediaFile file;
};

class MediaRepository {
public:
    explicit MediaRepository(Database& db) : db_(db) {}

    // --- <kind>_files: the files each kind's library holds ---
    /// Register ``filename`` as titled ``display_name``, or retitle it when it
    /// is registered already (its ``library_visible`` stays).
    void upsert_file(MediaKind kind, std::string_view filename, std::string_view display_name);
    [[nodiscard]] std::optional<model::MediaFile> get_file(MediaKind kind,
                                                           std::string_view filename);
    /// By title, hidden ones too.
    [[nodiscard]] std::vector<model::MediaFile> list_files(MediaKind kind);
    /// The files ``folder_id`` holds, in its order. ``unlist_files`` takes a
    /// file it hides out of every folder, so a hidden one was filed by someone
    /// who had not seen it hidden (another computer, before a sync): it is
    /// listed all the same.
    [[nodiscard]] std::vector<FiledMediaFile> list_folder_files(MediaKind kind,
                                                                std::int64_t folder_id);
    /// The visible files no folder holds, by title.
    [[nodiscard]] std::vector<model::MediaFile> list_unfiled_files(MediaKind kind);
    void set_file_visible(MediaKind kind, std::string_view filename, bool visible);
    /// Hard-delete the registry row.
    void remove_file(MediaKind kind, std::string_view filename);
    /// Take each of ``filenames`` out of ``kind``'s library, all or none: out
    /// of every folder, and its registry row removed; but a name in ``kept``
    /// stays registered (registered now, if it was not) and is hidden.
    /// Returns the names not kept, in order.
    [[nodiscard]] std::vector<std::string> unlist_files(
        MediaKind kind, const std::vector<std::string>& filenames,
        const std::unordered_set<std::string>& kept);
    /// Retitle; the file on disk keeps its name.
    void set_display_name(MediaKind kind, std::string_view filename,
                          std::string_view display_name);
    /// The audio fades audio file ``filename`` sets for itself: only the
    /// fields it sets (``model::set_audio_fades``); empty for none, or for a
    /// file not registered.
    [[nodiscard]] nlohmann::json audio_fades(std::string_view filename);
    /// Keep ``fades`` (only the fields it sets) as audio file ``filename``'s
    /// own; an empty object gives it back to the service and the outputs.
    void set_audio_fades(std::string_view filename, const nlohmann::json& fades);
    /// Every audio file that sets fades of its own, by filename.
    [[nodiscard]] std::map<std::string, nlohmann::json, std::less<>> audio_fades_by_file();

    /// The members of ``filenames``, files of ``kind``, that something shows
    /// or plays: a service's row or a signage program's entry, or a Freeform
    /// document, the library's or a copy of it (its objects and backgrounds).
    /// Reads each row once for the whole set.
    [[nodiscard]] std::unordered_set<std::string> referenced_files(
        MediaKind kind, const std::vector<std::string>& filenames);

    /// Point everything that uses ``old_name`` at ``new_name`` instead:
    /// the service items that play or show it, Freeform documents (in services
    /// and in the library), and ``kind``'s folder links, each keeping its
    /// place, and an audio file's own fades. The registry rows are the
    /// caller's. All of it or none: it is a transaction of its own, or a
    /// savepoint inside the caller's (where the registry change it goes with
    /// belongs).
    void retarget_file(MediaKind kind, std::string_view old_name, std::string_view new_name);

    // --- folders (each kind its own tree) ---
    /// The ``kind`` folders. Deleting one goes through ``delete_folder_tree``.
    [[nodiscard]] FolderTree folders(MediaKind kind) const;
    /// Deletes folder + descendants. Their folder_items CASCADE with the folders.
    /// Returns filenames that were linked (for orphan cleanup by caller).
    std::vector<std::string> delete_folder_tree(MediaKind kind, std::int64_t id);
    /// Filenames linked anywhere in the folder tree rooted at ``id``. Read-only.
    [[nodiscard]] std::vector<std::string> list_folder_tree_filenames(MediaKind kind,
                                                                      std::int64_t id);
    [[nodiscard]] std::unordered_set<std::string> list_linked_filenames(MediaKind kind);

    // --- folder items ---
    [[nodiscard]] std::int64_t add_folder_item(MediaKind kind,
                                               std::int64_t folder_id,
                                               std::string_view filename);
    /// The filenames ``folder_id`` holds, in its order, also those with no
    /// registry row, which ``list_folder_files`` leaves out.
    [[nodiscard]] std::vector<std::string> list_folder_filenames(MediaKind kind,
                                                                 std::int64_t folder_id);
    /// Put the items in ``folder_id`` in the order of ``ordered_item_ids``,
    /// writing only those that move (``list_order.hpp``).
    void reorder_folder_items(MediaKind kind,
                              std::int64_t folder_id,
                              const std::vector<std::int64_t>& ordered_item_ids);
    void unlink_filename_from_folders(MediaKind kind, std::string_view filename);
    /// Unlink ``filename`` from all folders, then optionally link into ``folder_id``.
    /// ``folder_id`` nullopt = leave loose (root). A hidden file is shown again.
    void move_filename_to_folder(MediaKind kind,
                                 std::string_view filename,
                                 std::optional<std::int64_t> folder_id);
    /// ``filename`` to ``at_index`` among the other files ``folder_id`` lists
    /// (past the end: last). One the folder does not hold yet is moved into it
    /// first; one it holds stays in the other folders it is in.
    void place_in_folder(MediaKind kind, std::string_view filename, std::int64_t folder_id,
                         int at_index);
    /// ``move_filename_to_folder`` for each of ``filenames``, all or none.
    void move_filenames_to_folder(MediaKind kind,
                                  const std::vector<std::string>& filenames,
                                  std::optional<std::int64_t> folder_id);

private:
    Database& db_;
};

}  // namespace seventhslide::db
