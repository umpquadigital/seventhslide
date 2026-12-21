#include "seventhslide/signage/runner.hpp"

#include "seventhslide/model/content.hpp"
#include "seventhslide/signage/schedule.hpp"

#include <algorithm>
#include <utility>

namespace seventhslide::signage {

Runner::Runner(session::Session& session, session::IStepTimer& timer)
    : session_(session)
    , timer_(timer)
{
}

void Runner::set_schedule(std::vector<EntryTiming> timings,
                          std::set<std::string, std::less<>> looping)
{
    std::map<std::int64_t, EntryTiming> next;
    for (auto& t : timings) {
        next.insert_or_assign(t.id, std::move(t));
    }
    looping_ = std::move(looping);
    // An entry playing keeps the step it is on: a new speed counts from its
    // next. One that starts or stops stepping steps from now.
    for (const auto& [stack_id, state] : states_) {
        if (!state.playing) {
            continue;
        }
        const auto was = timings_.find(*state.playing);
        const auto now = next.find(*state.playing);
        const auto row = row_of(*state.playing);
        if (was == timings_.end() || now == next.end() || row < 0
            || was->second.speed_ms == now->second.speed_ms) {
            continue;
        }
        const auto& type = session_.service_items()[static_cast<std::size_t>(row)].item_type;
        const auto pace = pacing(type, now->second.speed_ms);
        const bool was_on = session_.auto_advance(stack_id).enabled;
        session_.set_auto_advance(stack_id, pace);
        if (was_on != pace.enabled) {
            timer_.settings_set(stack_id);
        }
    }
    timings_ = std::move(next);
}

void Runner::stepped(const std::vector<session::StackAdvance>& steps)
{
    for (const auto& step : steps) {
        const auto it = states_.find(step.stack_id);
        if (it == states_.end() || !it->second.playing) {
            continue;
        }
        if (step.tick.exhausted) {
            ran_out_.insert(step.stack_id);
        }
    }
}

const EntryTiming* Runner::timing(std::int64_t id) const
{
    const auto it = timings_.find(id);
    return it == timings_.end() ? nullptr : &it->second;
}

int Runner::row_of(std::int64_t id) const
{
    const auto& rows = session_.service_items();
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].item_id == id) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

std::vector<PlanEntry> Runner::plan_entries() const
{
    std::vector<PlanEntry> out;
    for (const auto& row : session_.service_items()) {
        const auto* t = row.item_id ? timing(*row.item_id) : nullptr;
        if (t == nullptr || !pace_of(row.item_type)) {
            continue;
        }
        PlanEntry e;
        e.id = t->id;
        e.stack_id = session_.resolve_planned_stack(row.item_type, model::service_item_stack_id(row));
        e.starts = t->starts;
        e.ends = t->ends;
        e.holds_forever = holds_forever(row.item_type, t->speed_ms, t->ends.has_value());
        out.push_back(std::move(e));
    }
    return out;
}

session::AutoAdvanceState Runner::pacing(std::string_view item_type, std::int64_t speed_ms)
{
    // Each step (or the whole of what has none) shows for the speed; the
    // stack runs out after the last, and that is the end of the turn.
    session::AutoAdvanceState state;
    state.enabled = speed_ms > 0 && pace_of(item_type).has_value();
    state.interval_ms = static_cast<int>(std::clamp<std::int64_t>(speed_ms, k_min_speed_ms,
                                                                  k_max_speed_ms));
    return state;
}

bool Runner::turn_over(const std::string& stack_id,
                       std::int64_t id,
                       Instant now,
                       const Probe& probe)
{
    const auto row = row_of(id);
    if (row < 0) {
        // Gone from the schedule: the plan takes it off.
        return false;
    }
    if (ran_out_.contains(stack_id) || session_.service_item_index_on(stack_id) != row) {
        return true;
    }
    const auto& type = session_.service_items()[static_cast<std::size_t>(row)].item_type;
    const auto* t = timing(id);
    if (pace_of(type) == Pace::Media && t != nullptr && t->speed_ms == 0
        && session_.program_media_ended(stack_id)) {
        return true;
    }
    if (probe.in_trouble && probe.in_trouble(stack_id)) {
        const auto since = trouble_since_.try_emplace(stack_id, now).first->second;
        if (now - since >= k_fail_ms) {
            problems_.insert_or_assign(id, EntryProblem::Failed);
            return true;
        }
        return false;
    }
    trouble_since_.erase(stack_id);
    return false;
}

bool Runner::land(const std::string& stack_id, std::int64_t id)
{
    const auto row = row_of(id);
    const auto* t = timing(id);
    if (row < 0 || t == nullptr) {
        return false;
    }
    if (!session_.select_service_item(row, false, session::Land::Live)) {
        return false;
    }
    const auto& type = session_.service_items()[static_cast<std::size_t>(row)].item_type;
    advance_before_.try_emplace(stack_id, session_.auto_advance(stack_id));
    session_.set_auto_advance(stack_id, pacing(type, t->speed_ms));
    timer_.came_in(stack_id);
    trouble_since_.erase(stack_id);
    if (const auto it = problems_.find(id); it != problems_.end() && it->second == EntryProblem::Failed) {
        problems_.erase(it);
    }
    return true;
}

