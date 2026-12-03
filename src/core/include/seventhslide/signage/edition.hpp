#pragma once

// An edition: everything one signage machine needs to play one program, as
// the computer that sends it has it.
//
// It holds the program's settings, its outputs with their themes, its
// schedule's entries, that machine's destinations and the sources it shows
// for the program's live sources, the library's CCLI licence number, and the
// library's fonts the program names. The media files and font files it uses
// go beside it, each named by its digest (``db::MediaDigest``), so a machine
// fetches only those it lacks.
//
// Like a snapshot (``sync/snapshot.hpp``) it is an index and parts. The
// index names its parts by the SHA-256 of their bytes, and its files:
//
//   {"edition": 1, "schema": 18, "library": "<uid>", "program": "<uid>",
//    "machine": "<machine id>",
//    "parts": [{"sha256": "<64 hex>", "size": 2310}, ...],
//    "files": [{"path": "images/<name>", "size": 1234, "root": "<hex>"}, ...]}
//
// A part holds entries, each a name and its value:
//
//   {"edition": 1, "entries": [{"name": "program", "value": {...}},
//                              {"name": "output/<uid>", "value": {...}}, ...]}
//
// in one order: the program, then its outputs, its entries (in schedule
// order), the machine's destinations (by output, in the outputs' order), its
// sources (by key) and the fonts (by file). Where a part ends depends on the
// entry, not on where the part began (``sync::part_ends_after``), so an edit
// changes the part it is in and the next edition shares the rest.
//
// Nothing in it is of the computer that made it: no row ids, no times it was
// made, no versions. JSON is written with its members in order. So the same
// records make the same bytes on any computer, and the index's hash
// (``edition_hash``) names the version: two computers that would send the
// same thing send one edition.
//
// Seam: db (SignageRepository, the fonts) and sync (the part rule).

#include "seventhslide/db/database.hpp"
#include "seventhslide/db/font_repository.hpp"
#include "seventhslide/db/sync_bookkeeping.hpp"
#include "seventhslide/model/signage_program.hpp"
#include "seventhslide/sync/snapshot.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::signage {

/// The edition format this build writes and reads.
inline constexpr int k_edition_format = 1;
/// The size an edition's parts are on average. Smaller than a snapshot's: a
/// program is small, and an edit should send little.
inline constexpr std::int64_t k_edition_part_bytes = 256 * 1024;
/// The most parts an edition may have: a program's records are a few
/// megabytes at most.
inline constexpr std::size_t k_most_edition_parts = 4096;
/// The most files an edition may name: its index goes in one message.
inline constexpr std::size_t k_most_edition_files = 10000;
/// The largest file an edition may name.
inline constexpr std::int64_t k_largest_edition_file = 64LL * 1024 * 1024 * 1024;

/// An edition a machine cannot read: of another format, or of a library
/// schema this build does not have. ``what()`` says so for people.
struct EditionUnreadable : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct EditionIndex {
    int format = k_edition_format;
    int schema = 0;
    std::string library;
    /// The program's uid.
    std::string program;
    /// The machine it is for.
    std::string machine;
    std::vector<sync::SnapshotPartRef> parts;
    /// Every media file and font file it uses, by path; without versions.
    std::vector<db::MediaDigest> files;

    friend bool operator==(const EditionIndex&, const EditionIndex&) = default;
};

[[nodiscard]] nlohmann::json edition_index_to_json(const EditionIndex& index);
/// Throws ``std::runtime_error`` for what is no index, and
/// ``EditionUnreadable`` for one of another format or schema.
[[nodiscard]] EditionIndex edition_index_from_json(const nlohmann::json& j);
/// The SHA-256 of the index as written: the edition's name, lower-case hex.
[[nodiscard]] std::string edition_hash(const EditionIndex& index);

/// A library font face an edition carries.
struct EditionFont {
    std::string family;
    bool bold = false;
    bool italic = false;
    bool variable = false;
    /// Its file, under the media folder's ``fonts``.
    std::string filename;

