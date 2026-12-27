#pragma once

// How each table of a library will sync between computers, and every place a
// row points at another row: what a sync engine needs to know about the
// schema, kept beside it so it cannot fall behind.
//
// A row's ``id`` (its ``rowid``) only means something in one library file:
// two computers each adding a song both make song 57. So a row that syncs on
// its own is named by something that means the same on every computer:
//   - a ``uid`` (``SyncAs::Record``): a song, a service, a folder;
//   - columns that are already the same everywhere (``SyncAs::Key``): a
//     setting's key, an image's opaque filename, a folder plus a filename;
//   - an id inside its JSON (``SyncAs::JsonId``): an output.
// The rest go with the row they belong to (``SyncAs::Part``), or not at all:
// this computer's own bookkeeping for syncing (``SyncAs::Local``).
//
// Every write to a table that syncs marks its record in the outbox
// (``sync_outbox.hpp``).
//
// The local integer ids stay as they are, in the columns and in the JSON
// listed in ``k_sync_references``. A sync engine writes the target's uid in
// their place when a row leaves this computer, and turns it back into this
// file's id when a row arrives.
//
// Tests hold the schema to these lists: every table is in ``k_sync_tables``,
// every ``Record`` table has its uid, every table that syncs marks the outbox,
// every foreign key is in ``k_sync_references``, and every column that holds
// JSON is in ``k_sync_json_columns``. A new table, reference or JSON column
// therefore has to say how it syncs.
//
// The same Bible imported on two computers is two records, as anything
// imported twice is: imports are never merged. A known gap for sync to
// settle: a library folder copied by hand keeps its ``library_uid``, so the
// copy and the original would sync as one library.
//
// Seam: plain C++20 (no Qt).

#include "seventhslide/model/static_media.hpp"
#include "seventhslide/util/strings.hpp"
#include "seventhslide/util/text_encoding.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <ranges>
#include <string_view>

