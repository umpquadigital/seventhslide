#pragma once

// A change file's bytes: what a computer did (``FileChanges``) as the signed
// file (``signed_file.hpp``) the others read. After the first line its body is
// one JSON object:
//
//     {"format":4,"schema":22,
//      "library":"<uid>","computer":"Office Mac","time":"2026-12-25T10:00:00Z",
//      "machine":"<id>","sequence":41,"last":42,"counter":812,"seen":{"<id>":17},
//      "media":[{"path":"images/a.png","size":1234,"root":"<64 hex>"}],
//      "records":[...],
//      "deleted":{"part":1,"parts":2,"records":[...]}}
//
// The entries of "records" are ``record_json.hpp``'s. "seen", "media",
// "records" and "deleted" are left out when they hold nothing. What follows
// from the rest is not written, so nothing in a file contradicts itself: a
// delete begins ``part - 1`` files before this one, and what its writer had
// seen is "seen".
//
// All but "records" and "deleted" is the file's **label**. Every later format
// keeps these members, what they mean, and every form and bound they are held
// to here, is JSON as this one is, and may add other members. So a computer
// whose SeventhSlide is older than a file's reads its label, keeps it and
// passes it on, and reads it whole once it is updated.
//
// Whether a file counts has to come out the same on every computer, for good.
// So what refuses one here looks at its bytes and this build's schema alone,
// and what a reader of one format and schema takes never changes: any other
// check, or another form of a key, is another number of one of them.
//
// A file is one of two kinds of bad. A **damaged** one (``DamagedFile``) is not
// as its writer made it, whoever signed it since, and another computer may have
// it whole. A **refused** one (``RefusedFile``) is as its writer made it, and
// the same everywhere: neither it nor any later file of that writer is ever
// folded in.
//
// Seam: nlohmann/json and the crypto module.

#include "seventhslide/crypto/signing.hpp"
#include "seventhslide/db/sync_bookkeeping.hpp"
#include "seventhslide/sync/file_changes.hpp"
#include "seventhslide/sync/replicated_state.hpp"
#include "seventhslide/sync/signed_file.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::sync {

/// The change file format this build writes and reads.
inline constexpr int k_change_file_format = 4;

/// The most files a computer sends in one go: far more than a library fills.
inline constexpr std::int64_t k_most_files_in_one_go = std::int64_t{1} << 20;

/// A file as its writer made it that says what no computer takes.
struct RefusedFile : std::runtime_error {
    using std::runtime_error::runtime_error;
};

/// Where a change file is from. The computer's name and the time are for
/// people: nothing goes by them.
struct FileOrigin {
    /// The library's uid.
    std::string library;
    /// The name its writer goes by; empty for none.
    std::string computer;
    /// When it was written (``now_utc``).
    std::string time;

    friend bool operator==(const FileOrigin&, const FileOrigin&) = default;
};

/// What a change file says of itself. The fields ``FileChanges`` has too mean
/// the same.
struct FileLabel {
    int format = k_change_file_format;
    int schema = 0;
    FileOrigin origin;
    FileId file;
    std::int64_t last = 0;
    std::int64_t counter = 0;
    FileCounts seen;
    /// Of a later format or schema, without those in folders this build does
    /// not know.
    std::vector<db::MediaDigest> media;
};

/// A change file read.
struct ReadChangeFile {
    FileLabel label;
    /// nullopt for a file of a later format or schema, of which only the
    /// label is read.
    std::optional<FileChanges> changes;
    Stamp stamp;
};

/// What a signature of the change file ``file`` of ``library`` signs it as
/// (``is_stamp``).
[[nodiscard]] FileName change_file_name(std::string_view library, const FileId& file);

/// The change file saying ``changes``, whose media are in the order of their
/// paths and have no version of their own, signed with ``key``. It is read as
/// others will read it, and ``RefusedFile`` is thrown when they would refuse
/// it, or read anything else than ``changes``: every later file of its writer
/// would wait for it.
[[nodiscard]] std::string write_change_file(const FileOrigin& origin, const FileChanges& changes,
                                            const crypto::SigningKey& key);

/// Reads ``text``, the change file ``file`` of ``library``, whose writer's key
/// is ``key``. Throws ``DamagedFile`` or ``RefusedFile``.
[[nodiscard]] ReadChangeFile read_change_file(std::string_view library, const FileId& file,
                                              const crypto::PublicKey& key, std::string_view text);

/// Its label, whatever the rest of it holds. Throws as ``read_change_file``
/// does.
[[nodiscard]] FileLabel read_change_file_label(std::string_view library, const FileId& file,
                                               const crypto::PublicKey& key, std::string_view text);

/// The bytes a media file takes where a change file declares it.
[[nodiscard]] std::size_t entry_size(const db::MediaDigest& media);

/// Checks ``files``, each read, as what one computer sent in one go: from the
/// file after its last that was folded in up to the ``last`` this one says, by
/// number. Throws ``RefusedFile`` when they are not one capture cut into files,
/// which is then never folded in.
///
/// Its writer may have stopped before all were stored, and ended it with files
/// that hold nothing. A delete cut short so is no fault: it deletes nothing.
void check_capture(const std::vector<FileChanges>& files);

}  // namespace seventhslide::sync
