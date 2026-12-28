#pragma once

// A replicated state (``sync/replicated_state.hpp``) as the parts of a
// snapshot, whose index (``sync/snapshot_file.hpp``) names them. All of them
// together are lines, each one JSON object with one member, which says what the
// line is of:
//
//     {"context":{"machine":"<id>","sequence":41,"seen":{"<id>":17}}}
//     {"record":{"table":"songs","key":"<uid>",
//                "created":{"<id>":[3,9]},"touched":{"<id>":41},
//                "owners":{"folder_id":[["<id>",41,812,"<uid>"]]},
//                "fields":[["<id>",41,812,{"title":"Joy"}]],
//                "words":{"topics":{"added":{"Hope":{"<id>":41}},
//                                   "removed":{"Joy":{"<id>":3}},
//                                   "order":["<id>",41,812,["Hope"]]}}}}
//     {"delete":{"machine":"<id>","sequence":41,"parts":2,"seen":{"<id>":17}}}
//     {"delete_part":{"machine":"<id>","sequence":41,"part":1,"records":[...]}}
//     {"content":{"columns":[...],"rows":[...]}}
//     {"media":{"path":"images/a.png","size":1234,"root":"<64 hex>",
//               "counter":812,"machine":"<id>"}}
//
// A file is told by its computer and its number, and what one wrote by those,
// its counter and the value. "created" gives each computer's first and last
// create. A delete is named by its first file, each of its parts after it, the
// records as a change file has them (``sync/record_json.hpp``). A field that is
// a table's part holds the SHA-256 of its content. What holds nothing is left
// out, but for an "order" of no words; and so is what follows from the rest: that
// a file's writer had that file, which records a delete names, a record that
// only deletes name, and what the index says.
//
// The lines are in this order of what they are of, and within it by computer
// and number, table and key, SHA-256 or path. A state has one text, so where
// computers hold the same, so do their snapshots; and an edit changes the parts
// it is in and leaves the rest (``part_ends_after``).
//
// A record goes on in further lines where one would be too long. All that is
// said in one piece (a field, a word's marks as far as they fit, the order of a
// list, one part of a delete) was in one change file, so no line is too long
// for a part.
//
// **What is refused.** A snapshot is its writer's word for all in it, and what
// is joined once is there for good. So a state is taken only when it is one
// that change files make, or that two states taken join to: then whatever is
// joined, the state here can be shown, worked on, and written as a snapshot
// that every other computer takes. That a file it holds had seen more than there
// is, or that a create lacks a field, is true of such states, and taken.
//
// Seam: nlohmann/json.

#include "seventhslide/db/sync_bookkeeping.hpp"
#include "seventhslide/sync/replicated_state.hpp"
#include "seventhslide/sync/snapshot_file.hpp"
#include "seventhslide/sync/sync_store.hpp"

#include <compare>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::sync {

namespace detail {

/// What a line is of, in the order of the lines.
enum class LineKind : std::uint8_t { Context, Record, Delete, Content, Media };

/// Where a line is among the lines.
struct LinePlace {
    LineKind kind = LineKind::Context;
    /// A computer, a table, a SHA-256 or a path.
    std::string first;
    /// A record's key.
    std::string second;
    /// A file's number.
    std::int64_t sequence = 0;

    friend auto operator<=>(const LinePlace&, const LinePlace&) = default;
};

}  // namespace detail

/// Writes a state as a snapshot's parts, given one thing at a time in the order
/// of the lines: it holds no more than a part. Out of that order, or with
/// something given twice, it throws ``std::logic_error``.
class SnapshotWriter {
public:
    /// Given each part as it is finished, with its bytes. What it throws stops
    /// the writer.
    using Emit = std::function<void(const SnapshotPartRef& part, std::string_view bytes)>;

    /// Parts are of some ``part_bytes``, 2 at least: of a quarter of that at
    /// least, but for the last and one before a line too long to go with it, and
    /// of twice that at most, but for one that is a single line.
    explicit SnapshotWriter(Emit on_part, std::int64_t part_bytes = k_snapshot_part_bytes);

    void add_context(const FileId& file, const FileCounts& seen);
    void add_record(const RecordId& id, const RecordState& record, const RecordValues& values);
    void add_delete(const FileId& id, const Delete& deleted);
    /// One of ``ReplicatedState::contents``.
    void add_content(std::string_view fingerprint, std::string_view text);
    /// With the version it was declared at.
    void add_media(const db::MediaDigest& media);

    /// Finishes the last part. All of them, for the index.
    [[nodiscard]] std::vector<SnapshotPartRef> finish();

private:
    void begin(detail::LinePlace place);
    void add_line(std::string_view text);
    void end_part();

    Emit emit_;
    std::int64_t part_bytes_;
    std::optional<detail::LinePlace> last_;
    std::string part_;
    std::vector<SnapshotPartRef> parts_;
};

/// Whether a record here names the content ``fingerprint`` as its ``part``, and
/// that content is here.
using HeldContent =
    std::function<bool(const RecordId& id, const std::string& part, const std::string& fingerprint)>;

/// The state of the snapshot whose index says ``label``, one of this build's
/// format and schema. ``part`` gives the bytes of a part, which are checked.
/// A content that ``held`` says is here was checked when it was taken in: it is
/// not parsed again, and is left out. Throws ``DamagedFile`` for a part that is
/// not the one its index names, and ``RefusedFile`` for a state that no computer
/// takes.
[[nodiscard]] ReplicatedState read_snapshot_state(const SnapshotLabel& label,
                                                  const std::function<std::string(const SnapshotPartRef&)>& part,
                                                  const HeldContent& held = {});

}  // namespace seventhslide::sync
