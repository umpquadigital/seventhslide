#pragma once

// This computer's bookkeeping for syncing a library: tables of the kind
// ``SyncAs::Local``, which never sync.
//
//   - ``sync_state``: what a sync keeps for the next one, a text by name.
//   - ``sync_outbox``: the records marked as written (``sync_outbox.hpp``).
//   - ``sync_media``: each media file of the library as the change file or
//     snapshot that brought it declared it, its size and SHA-256, and the
//     version of the change that first declared it.
//     A name means the same bytes on every computer for good, so an entry's
//     bytes never change and it never goes (its version only ever comes to
//     the earliest that declared it): a file fetched later is checked against
//     it, and the library's size is counted from it without reading a file.
//   - ``sync_shared``, ``sync_applied`` and ``sync_held``: an earlier version
//     synced by them. Nothing is written to them now; what a library has there
//     says it synced with that version (``synced_before``).
//
// What the library holds of the files synced is in tables of its own
// (``state_tables.hpp``).
//
// Seam: Qt SQL via Database.

#include "seventhslide/db/database.hpp"
#include "seventhslide/db/sync_outbox.hpp"

#include <compare>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::db {

/// When a change was made, in the only order every computer agrees on: by a
/// counter each computer keeps one past the highest it has seen from anyone,
/// then by the computer's id. Never by the clock, which can be wrong.
struct SyncVersion {
    std::int64_t counter = 0;
    std::string machine;

    friend auto operator<=>(const SyncVersion&, const SyncVersion&) = default;
};

/// A media file as the computer that sent it declared it: its path under the
/// media folder ("images/<name>", ``is_sync_media_path``), its size and the
/// SHA-256 of its bytes, in hex. What a file fetched from any computer is
/// checked against.
struct MediaDigest {
    std::string path;
    std::int64_t size = 0;
    /// The SHA-256 of its pieces' hashes (``sync/media_pieces.hpp``), hex.
    std::string root;
    /// The version of the change that first declared it, where known (kept
    /// here and in snapshots; a change file's are its own): the order the
    /// size limit takes files in.
    std::optional<SyncVersion> version;

    friend bool operator==(const MediaDigest&, const MediaDigest&) = default;
};

class SyncBookkeeping {
public:
    explicit SyncBookkeeping(Database& db) : db_(db) {}

    /// How the media file ``path`` was declared; nullopt for one no change
    /// file or snapshot has declared to this computer.
    [[nodiscard]] std::optional<MediaDigest> media_digest(std::string_view path);
    /// The first declaration of a path stands; a later one is ignored.
    /// Throws ``std::bad_optional_access`` for a digest without its version.
    void set_media_digest(const MediaDigest& digest);
    /// Every media file declared, by path.
    [[nodiscard]] std::vector<MediaDigest> media_digests();
    /// Each media file declared, by path, a row at a time.
    void for_each_media(const std::function<void(MediaDigest)>& take);

    /// Mark every record: a library put online has everything to send.
    void mark_everything();
    /// Forget every mark: what is here is not this computer's to send.
    void clear_marks();

    /// The library stopped syncing: it is a library of its own from now on,
    /// with a uid of its own, so putting it online again makes a new synced
    /// library rather than a second one under the old library's uid. All
    /// that was kept about what it exchanged goes with it, but the media
    /// declarations, which hold for good.
    void leave_synced_library();
    /// Whether anything is kept here of having synced: what a library never
    /// synced has none of.
    [[nodiscard]] bool synced_before();
    /// As ``leave_synced_library``, the media declarations too: a library put
    /// online starts from what its files are now, whatever build declared
    /// them before.
    void start_afresh();

    /// What a sync keeps under ``key`` until it stops syncing the library.
    [[nodiscard]] std::optional<std::string> state(std::string_view key);
    void set_state(std::string_view key, const std::string& value);

private:
    Database& db_;
};

}  // namespace seventhslide::db
