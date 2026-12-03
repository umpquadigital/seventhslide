#pragma once

// Which schedule entry each stack plays now: the playback rules, and nothing
// else. Pure: it reads no clock and no time zone. Its caller turns every
// entry's Starts and Ends into instants first, and says which entries are
// ready (every file they use is here) and what each stack was doing.
//
// The rules, in the order they are applied:
// - An entry is due from its start instant until its end instant. A due
//   entry not ready is passed over.
// - One entry plays on a stack at a time; different stacks play at once.
// - Each stack keeps a position: the entry playing, or the last that played.
// - An entry playing that is no longer due (its end passed, or it was edited
//   out of its time), no longer in the list, or no longer on the stack, is
//   taken off at once.
// - A stack playing nothing plays the next ready entry after its position,
//   in list order. An entry that becomes due while another plays waits for
//   its turn; one that becomes ready while its stack plays nothing plays at
//   once.
// - Loop on: after the last entry the stack goes on from the top.
// - Loop off: each entry plays once each time it becomes due. The stack
//   plays the next ready entry that has not played since it last became due,
//   after its position and then from the top; with none, it clears until
//   there is one. So an entry that became due while a later one played still
//   gets its turn.
//
// When an entry's turn ends otherwise (its steps or its time ran out, its
// file ended, it failed) is the Runner's to know (runner.hpp): it says so by
// leaving the stack's ``playing`` empty.
//
// Seam: plain C++20.

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>

namespace seventhslide::signage {

/// Milliseconds since 1970-01-01 00:00 UTC.
using Instant = std::int64_t;

/// One entry, as planning sees it.
struct PlanEntry {
    std::int64_t id = 0;
    /// The stack it plays on.
    std::string stack_id;
    /// Due from; none is Now.
    std::optional<Instant> starts;
    /// Due until; none is Forever.
    std::optional<Instant> ends;
    /// Until it ends and Forever: once it plays, it never yields its stack.
    bool holds_forever = false;

    [[nodiscard]] bool operator==(const PlanEntry&) const = default;
};

/// ``entry`` is due at ``now``.
[[nodiscard]] bool is_due(const PlanEntry& entry, Instant now) noexcept;

/// What one stack is doing.
struct StackState {
    /// The entry playing, or the last one that played.
    std::optional<std::int64_t> position;
    /// The entry playing; none while the stack is clear.
    std::optional<std::int64_t> playing;
    /// Loop off: the entries that have played since each last became due, by
    /// id, each with when it last began to play.
    std::map<std::int64_t, Instant> played;

    [[nodiscard]] bool operator==(const StackState&) const = default;
};

using StackStates = std::map<std::string, StackState, std::less<>>;

struct PlanInput {
    /// In list order.
    std::span<const PlanEntry> entries;
    Instant now = 0;
    /// The entries whose files are all here, by id.
    std::set<std::int64_t> ready;
    /// The stacks with Loop on.
    std::set<std::string, std::less<>> looping;
    /// What each stack was doing: an entry whose turn ended is no longer
    /// ``playing``.
    StackStates stacks;
};

struct Plan {
    /// What each stack with an entry does now. A stack with no entry left is
    /// not named: it clears.
    StackStates stacks;
    /// When an entry next becomes due or stops being due: plan again then.
    /// None while no entry will.
    std::optional<Instant> next_change;
};

[[nodiscard]] Plan plan(const PlanInput& input);

/// The entries that can never play because another on their stack holds it
/// forever, by id. Once the holder is due, the stack reaches nothing past it
/// in list order, coming round from the top, so an entry is never reached
/// when it becomes due only after the holder has the stack:
/// - an entry after the holder, due no earlier than it;
/// - an entry before it (come round to from the top), due later than it;
/// and no entry between the two, in that order, could have played before
/// the holder is due: one after the holder due earlier than it, or one
/// before it due no later.
[[nodiscard]] std::set<std::int64_t> never_reached(std::span<const PlanEntry> entries);

}  // namespace seventhslide::signage
