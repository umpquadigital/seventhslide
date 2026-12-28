#pragma once

// Snapshots as the computers of a test get them from each other: a state
// written, its index signed, and both read again.

#include "sent_files.hpp"

#include <seventhslide/crypto/sha256.hpp>
#include <seventhslide/crypto/signing.hpp>
#include <seventhslide/db/schema.hpp>
#include <seventhslide/sync/replicated_state.hpp>
#include <seventhslide/sync/snapshot_file.hpp>
#include <seventhslide/sync/snapshot_state.hpp>
#include <seventhslide/sync/state_storage.hpp>

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::test {

struct StateSnapshot {
    sync::SnapshotLabel label;
    /// By name.
    std::map<std::string, std::string> parts;
};

inline const crypto::SigningKey& snapshot_key()
{
    static const auto made = crypto::SigningKey::generate();
    return made;
}

/// The snapshot of ``state`` whose lines ``write`` gives.
template <typename Write>
StateSnapshot snapshot_written(const sync::ReplicatedState& state, std::int64_t part_bytes, const Write& write)
{
    StateSnapshot out;
    sync::SnapshotWriter writer(
        [&out](const sync::SnapshotPartRef& part, std::string_view bytes) {
            out.parts.emplace(part.sha256, std::string(bytes));
        },
        part_bytes);
    write(writer);
    sync::Stamps stamps;
    for (const auto& [machine, count] : state.absorbed) {
        stamps.emplace(sync::FileId{machine, count}, stamp_of({machine, count}));
    }
    out.label.schema = db::k_schema_version;
    out.label.origin = {std::string(32, 'e'), "", "2026-12-25T10:00:00Z"};
    out.label.machine = state.absorbed.begin()->first;
    out.label.counter = state.greatest_counter;
    out.label.files = files_in(state, stamps);
    out.label.parts = writer.finish();
    return out;
}

/// ``state``, whole, as a computer that holds it writes it.
inline StateSnapshot snapshot_of(const sync::ReplicatedState& state,
                                 std::int64_t part_bytes = sync::k_snapshot_part_bytes)
{
    return snapshot_written(state, part_bytes, [&state](sync::SnapshotWriter& writer) {
        for (const auto& [file, seen] : state.contexts) {
            writer.add_context(file, seen);
        }
        for (const auto& [id, record] : state.records) {
            writer.add_record(id, record, state.values.at(id));
        }
        for (const auto& [id, deleted] : state.deletes) {
            writer.add_delete(id, deleted);
        }
        for (const auto& [fingerprint, text] : state.contents) {
            writer.add_content(fingerprint, text);
        }
        for (const auto& [path, media] : state.media) {
            writer.add_media(media);
        }
    });
}

/// ``state`` as ``library`` keeps it in ``storage``.
inline StateSnapshot snapshot_of(sync::StateStorage& storage, const sync::ReplicatedState& state,
                                 const std::string& library)
{
    auto out = snapshot_written(state, sync::k_snapshot_part_bytes,
                                [&](sync::SnapshotWriter& writer) { storage.write(writer, state); });
    out.label.origin.library = library;
    return out;
}

/// What a computer that joins by ``snapshot`` reads, or one that has what ``held``
/// says.
inline sync::ReplicatedState state_in(const StateSnapshot& snapshot, const sync::HeldContent& held = {})
{
    const auto text = write_snapshot_index(snapshot.label, snapshot_key());
    const auto label = sync::read_snapshot_index(snapshot.label.origin.library, snapshot.label.name(),
                                                 snapshot_key().public_key(), text);
    return read_snapshot_state(
        label, [&](const sync::SnapshotPartRef& part) { return snapshot.parts.at(part.sha256); }, held);
}

/// ``state`` but for what no snapshot says: what files were made with of
/// computers it holds none of.
inline sync::ReplicatedState as_in_snapshot(sync::ReplicatedState state)
{
    for (auto& [machine, built_on] : state.built_on) {
        std::erase_if(built_on, [&state](const auto& other) { return !state.absorbed.contains(other.first); });
    }
    return state;
}

/// The lines of ``snapshot``, all its parts' together.
inline std::string lines_of(const StateSnapshot& snapshot)
{
    std::string out;
    for (const auto& part : snapshot.label.parts) {
        out += snapshot.parts.at(part.sha256);
    }
    return out;
}

/// ``snapshot`` had its writer put ``text`` in its one part.
inline StateSnapshot with_lines(const StateSnapshot& snapshot, const std::string& text)
{
    StateSnapshot out{snapshot.label, {}};
    const auto name = crypto::sha256_hex(text);
    out.label.parts = {{name, static_cast<std::int64_t>(text.size())}};
    out.parts.emplace(name, text);
    return out;
}

}  // namespace seventhslide::test
