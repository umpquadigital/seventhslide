#pragma once

// What holds of every replicated state (``sync/replicated_state.hpp``), of
// whatever it was joined.

#include <catch2/catch_test_macros.hpp>

#include <seventhslide/db/sync_tables.hpp>
#include <seventhslide/sync/replicated_state.hpp>
#include <seventhslide/sync/state_rules.hpp>

#include <algorithm>

namespace seventhslide::test {

/// Checks that the parts of ``state``, all of it read, hold together, and that
/// the rules can judge it.
inline void check_whole(const sync::ReplicatedState& state)
{
    CHECK(std::ranges::equal(state.absorbed, state.built_on, {}, [](const auto& a) { return a.first; },
                             [](const auto& b) { return b.first; }));
    const auto counted = [&state](const sync::FileCounts& files) {
        return std::ranges::all_of(
            files, [&state](const auto& f) { return f.second <= sync::count_of(state.absorbed, f.first); });
    };
    CHECK(std::ranges::equal(state.records, state.values, {}, [](const auto& r) { return r.first; },
                             [](const auto& v) { return v.first; }));
    for (const auto& [id, record] : state.records) {
        INFO(id.table << " " << id.key);
        CHECK_FALSE(record == sync::RecordState{});
        CHECK(counted(record.last_creates));
        CHECK(counted(record.touches));
        for (const auto& [machine, sequence] : record.last_creates) {
            CHECK(state.contexts.contains({machine, sequence}));
            CHECK(sync::count_of(record.first_creates, machine) >= 1);
            CHECK(sync::count_of(record.first_creates, machine) <= sequence);
            CHECK(sync::count_of(record.touches, machine) >= sequence);
        }
        for (const auto& [field, writes] : record.owners) {
            for (const auto& [machine, write] : writes) {
                CHECK(write.by.file.machine == machine);
                CHECK(state.contexts.contains(write.by.file));
                CHECK(saw(state.absorbed, write.by.file));
            }
        }
        for (const auto& [deleted, number] : record.deleted_by) {
            CHECK(state.deletes.at(deleted).parts_here.at(number).records.contains(id));
        }
    }
    for (const auto& [id, values] : state.values) {
        const auto& touches = state.records.at(id).touches;
        for (const auto& [field, list] : values.words) {
            INFO(id.table << " " << id.key << " " << field);
            for (const auto& [word, marks] : list.words) {
                for (const auto& [machine, sequence] : marks.added) {
                    CHECK(sync::saw(touches, {machine, sequence}));
                }
            }
            CHECK((!list.order || saw(touches, list.order->by.file)));
        }
        for (const auto& [field, write] : values.fields) {
            INFO(id.table << " " << id.key << " " << field);
            CHECK(saw(state.absorbed, write.by.file));
            CHECK(saw(touches, write.by.file));
            CHECK((!db::keeps_both(id.table, field) || state.contexts.contains(write.by.file)));
        }
    }
    for (const auto& [id, deleted] : state.deletes) {
        INFO("deleted by " << id.machine << " " << id.sequence);
        CHECK_FALSE(deleted.parts_here.empty());
        for (const auto& [number, part] : deleted.parts_here) {
            CHECK(number >= 1);
            CHECK(number <= deleted.parts);
            CHECK(part.file == sync::FileId{id.machine, id.sequence + number - 1});
            CHECK(state.contexts.contains(part.file));
            CHECK(saw(state.absorbed, part.file));
            for (const auto& [record, ties] : part.records) {
                const auto named = state.records.at(record).deleted_by.find(id);
                REQUIRE(named != state.records.at(record).deleted_by.end());
                CHECK(named->second <= number);
            }
        }
    }
    CHECK(view_of(state).records.size() == state.records.size());
}

}  // namespace seventhslide::test
