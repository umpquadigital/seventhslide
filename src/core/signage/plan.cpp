#include "seventhslide/signage/plan.hpp"

#include <algorithm>
#include <string_view>
#include <vector>

namespace seventhslide::signage {
namespace {

/// ``a`` begins no later than ``b``: none (Now) is before every instant.
[[nodiscard]] bool starts_before(const std::optional<Instant>& a, const std::optional<Instant>& b)
{
    if (!a) {
        return b.has_value();
    }
    return b && *a < *b;
}

/// The entry with ``id``; null when there is none.
[[nodiscard]] const PlanEntry* find(std::span<const PlanEntry> entries, std::int64_t id)
{
    const auto it = std::ranges::find(entries, id, &PlanEntry::id);
    return it == entries.end() ? nullptr : &*it;
}

/// The entry stack ``stack_id`` plays next after ``state``'s position; none
/// when no entry may play.
[[nodiscard]] std::optional<std::int64_t> choose(const PlanInput& input,
                                                 std::string_view stack_id,
                                                 const StackState& state)
{
    const bool loops = input.looping.contains(stack_id);
    const auto may_play = [&](const PlanEntry& e) {
        return e.stack_id == stack_id && is_due(e, input.now) && input.ready.contains(e.id)
               && (loops || !state.played.contains(e.id));
    };
    const auto n = input.entries.size();
    std::size_t from = 0;
    if (state.position) {
        const auto it = std::ranges::find(input.entries, *state.position, &PlanEntry::id);
        if (it != input.entries.end()) {
            from = static_cast<std::size_t>(it - input.entries.begin()) + 1;
        }
    }
    // After the position, then from the top: the position itself comes last.
    for (std::size_t k = 0; k < n; ++k) {
        const auto& e = input.entries[(from + k) % n];
        if (may_play(e)) {
            return e.id;
        }
    }
    return std::nullopt;
}

}  // namespace

bool is_due(const PlanEntry& entry, Instant now) noexcept
{
    return (!entry.starts || *entry.starts <= now) && (!entry.ends || now < *entry.ends);
}

Plan plan(const PlanInput& input)
{
    Plan out;
    std::vector<std::string> stacks;
    for (const auto& e : input.entries) {
        if (std::ranges::find(stacks, e.stack_id) == stacks.end()) {
            stacks.push_back(e.stack_id);
        }
    }
    for (const auto& stack_id : stacks) {
        StackState state;
        if (const auto it = input.stacks.find(stack_id); it != input.stacks.end()) {
            state = it->second;
        }
        // An entry has played since it became due only while it stays due,
        // and only if it began to play after its start: one edited to start
        // later than it played has become due again.
        std::erase_if(state.played, [&](const auto& kept) {
            const auto* e = find(input.entries, kept.first);
            return e == nullptr || e->stack_id != stack_id || !is_due(*e, input.now)
                   || (e->starts && *e->starts > kept.second);
        });
        if (state.playing) {
            const auto* e = find(input.entries, *state.playing);
            if (e == nullptr || e->stack_id != stack_id || !is_due(*e, input.now)) {
                state.playing.reset();
            }
        }
        if (!state.playing) {
            if (const auto next = choose(input, stack_id, state)) {
                state.playing = next;
                state.position = next;
                state.played.insert_or_assign(*next, input.now);
            }
        }
        out.stacks.emplace(stack_id, std::move(state));
    }
    for (const auto& e : input.entries) {
        for (const auto& at : {e.starts, e.ends}) {
            if (at && *at > input.now && (!out.next_change || *at < *out.next_change)) {
                out.next_change = *at;
            }
        }
    }
    return out;
}

std::set<std::int64_t> never_reached(std::span<const PlanEntry> entries)
{
    std::set<std::int64_t> out;
    const auto n = entries.size();
    for (std::size_t b = 0; b < n; ++b) {
        const auto& holder = entries[b];
        if (!holder.holds_forever) {
            continue;
        }
        // In the order the stack looks for its next entry after the holder:
        // down the list, then from the top. An entry that could have played
        // before the holder is due may leave the stack's position past it,
        // so the stack may come to what follows that entry first; nothing
        // from there on is certain.
        for (std::size_t k = 1; k < n; ++k) {
            const auto z = (b + k) % n;
            const auto& other = entries[z];
            if (other.stack_id != holder.stack_id) {
                continue;
            }
            const bool comes_round = z < b;
            const bool earlier = comes_round ? !starts_before(holder.starts, other.starts)
                                             : starts_before(other.starts, holder.starts);
            if (earlier) {
                break;
            }
            out.insert(other.id);
        }
    }
    return out;
}

}  // namespace seventhslide::signage
