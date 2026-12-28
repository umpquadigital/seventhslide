#pragma once

// The media files a library's records own: which they are, which are not on
// the disk, what the size limit takes, how each is declared, and one no record
// owns any more taken off the disk.
//
// A file is named by its path under the media folder ("images/<name>",
// ``db::k_sync_files``), which is ``media`` here. None of these begins a
// transaction: in one of its caller's, each reads the library as it is there.
//
// Seam: Qt SQL via Database, and the file system.

#include "seventhslide/db/database.hpp"
#include "seventhslide/db/sync_bookkeeping.hpp"
#include "seventhslide/sync/media_pieces.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace seventhslide::sync {

/// Every media file a record here owns, sorted, each once. No file is looked at.
[[nodiscard]] std::vector<std::string> files_owned(db::Database& db);

/// The media files records here own, and every file's declaration, read
/// once for what asks about them all.
struct MediaHere {
    std::vector<std::string> owned;
    std::map<std::string, db::MediaDigest> declared;
};
[[nodiscard]] MediaHere media_here(db::Database& db);

/// The size limit's account of a library's media.
struct MediaUse {
    /// The limit, in bytes; 0 for none.
    std::int64_t limit = 0;
    /// What the files that fit use: each file records here own, in the order
    /// they were first declared, as long as it fits.
    std::int64_t used = 0;
    /// A file records here own that does not fit.
    struct Over {
        std::string path;
        std::int64_t size = 0;
        /// What the library calls it ("Easter video.mp4").
        std::string title;
        /// Made here and not sent: it stays on this computer.
        bool here = false;
    };
    std::vector<Over> over;
};
/// ``here``'s files against ``limit`` bytes; 0 for no limit.
[[nodiscard]] MediaUse media_use(db::Database& db, const std::filesystem::path& media, const MediaHere& here,
                                 std::int64_t limit);

/// ``here``'s files that are not on the disk, but for those over the limit
/// (``use``), each as declared; one never declared has an empty ``root``.
[[nodiscard]] std::vector<db::MediaDigest> missing_media(const std::filesystem::path& media, const MediaHere& here,
                                                         const MediaUse& use);

/// The media file ``path`` as it is on the disk: its size, and its root from
/// its pieces' hashes, which ``pieces`` keeps for the link to send it by.
/// Nullopt when it is not there. One ``pieces`` has none of is read through
/// (``hash_media_file``).
[[nodiscard]] std::optional<db::MediaDigest> read_digest(const std::filesystem::path& media, const PieceHashes& pieces,
                                                         const std::string& path,
                                                         const std::function<void()>& before_piece = {});
/// ``read_digest`` of each of ``paths`` that is there, by path: read before the
/// library is held, so that whoever holds it only looks them up.
[[nodiscard]] std::map<std::string, db::MediaDigest> read_digests(const std::filesystem::path& media,
                                                                  const PieceHashes& pieces,
                                                                  const std::set<std::string>& paths,
                                                                  const std::function<void()>& before_piece = {});

/// Removes from the disk each of ``paths``, files that records let go of, that
/// no record here owns now: once what let go of them is committed.
void remove_unowned(db::Database& db, const std::filesystem::path& media, const PieceHashes& pieces,
                    const std::vector<std::string>& paths);

}  // namespace seventhslide::sync