void Runner::clear(const std::string& stack_id)
{
    (void)session_.clear_stack(stack_id);
    session_.set_auto_advance(stack_id, {});
    timer_.settings_set(stack_id);
    trouble_since_.erase(stack_id);
}

Runner::Outcome Runner::run(Instant now, const Probe& probe)
{
    Outcome out;
    // What each stack shows, and the stacks whose turn ended: an entry that
    // plays again at once (alone on a stack with Loop on) lands anew.
    std::map<std::string, std::optional<std::int64_t>, std::less<>> shown;
    std::set<std::string, std::less<>> ended;
    for (auto& [stack_id, state] : states_) {
        shown.emplace(stack_id, state.playing);
        if (state.playing && turn_over(stack_id, *state.playing, now, probe)) {
            state.playing.reset();
            trouble_since_.erase(stack_id);
            ended.insert(stack_id);
        }
    }
    ran_out_.clear();

    const auto entries = plan_entries();
    // A stack whose position was removed goes on after the entry that stood
    // before it, as though it were still there.
    for (auto& [stack_id, state] : states_) {
        if (state.position
            && std::ranges::find(entries, *state.position, &PlanEntry::id) == entries.end()) {
            state.position = kept_before(*state.position, entries);
        }
    }
    order_.clear();
    for (const auto& e : entries) {
        order_.push_back(e.id);
    }
    PlanInput input;
    input.entries = entries;
    input.now = now;
    input.ready = probe.ready;
    input.looping = looping_;
    input.stacks = states_;
    auto planned = plan(input);

    // What each stack showed and what it plays now: what differs, or what
    // plays again after its turn ended, lands; a stack left with nothing
    // clears.
    std::set<std::string, std::less<>> stacks;
    for (const auto& [id, was] : shown) {
        stacks.insert(id);
    }
    for (const auto& [id, state] : planned.stacks) {
        stacks.insert(id);
    }
    for (const auto& stack_id : stacks) {
        const auto before = shown.find(stack_id);
        const auto after = planned.stacks.find(stack_id);
        const auto was = before == shown.end() ? std::nullopt : before->second;
        const auto is = after == planned.stacks.end() ? std::nullopt : after->second.playing;
        if ((was == is && !(is && ended.contains(stack_id))) || (!was && !is)) {
            continue;
        }
        out.changed = true;
        if (is && land(stack_id, *is)) {
            continue;
        }
        if (is) {
            // Planned, and its row would not play: as good as failed.
            problems_.insert_or_assign(*is, EntryProblem::Failed);
            after->second.playing.reset();
        }
        if (was) {
            clear(stack_id);
        }
    }
    states_ = std::move(planned.stacks);
    // Trouble counts from when it is first seen: for what just landed, from
    // now (a page still loading, a file still opening).
    for (const auto& [stack_id, state] : states_) {
        if (state.playing && probe.in_trouble && probe.in_trouble(stack_id)) {
            trouble_since_.try_emplace(stack_id, now);
        } else {
            trouble_since_.erase(stack_id);
        }
    }

    for (const auto& e : entries) {
        const bool passed_over = is_due(e, now) && !probe.ready.contains(e.id);
        const auto it = problems_.find(e.id);
        if (passed_over) {
            problems_.insert_or_assign(e.id, EntryProblem::NotReady);
        } else if (it != problems_.end() && it->second == EntryProblem::NotReady) {
            problems_.erase(it);
        }
    }
    std::erase_if(problems_, [&](const auto& p) {
        return std::ranges::find(entries, p.first, &PlanEntry::id) == entries.end();
    });

    out.wake = planned.next_change;
    for (const auto& [stack_id, since] : trouble_since_) {
        const auto due = since + k_fail_ms;
        if (!out.wake || due < *out.wake) {
            out.wake = due;
        }
    }
    return out;
}

std::optional<std::int64_t> Runner::kept_before(std::int64_t id,
                                                std::span<const PlanEntry> entries) const
{
    const auto at = std::ranges::find(order_, id);
    for (auto it = at; it != order_.begin();) {
        --it;
        if (std::ranges::find(entries, *it, &PlanEntry::id) != entries.end()) {
            return *it;
        }
    }
    return std::nullopt;
}

bool Runner::stop()
{
    bool cleared = false;
    for (const auto& [stack_id, state] : states_) {
        if (state.playing) {
            (void)session_.clear_stack(stack_id);
            cleared = true;
        }
    }
    // Each stack it stepped steps again as it did before.
    for (const auto& [stack_id, before] : advance_before_) {
        session_.set_auto_advance(stack_id, before);
        timer_.settings_set(stack_id);
    }
    advance_before_.clear();
    order_.clear();
    states_.clear();
    ran_out_.clear();
    trouble_since_.clear();
    problems_.clear();
    return cleared;
}

}  // namespace seventhslide::signage