    friend bool operator==(const EditionFont&, const EditionFont&) = default;
};

/// What an edition holds.
struct EditionContent {
    /// Its settings, outputs and entries. Read back, the program and its
    /// entries have ids of their own (``entry_id_of``), no rows'.
    model::SignageProgram program;
    /// The machine's destinations, by output id: the records the output
    /// host reads (``render::DestinationRegistry::records``).
    std::map<std::string, nlohmann::json> destinations;
    /// What the machine shows for each live source the entries name, by the
    /// source's key (``model::live_source_key``): a live source item's data.
    std::map<std::string, nlohmann::json> sources;
    std::string ccli_licence;
    std::vector<EditionFont> fonts;

    friend bool operator==(const EditionContent&, const EditionContent&) = default;
};

/// Program ``program_id`` of ``db`` as machine ``machine`` would be sent it.
/// None when there is no such program.
[[nodiscard]] std::optional<EditionContent> read_edition_content(db::Database& db, std::int64_t program_id,
                                                                 std::string_view machine);

/// The files ``content`` uses, by path under the media folder: each entry's
/// (``needs_of``), its outputs' theme backgrounds, and its fonts'.
[[nodiscard]] std::set<std::string> edition_files(const EditionContent& content);

/// An edition made: its index, and its parts' bytes by SHA-256.
struct Edition {
    EditionIndex index;
    std::map<std::string, std::string> parts;
    /// ``edition_hash`` of its index.
    std::string hash;
    /// The files the program uses that are not on this computer, left out:
    /// the entries that use them are not ready on the machine.
    std::vector<std::string> missing;
};

/// ``edition`` as a Send's row keeps it (``signage_sends.edition``): its
/// index, and its parts in the index's order.
[[nodiscard]] nlohmann::json edition_to_json(const Edition& edition);
/// An edition read back from that. Throws ``EditionUnreadable`` for one of
/// another format or schema, and ``std::runtime_error`` for anything else
/// that is not one: a part missing, or not what the index names.
[[nodiscard]] Edition edition_from_json(const nlohmann::json& j);

/// The digest of the file at ``path`` under the media folder; none when it
/// is not on this computer.
using DigestOf = std::function<std::optional<db::MediaDigest>(const std::string& path)>;

/// The digests of the files under the media folder ``media``, from the
/// pieces' hashes kept in ``pieces`` (``sync::PieceHashes``; read through
/// the file where none are kept, or ``pieces`` is empty). Reads files: not
/// for the window's thread.
[[nodiscard]] DigestOf digests_in(std::filesystem::path media, std::filesystem::path pieces);

/// ``content`` as an edition of library ``library`` for machine ``machine``,
/// its files as ``digest_of`` has them: a file it has none of is left out,
/// and an entry that uses it is not ready on the machine. ``part_bytes`` is
/// the parts' average size (a test may give a smaller one). Throws
/// ``std::invalid_argument`` for a program with no uid, or with more parts
/// or files than an edition may have, and ``sync::EntryTooLarge`` for a
/// record too large to send.
[[nodiscard]] Edition make_edition(const EditionContent& content,
                                   const std::string& library,
                                   const std::string& machine,
                                   const DigestOf& digest_of,
                                   std::int64_t part_bytes = k_edition_part_bytes);

/// Read the edition ``index`` names from its parts, ``part`` giving each
/// one's bytes by its SHA-256. Throws ``std::runtime_error`` (and what it
/// rests on throws, ``std::exception``) for a part that is not what the index
/// names, or that holds what no edition does.
[[nodiscard]] EditionContent read_edition(const EditionIndex& index,
                                          const std::function<std::string(const std::string& sha256)>& part);

/// The id an entry of ``uid`` has where it is read from an edition: the
/// same in every edition, so a machine knows an entry across them.
[[nodiscard]] std::int64_t entry_id_of(std::string_view uid);

}  // namespace seventhslide::signage
