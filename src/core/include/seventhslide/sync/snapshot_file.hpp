#pragma once

// A snapshot's bytes: a replicated state (``sync/replicated_state.hpp``) as the
// files a computer writes for others to join from. It is in parts, as one file
// cannot hold a large library, and its *index*, the one of them that is signed
// (``signed_file.hpp``), names them by the SHA-256 of their bytes. The index's
// body is one JSON object:
//
//     {"format":5,"schema":22,
//      "library":"<uid>","computer":"Office Mac","time":"2026-12-25T10:00:00Z",
//      "machine":"<id>","counter":812,
//      "files":{"<id>":{"count":41,"digest":"<64 hex>","signature":"<base64>",
//                       "built_on":{"<id>":17}}},
//      "parts":[{"sha256":"<64 hex>","size":4190211}]}
//
// "files" says of each computer how many of its files the snapshot holds, its
// first ones; the stamp of the last of those (``Stamp``), which is that
// computer's word that it wrote them; and the most of each other computer's
// files that one of them was made with. "built_on" names only computers whose
// files are in the snapshot, and is left out when it names none; so is "parts".
//
// All of it is the snapshot's **label**. Every later format keeps these
// members, what they mean, and every form and bound they are held to here, is
// JSON as this one is and no larger than a store's files are, and may add other
// members. So a computer whose SeventhSlide is older than a snapshot still
// knows which files and parts it holds, and passes it on.
//
// As with a change file (``sync/file_bytes.hpp``), whatever refuses an index
// looks at its bytes and this build's schema alone, so it is refused
// everywhere or nowhere. Whether a stamp is its computer's, and whether its
// writer may write snapshots, is for who knows the members.
//
// Seam: nlohmann/json and the crypto module.

#include "seventhslide/crypto/signing.hpp"
#include "seventhslide/sync/replicated_state.hpp"
#include "seventhslide/sync/signed_file.hpp"
#include "seventhslide/sync/sync_store.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::sync {

/// The snapshot format this build writes and reads. To refuse what is taken now
/// asks for another: a computer does not check again what it holds.
inline constexpr int k_snapshot_file_format = 5;

/// The most parts an index names: 16 GiB of them, at ``k_snapshot_part_bytes``.
inline constexpr std::size_t k_most_snapshot_parts = 4096;

/// A part as an index names it.
struct SnapshotPartRef {
    /// Its name (``is_part_name``).
    std::string sha256;
    std::int64_t size = 0;

    friend bool operator==(const SnapshotPartRef&, const SnapshotPartRef&) = default;
};

/// What an index says of one computer's files.
struct WriterFiles {
    /// How many of them the snapshot holds.
    std::int64_t count = 0;
    /// The last one's.
    Stamp stamp;
    /// Of what the snapshot holds, ``ReplicatedState::built_on``.
    FileCounts built_on;

    friend bool operator==(const WriterFiles&, const WriterFiles&) = default;
};

/// What an index says.
struct SnapshotLabel {
    int format = k_snapshot_file_format;
    int schema = 0;
    FileOrigin origin;
    /// The computer that wrote it.
    std::string machine;
    /// No counter in the snapshot is greater.
    std::int64_t counter = 0;
    /// By computer.
    std::map<std::string, WriterFiles> files;
    std::vector<SnapshotPartRef> parts;

    /// Its name in the store.
    [[nodiscard]] SnapshotName name() const;

    friend bool operator==(const SnapshotLabel&, const SnapshotLabel&) = default;
};

/// Whether a part ends after an entry named ``name`` of ``bytes`` bytes,
/// where parts are of ``target`` bytes on average: when the first 64 bits of
/// its name's SHA-256 fall under its share of the target (one time in
/// ``target / bytes``), so where a part ends depends on the entry alone, not
/// on where the part began. Always, for an entry of ``target`` or more.
/// ``target`` is 2 at least.
[[nodiscard]] bool part_ends_after(std::string_view name, std::int64_t bytes, std::int64_t target);

/// The stamps of change files.
using Stamps = std::map<FileId, Stamp>;

/// What an index says of the files in ``state``. ``stamps`` has the stamp of
/// each computer's last one there.
[[nodiscard]] std::map<std::string, WriterFiles> files_in(const ReplicatedState& state, const Stamps& stamps);

/// What the signature of the index ``name`` of ``library`` signs it as.
[[nodiscard]] FileName snapshot_file_name(std::string_view library, const SnapshotName& name);

/// The index that says ``label``, of this format and schema, signed with
/// ``key``. It is read as others will read it, and ``RefusedFile`` is thrown
/// when they would refuse it, or read anything else than ``label``.
[[nodiscard]] std::string write_snapshot_index(const SnapshotLabel& label, const crypto::SigningKey& key);

/// Reads ``text``, the index ``name`` of ``library``, whose writer's key is
/// ``key``: one of this format and schema or of any later. Throws
/// ``DamagedFile`` or ``RefusedFile``.
[[nodiscard]] SnapshotLabel read_snapshot_index(std::string_view library, const SnapshotName& name,
                                                const crypto::PublicKey& key, std::string_view text);

}  // namespace seventhslide::sync
