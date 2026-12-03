#include "seventhslide/session/advance_clock.hpp"

#include "seventhslide/session/session.hpp"

#include <algorithm>

namespace seventhslide::session {

void AdvanceClock::schedule(const Session& session, std::string_view stack_id, Ms now, int after_ms)
{
    const auto state = session.auto_advance(stack_id);
    if (!state.enabled) {
        if (const auto it = due_.find(stack_id); it != due_.end()) {
            due_.erase(it);
        }
        return;
    }
    due_.insert_or_assign(std::string(stack_id), now + after_ms + state.interval_ms);
}

void AdvanceClock::reset(const Session& session, std::string_view stack_id, Ms now)
{
    schedule(session, stack_id, now, 0);
}

void AdvanceClock::restart(const Session& session, std::string_view stack_id, Ms now)
{
    schedule(session, stack_id, now, session.transition_ms_on(stack_id));
}

std::vector<StackAdvance> AdvanceClock::run(Session& session, Ms now)
{
    const auto advancing = session.advancing_stack_ids();
    std::erase_if(due_, [&](const auto& entry) {
        return std::ranges::find(advancing, entry.first) == advancing.end();
    });
    std::vector<StackAdvance> steps;
    for (const auto& id : advancing) {
        const auto due = due_.find(id);
        if (due == due_.end()) {
            schedule(session, id, now, 0);
            continue;
        }
        if (now < due->second) {
            continue;
        }
        const auto tick = session.tick_auto_advance(id);
        // What came in has its whole interval from the end of its
        // transition. A stack that ran out is switched off: no deadline.
        schedule(session, id, now, tick.did_advance ? session.transition_ms_on(id) : 0);
        steps.push_back({id, tick});
    }
    return steps;
}

std::optional<AdvanceClock::Ms> AdvanceClock::next_due(const Session& session) const
{
    std::optional<Ms> soonest;
    for (const auto& [id, due] : due_) {
        if (session.auto_advance(id).enabled && (!soonest || due < *soonest)) {
            soonest = due;
        }
    }
    return soonest;
}

} // namespace seventhslide::session