namespace seventhslide::db {

enum class SyncAs : std::uint8_t {
    /// Row by row, each named by its ``uid``.
    Record,
    /// Row by row, named by ``key`` columns that mean the same everywhere.
    Key,
    /// Row by row, named by an id inside its JSON. Every save rewrites the
    /// whole table, so it is marked as a whole (``marked_whole``).
    JsonId,
    /// With the row it belongs to, never on its own.
    Part,
    /// Not at all: this computer's own bookkeeping for syncing.
    Local,
};

struct SyncTable {
    std::string_view table;
    SyncAs as;
    /// What names a row: the key columns (``Key``), the JSON field
    /// (``JsonId``), the table it belongs to (``Part``); empty otherwise.
    std::string_view key = {};
};

inline constexpr std::array k_sync_tables = {
    SyncTable{"songs", SyncAs::Record},
    SyncTable{"services", SyncAs::Record},
    SyncTable{"service_items", SyncAs::Record},
    SyncTable{"timers", SyncAs::Record},
    SyncTable{"freeform_folders", SyncAs::Record},
    SyncTable{"freeform_items", SyncAs::Record},
    SyncTable{"image_folders", SyncAs::Record},
    SyncTable{"video_folders", SyncAs::Record},
    SyncTable{"audio_folders", SyncAs::Record},
    SyncTable{"bibles", SyncAs::Record},
    SyncTable{"style_profiles", SyncAs::Record},
    SyncTable{"web_folders", SyncAs::Record},
    SyncTable{"web_pages", SyncAs::Record},
    SyncTable{"signage_programs", SyncAs::Record},
    // A program's output is named by its uid, which is the output's id too:
    // saved row by row, never by rewriting the table.
    SyncTable{"signage_outputs", SyncAs::Record},
    SyncTable{"signage_entries", SyncAs::Record},
    // A Send: a copy of a program as it was sent (``names_records``).
    SyncTable{"signage_sends", SyncAs::Record},
    // The library's own facts, its uid among them (``is_the_librarys_uid``).
    SyncTable{"library_meta", SyncAs::Key, "key"},
    SyncTable{"app_settings", SyncAs::Key, "key"},
    // Imports are stored under opaque, random names, so a filename names the
    // same file on every computer.
    SyncTable{"image_files", SyncAs::Key, "filename"},
    SyncTable{"video_files", SyncAs::Key, "filename"},
    SyncTable{"audio_files", SyncAs::Key, "filename"},
    // Named by their content (FontRepository), so the same font added on two
    // computers is one record.
    SyncTable{"font_files", SyncAs::Key, "filename"},
    SyncTable{"image_folder_items", SyncAs::Key, "folder_id, filename"},
    SyncTable{"video_folder_items", SyncAs::Key, "folder_id, filename"},
    SyncTable{"audio_folder_items", SyncAs::Key, "folder_id, filename"},
    SyncTable{"signage_machines", SyncAs::Key, "machine_id"},
    SyncTable{"signage_destinations", SyncAs::Key, "machine_id, destination"},
    SyncTable{"signage_routes", SyncAs::Key, "program_id, machine_id, destination"},
    SyncTable{"signage_sources", SyncAs::Key, "program_id, machine_id, source"},
    // ConfigRepository::save_outputs rewrites every row, so the rowid means
    // nothing; the output's id is in its JSON.
    SyncTable{"outputs", SyncAs::JsonId, "data.id"},
    SyncTable{"verses", SyncAs::Part, "bibles"},
    SyncTable{"sync_outbox", SyncAs::Local},
    SyncTable{"sync_shared", SyncAs::Local},
    SyncTable{"sync_applied", SyncAs::Local},
    SyncTable{"sync_state", SyncAs::Local},
    SyncTable{"sync_held", SyncAs::Local},
    SyncTable{"sync_media", SyncAs::Local},
};

/// Where a reference keeps the local id it holds.
enum class RefIn : std::uint8_t {
    /// A column of its own: the field is the column.
    Column,
    /// The member names of an object in a JSON column: "data.songs" is an
    /// object keyed by song id.
    JsonKeys,
    /// One member of each object of a list in a JSON column:
    /// "data.actions.play". An object that names a record not here is left
    /// out of the list; one without the member names none.
    JsonMembers,
    /// The JSON value of one setting (``app_settings``): the field is the
    /// setting's key.
    Setting,
};

/// A row of ``table`` naming a row of ``target`` by its local id.
struct SyncReference {
    std::string_view table;
    /// The column, or for a reference inside JSON the column and the path
    /// in it ("data.songs", "data.actions.play"), or the setting's key.
    std::string_view field;
    std::string_view target;
    /// The row goes with the row it names, its *owner*: it is shown only where
    /// its owner is, and deleting the owner takes it too. Every reference in a
    /// column of its own is one; a reference inside JSON only names.
    bool owner = false;
    /// The column may not be null: the row is never without that owner.
    bool required = false;
    /// Anywhere but a column of its own: no foreign key guards it, and only
    /// the rows the note names hold it.
    RefIn in = RefIn::Column;
    std::string_view note = {};
};

inline constexpr std::array k_sync_references = {
    // Foreign keys.
    SyncReference{"service_items", "service_id", "services", true, true},
    SyncReference{"timers", "service_id", "services", true},
    SyncReference{"freeform_folders", "parent_id", "freeform_folders", true},
    SyncReference{"freeform_items", "folder_id", "freeform_folders", true},
    SyncReference{"web_folders", "parent_id", "web_folders", true},
    SyncReference{"web_pages", "folder_id", "web_folders", true},
    SyncReference{"image_folders", "parent_id", "image_folders", true},
    SyncReference{"image_folder_items", "folder_id", "image_folders", true, true},
    SyncReference{"video_folders", "parent_id", "video_folders", true},
    SyncReference{"video_folder_items", "folder_id", "video_folders", true, true},
    SyncReference{"audio_folders", "parent_id", "audio_folders", true},
    SyncReference{"audio_folder_items", "folder_id", "audio_folders", true, true},
    SyncReference{"verses", "bible_id", "bibles", true, true},
    SyncReference{"signage_outputs", "program_id", "signage_programs", true, true},
    SyncReference{"signage_entries", "program_id", "signage_programs", true, true},
    SyncReference{"signage_routes", "program_id", "signage_programs", true, true},
    SyncReference{"signage_routes", "output_id", "signage_outputs", true, true},
    SyncReference{"signage_sources", "program_id", "signage_programs", true, true},
    // Inside JSON.
    SyncReference{"service_items", "data.actions.play", "service_items", false, false, RefIn::JsonMembers,
                  "the rows its actions play (model::actions_of)"},
    SyncReference{"style_profiles", "data.songs", "songs", false, false, RefIn::JsonKeys,
                  "each song's theme map, keyed by song id (style_profiles.cpp)"},
    SyncReference{"style_profiles", "data.song_verse_orders", "songs", false, false, RefIn::JsonKeys,
                  "each song's verse order, keyed by song id (style_profiles.cpp)"},
    SyncReference{"app_settings", "active_profile_id", "style_profiles", false, false, RefIn::Setting,
                  "the value of that setting (k_active_profile_setting)"},
};

/// A key column of an entry (``is_entry``) that names a record by that
/// record's own key, so by no local id: a folder's item its file. A signage
/// machine is named by nothing: a route or source is made for any machine
/// heard of, with a record here or not.
struct SyncKeyName {
    std::string_view table;
    std::string_view column;
    std::string_view target;
};

inline constexpr std::array k_sync_key_names = {
    SyncKeyName{"image_folder_items", "filename", "image_files"},
    SyncKeyName{"video_folder_items", "filename", "video_files"},
    SyncKeyName{"audio_folder_items", "filename", "audio_files"},
};

/// Where a record names the files it owns.
enum class FileIn : std::uint8_t {
    /// The record is a file's: its key is the file's name (a media registry
    /// row, ``image_files``).
    Key,
    /// Its JSON names files by URL, ``/static/<folder>/<name>``: an output's
    /// themes, their backgrounds.
    Url,
};

/// Records of ``table`` owning files in ``folder`` under the library's media
/// folder (``library::media_root``). A file in the library is never written
/// over: changed content is a new file under a new name, so a name means the
/// same bytes on every computer, and sync moves files by name. A record's
/// files go wherever it goes: sent with it, fetched before it is applied,
/// removed with it.
///
/// Tests hold the library folder to this list: every file in it, but the
/// database, the sync folder, thumbnails and files still being written, is
/// owned by a record here. So a new kind of file has to say which record
/// owns it.
struct SyncFile {
    std::string_view table;
    FileIn in;
    /// The folder under the media folder; also the ``/static/`` segment.
    std::string_view folder;
    /// Its files are a folder further down, one for each owner:
    /// "<folder>/<owner>/<name>" (``FileIn::Url`` only).
    bool per_owner = false;
    /// Its records go however large their files are: the size limit never
    /// keeps one here (an output, which holds every theme).
    bool never_held = false;
};

inline constexpr std::array k_sync_files = {
    // The media registries.
    SyncFile{"image_files", FileIn::Key, model::k_images_subdir},
    SyncFile{"video_files", FileIn::Key, model::k_videos_subdir},
    SyncFile{"audio_files", FileIn::Key, model::k_audio_subdir},
    // The library's fonts. Text names a font by its family, not by this file,
    // so a font's file is never in ``k_sync_file_names``.
    SyncFile{"font_files", FileIn::Key, model::k_fonts_subdir},
    // Theme backgrounds, each owned by the one theme that names it: a
    // library output's or a program output's.
    SyncFile{"outputs", FileIn::Url, model::k_theme_backgrounds_subdir, false, true},
    SyncFile{"signage_outputs", FileIn::Url, model::k_theme_backgrounds_subdir, false, true},
    // A Freeform document's own pictures and videos (freeform/own_media.hpp):
    // owned by every document that names one, the item and the services'
    // and programs' copies of it, so a file goes only once none of them does.
    SyncFile{"freeform_items", FileIn::Url, model::k_freeform_media_subdir, true},
    SyncFile{"service_items", FileIn::Url, model::k_freeform_media_subdir, true},
    SyncFile{"signage_entries", FileIn::Url, model::k_freeform_media_subdir, true},
};

/// Where a record may name a media file of the library (a ``FileIn::Key``
/// record of ``k_sync_files``) by the file's name: anywhere in this column's
/// value, as the name or as a path or URL ending in it. A folder's entry
/// names its file by its key. A name anywhere else, in a song's title or
/// lyrics, is only text. Naming a file counts as using it: a delete of the
/// file made elsewhere does not go through here (``sync_engine.hpp``).
///
/// Tests hold a library with every kind of row naming a file to this list:
/// every column a file's name is found in is one of these.
struct SyncFileName {
    std::string_view table;
    std::string_view column;
};

inline constexpr std::array k_sync_file_names = {
    // An image, video or sound row's file, an image folder row's images, a
    // Freeform row's document: a service's rows and a program's entries.
    SyncFileName{"service_items", "data"},
    SyncFileName{"signage_entries", "data"},
    // Its image objects and image backgrounds.
    SyncFileName{"freeform_items", "document"},
    // Its themes' backgrounds.
    SyncFileName{"outputs", "data"},
    SyncFileName{"signage_outputs", "data"},
};

/// The tables whose rows hold a copy of a library item in ``data``, by its
/// ``item_type``, in the shape ``model::ServiceItem::data`` has for its kind:
/// a service's rows and a program's entries. Whatever asks what the library's
/// items name (the files, the fonts, a Freeform's own files) asks each of
/// these alike.
inline constexpr std::array<std::string_view, 2> k_item_data_tables = {"service_items",
                                                                        "signage_entries"};

/// A field holding a list of words, as JSON text. Changed on two computers
/// at once, it keeps both changes (the words each added, without those each
/// removed) rather than either.
struct SyncWordList {
    std::string_view table;
    std::string_view field;
};

inline constexpr std::array k_sync_word_lists = {
    SyncWordList{"services", "tags"},
    SyncWordList{"freeform_items", "tags"},
    SyncWordList{"songs", "topics"},
};

/// A column whose text is JSON, as every list of words (``k_sync_word_lists``)
/// is too. Written another way (a space, the order of an object's members) it
/// says the same, so two values are the same when their JSON is; one that does
/// not parse is compared as text. The schema says only TEXT: a test fills every
/// text column through the repositories and holds this list to what it finds.
struct SyncJsonColumn {
    std::string_view table;
    std::string_view column;
};

inline constexpr std::array k_sync_json_columns = {
    SyncJsonColumn{"songs", "authors"},
    SyncJsonColumn{"songs", "songbooks"},
    SyncJsonColumn{"songs", "theme_map"},
    SyncJsonColumn{"services", "theme_map"},
    SyncJsonColumn{"services", "audio_fades"},
    SyncJsonColumn{"service_items", "data"},
    SyncJsonColumn{"freeform_items", "document"},
    SyncJsonColumn{"style_profiles", "data"},
    SyncJsonColumn{"app_settings", "value"},
    SyncJsonColumn{"outputs", "data"},
    SyncJsonColumn{"audio_files", "audio_fades"},
    SyncJsonColumn{"signage_programs", "stacks"},
    SyncJsonColumn{"signage_programs", "stack_type_defaults"},
    SyncJsonColumn{"signage_programs", "stack_loops"},
    SyncJsonColumn{"signage_programs", "theme_priority"},
    SyncJsonColumn{"signage_programs", "mix"},
    SyncJsonColumn{"signage_outputs", "data"},
    SyncJsonColumn{"signage_entries", "data"},
    SyncJsonColumn{"signage_machines", "hardware"},
    SyncJsonColumn{"signage_destinations", "data"},
    SyncJsonColumn{"signage_sources", "data"},
    SyncJsonColumn{"signage_sends", "edition"},
};

/// A table whose records keep both versions when changed differently on two
/// computers: the one that wins keeps the record, the other becomes a copy
/// beside it, named in ``name`` as "<name> (from <computer>)". In every
/// other table the later change wins.
struct SyncKeepBoth {
    std::string_view table;
    std::string_view name;
};

inline constexpr std::array k_sync_keep_both = {
    SyncKeepBoth{"songs", "title"},
    SyncKeepBoth{"freeform_items", "name"},
};

/// A field of a table that keeps both versions (``k_sync_keep_both``) that is
/// no reason to: changed on two computers at once, the later change wins, as
/// in other tables, and no copy is made for it. A song's playing key and capo
/// are set for whoever plays it next; two songs that differ only there would
/// be one song twice.
struct SyncLatestWins {
    std::string_view table;
    std::string_view field;
};

inline constexpr std::array k_sync_latest_wins = {
    SyncLatestWins{"songs", "transpose"},
    SyncLatestWins{"songs", "capo"},
    SyncLatestWins{"songs", "play_spelling"},
};

// What the lists say of one table, asked by its name. Code that needs to
// know how a table syncs asks here rather than searching the lists itself.

/// ``table``'s entry in ``k_sync_tables``; null for a table not there.
[[nodiscard]] constexpr const SyncTable* sync_table(std::string_view table)
{
    for (const auto& t : k_sync_tables) {
        if (t.table == table) {
            return &t;
        }
    }
    return nullptr;
}

/// Whether ``table``'s rows sync as ``as``.
[[nodiscard]] constexpr bool syncs_as(std::string_view table, SyncAs as)
{
    const auto* t = sync_table(table);
    return t != nullptr && t->as == as;
}

/// Whether ``table``'s rows sync on their own, as records (``Record``,
/// ``Key`` or ``JsonId``), rather than with another's or not at all.
[[nodiscard]] constexpr bool syncs_as_records(std::string_view table)
{
    return syncs_as(table, SyncAs::Record) || syncs_as(table, SyncAs::Key) || syncs_as(table, SyncAs::JsonId);
}

/// Whether ``table`` syncs by uid (``SyncAs::Record``).
[[nodiscard]] constexpr bool syncs_by_uid(std::string_view table)
{
    return syncs_as(table, SyncAs::Record);
}

/// Whether ``table`` is marked as a whole (``SyncAs::JsonId``: the outputs),
/// its mark keyed "".
[[nodiscard]] constexpr bool marked_whole(std::string_view table)
{
    return syncs_as(table, SyncAs::JsonId);
}

/// The reference a column of ``table``'s own holds (``RefIn::Column``); null
/// for a column that holds none.
[[nodiscard]] constexpr const SyncReference* column_reference(std::string_view table, std::string_view column)
{
    for (const auto& r : k_sync_references) {
        if (r.in == RefIn::Column && r.table == table && r.field == column) {
            return &r;
        }
    }
    return nullptr;
}

/// The references that name what ``table``'s records go with
/// (``SyncReference::owner``).
[[nodiscard]] inline auto owner_references(std::string_view table)
{
    return k_sync_references
           | std::views::filter([table](const SyncReference& r) { return r.owner && r.table == table; });
}

/// The reference by which a record of ``table`` is in another of it (a folder's
/// parent); null for a table with none.
[[nodiscard]] constexpr const SyncReference* parent_reference(std::string_view table)
{
    for (const auto& r : k_sync_references) {
        if (r.owner && r.table == table && r.target == table) {
            return &r;
        }
    }
    return nullptr;
}

/// The table whose records ``table``'s rows belong to: a part's owner, or
/// the table itself. A part's references are its owner's.
[[nodiscard]] constexpr std::string_view owner_of(std::string_view table)
{
    const auto* t = sync_table(table);
    return t != nullptr && t->as == SyncAs::Part ? t->key : table;
}

/// Whether a row of ``table`` may point at a row of ``target``
/// (``k_sync_references``).
[[nodiscard]] constexpr bool points_at(std::string_view table, std::string_view target)
{
    return std::ranges::any_of(k_sync_references,
                               [&](const SyncReference& r) { return r.table == table && r.target == target; });
}

/// Whether a record of ``table`` may name another of it (a folder its parent).
[[nodiscard]] constexpr bool names_its_own(std::string_view table)
{
    return points_at(table, table);
}

/// The first of ``columns``, a key table's key columns ("folder_id,
/// filename"), taken off them.
[[nodiscard]] constexpr std::string_view take_key_column(std::string_view& columns)
{
    const auto comma = columns.find(',');
    const auto column = columns.substr(0, comma);
    columns.remove_prefix(comma == std::string_view::npos ? columns.size() : comma + 1);
    while (columns.starts_with(' ')) {
        columns.remove_prefix(1);
    }
    return column;
}

/// What ``column`` holds in the record of ``table`` keyed ``key``: its part of
/// the key (``is_sync_key``); empty for a column that is not in the key.
[[nodiscard]] constexpr std::string_view key_column_value(std::string_view table, std::string_view key,
                                                          std::string_view column)
{
    const auto* t = sync_table(table);
    for (auto columns = t != nullptr && t->as == SyncAs::Key ? t->key : std::string_view(); !columns.empty();) {
        const auto at = take_key_column(columns);
        const auto part = columns.empty() ? key : key.substr(0, key.find('/'));
        if (at == column) {
            return part;
        }
        key.remove_prefix(std::min(part.size() + 1, key.size()));
    }
    return {};
}

/// The table of the records ``entries``'s are entries of: each of those is
/// named by the record it is in and what it is there (a folder's file, where
/// a signage program plays on a machine), and gone with it. Empty for a table
/// of no entries.
[[nodiscard]] constexpr std::string_view holders_of(std::string_view entries)
{
    const auto* t = sync_table(entries);
    if (t == nullptr || t->as != SyncAs::Key) {
        return {};
    }
    auto columns = t->key;
    const auto* holder = column_reference(entries, take_key_column(columns));
    return holder != nullptr ? holder->target : std::string_view{};
}

/// Whether ``table``'s records are entries of others (``holders_of``).
[[nodiscard]] constexpr bool is_entry(std::string_view table)
{
    return !holders_of(table).empty();
}

/// A part table (``SyncAs::Part``) with its owner and the column naming it.
struct SyncPart {
    std::string_view table;
    std::string_view owner;
    std::string_view owner_column;
};

/// Every part table. Each has a column referring to its owner; one without
/// does not compile.
inline constexpr auto k_sync_parts = [] {
    constexpr auto count = [] {
        std::size_t n = 0;
        for (const auto& t : k_sync_tables) {
            n += t.as == SyncAs::Part ? 1 : 0;
        }
        return n;
    }();
    std::array<SyncPart, count> out{};
    std::size_t at = 0;
    for (const auto& t : k_sync_tables) {
        if (t.as != SyncAs::Part) {
            continue;
        }
        const SyncReference* owner = nullptr;
        for (const auto& r : k_sync_references) {
            if (r.in == RefIn::Column && r.table == t.table && r.target == t.key) {
                owner = &r;
            }
        }
        if (owner == nullptr) {
            throw "a part table has no column referring to its owner";
        }
        out[at++] = {t.table, t.key, owner->field};
    }
    return out;
}();

/// The part tables of ``owner``: a Bible's verses.
[[nodiscard]] inline auto parts_of(std::string_view owner)
{
    return k_sync_parts | std::views::filter([owner](const SyncPart& p) { return p.owner == owner; });
}

/// Whether ``part``'s rows go with a record of ``owner``.
[[nodiscard]] constexpr bool is_part_of(std::string_view part, std::string_view owner)
{
    return std::ranges::any_of(k_sync_parts, [&](const SyncPart& p) { return p.table == part && p.owner == owner; });
}

/// Whether ``owner`` has part tables.
[[nodiscard]] constexpr bool has_parts(std::string_view owner)
{
    return std::ranges::find(k_sync_parts, owner, &SyncPart::owner) != k_sync_parts.end();
}

/// Whether ``table``'s records are files, each named by its file's name
/// (``FileIn::Key``).
[[nodiscard]] constexpr bool is_file_table(std::string_view table)
{
    return std::ranges::any_of(k_sync_files,
                               [&](const SyncFile& f) { return f.table == table && f.in == FileIn::Key; });
}

/// Whether ``table``'s records own media files (``k_sync_files``): by their
/// name, or named in their JSON.
[[nodiscard]] constexpr bool owns_files(std::string_view table)
{
    return std::ranges::find(k_sync_files, table, &SyncFile::table) != k_sync_files.end();
}

/// Whether the size limit lets ``table``'s records go whatever files they
/// own (``SyncFile::never_held``).
[[nodiscard]] constexpr bool never_held_back(std::string_view table)
{
    return std::ranges::any_of(k_sync_files, [&](const SyncFile& f) { return f.table == table && f.never_held; });
}

/// The tables whose records name no other: what they hold is a copy, not a
/// use. A Send holds the program it sent as it was then; were its uids names,
/// a program, output or entry deleted would come back with any Send of it
/// (``SyncEngine::bring_back_used``). A record of one is also never edited,
/// belongs to no other and is named by none, so no work is lost with it.
inline constexpr std::array<std::string_view, 1> k_sync_names_nothing = {"signage_sends"};

/// Whether ``table``'s records name others (``db::names_in``).
[[nodiscard]] constexpr bool names_records(std::string_view table)
{
    return std::ranges::find(k_sync_names_nothing, table) == k_sync_names_nothing.end();
}

/// Whether a record of ``table``, once deleted, stays so in the replicated
/// state (``sync/state_rules.hpp``), whatever else is said of it: a library put
/// back from a backup may create one again.
[[nodiscard]] constexpr bool stays_deleted(std::string_view table)
{
    return !names_records(table);
}

/// Whether ``table``'s ``column`` may name a media file (``k_sync_file_names``).
[[nodiscard]] constexpr bool names_files(std::string_view table, std::string_view column)
{
    return std::ranges::any_of(k_sync_file_names,
                               [&](const SyncFileName& f) { return f.table == table && f.column == column; });
}

/// Whether ``table``'s ``field`` is a list of words (``k_sync_word_lists``).
[[nodiscard]] constexpr bool is_word_list(std::string_view table, std::string_view field)
{
    return std::ranges::any_of(k_sync_word_lists,
                               [&](const SyncWordList& w) { return w.table == table && w.field == field; });
}

/// Whether ``table``'s ``column`` holds JSON (``k_sync_json_columns``), a list
/// of words included.
[[nodiscard]] constexpr bool is_json_column(std::string_view table, std::string_view column)
{
    return is_word_list(table, column)
           || std::ranges::any_of(k_sync_json_columns, [&](const SyncJsonColumn& j) {
                  return j.table == table && j.column == column;
              });
}

/// Whether ``table``'s ``field``, changed on two computers at once, takes the
/// later change and makes no copy (``k_sync_latest_wins``).
[[nodiscard]] constexpr bool latest_wins(std::string_view table, std::string_view field)
{
    return std::ranges::any_of(k_sync_latest_wins,
                               [&](const SyncLatestWins& l) { return l.table == table && l.field == field; });
}

/// The field a copy's name goes in, for a table whose records keep both
/// versions (``k_sync_keep_both``); empty for the others.
[[nodiscard]] constexpr std::string_view copy_name_field(std::string_view table)
{
    for (const auto& k : k_sync_keep_both) {
        if (k.table == table) {
            return k.name;
        }
    }
    return {};
}

/// Whether ``table``'s ``field``, which holds one value, keeps both of two
/// changed on two computers at once, one of them in a copy.
[[nodiscard]] constexpr bool keeps_both(std::string_view table, std::string_view field)
{
    return !copy_name_field(table).empty() && !latest_wins(table, field);
}

/// A file's own name, safe to use under a folder: no folders in it, nothing
/// that leaves the folder, and no ':' (on Windows, a drive or a stream of
/// another file; no name SeventhSlide makes has one).
[[nodiscard]] inline bool is_media_file_name(std::string_view name)
{
    return !name.empty() && name != "." && name != ".."
           && name.find_first_of(std::string_view("/\\:\0", 4)) == std::string_view::npos;
}

/// Whether ``text`` is a uid, as ``index_uid`` makes them (``schema.cpp``):
/// 32 lower-case hex digits.
[[nodiscard]] constexpr bool is_uid(std::string_view text)
{
    return text.size() == 32 && std::ranges::all_of(text, util::is_lower_hex_digit);
}

/// ``library_meta``'s key for the library's own uid.
inline constexpr std::string_view k_library_uid_key = "library_uid";

/// Whether the record ``key`` of ``table`` is the library's own uid. It is sent
/// as any other, but its row belongs to the computer: made with the library, and
/// set anew only when the library joins another, before any file is read, or
/// leaves it. A computer tells by it whose files it takes, so a projection of
/// what files say does not write it (``sync/projection_writer.hpp``).
[[nodiscard]] constexpr bool is_the_librarys_uid(std::string_view table, std::string_view key)
{
    return table == "library_meta" && key == k_library_uid_key;
}

/// The longest key of a record named by text of its own (a setting's key, an
/// output's id), in bytes.
inline constexpr std::size_t k_longest_sync_key = 256;

/// The key column that holds a file's own name, in every table keyed by one.
inline constexpr std::string_view k_filename_column = "filename";

/// Whether ``key`` names a record of ``table`` as sync names one: for a table
/// that syncs by uid, a uid (32 lower-case hex digits). For one that syncs by
/// its key columns, each of them in turn, "/" between: one that names a
/// record, its uid; a file, its own name (``is_media_file_name``); any other
/// (a setting's key, a signage machine's id), text that can be shown, of at
/// most ``k_longest_sync_key`` bytes, as is an output's id. False for a table
/// that does not sync by record.
[[nodiscard]] inline bool is_sync_key(std::string_view table, std::string_view key)
{
    const auto* t = sync_table(table);
    if (t == nullptr || !syncs_as_records(table)) {
        return false;
    }
    if (t->as == SyncAs::Record) {
        return is_uid(key);
    }
    const auto is_text = [](std::string_view text) {
        return !text.empty() && text.size() <= k_longest_sync_key && util::is_printable(text, text.size());
    };
    if (t->as != SyncAs::Key) {
        return is_text(key);
    }
    for (auto columns = t->key; !columns.empty();) {
        const auto column = take_key_column(columns);
        const auto part = key_column_value(table, key, column);
        if (column_reference(table, column) != nullptr ? !is_uid(part)
            : column == k_filename_column              ? !is_media_file_name(part)
                                                       : !is_text(part)) {
            return false;
        }
    }
    return true;
}

// What ``is_sync_key`` goes by: a file's record is keyed by its name alone,
// in the column of that name, and a key column that names a record names one
// that syncs by uid.
static_assert(std::ranges::all_of(k_sync_tables, [](const SyncTable& t) {
    return !is_file_table(t.table) || (t.as == SyncAs::Key && t.key == k_filename_column);
}));
static_assert(std::ranges::all_of(k_sync_tables, [](const SyncTable& t) {
    for (auto columns = t.as == SyncAs::Key ? t.key : std::string_view(); !columns.empty();) {
        const auto* named = column_reference(t.table, take_key_column(columns));
        if (named != nullptr && !syncs_by_uid(named->target)) {
            return false;
        }
    }
    return true;
}));

/// Whether ``path`` names a media file as sync does, "<folder>/<name>": the
/// folder of one of ``k_sync_files``, and a file's own name under it; for a
/// folder with one for each owner, "<folder>/<owner>/<name>".
[[nodiscard]] inline bool is_sync_media_path(std::string_view path)
{
    const auto slash = path.find('/');
    if (slash == std::string_view::npos) {
        return false;
    }
    const auto folder = path.substr(0, slash);
    const auto rest = path.substr(slash + 1);
    for (const auto& f : k_sync_files) {
        if (f.folder != folder) {
            continue;
        }
        if (!f.per_owner) {
            return is_media_file_name(rest);
        }
        const auto inner = rest.find('/');
        return inner != std::string_view::npos && is_media_file_name(rest.substr(0, inner))
               && is_media_file_name(rest.substr(inner + 1));
    }
    return false;
}

}  // namespace seventhslide::db
