#pragma once

// When each advancing stack of a session next moves. Seam: plain C++20.
//
// A stack whose auto-advance is on (Session::auto_advance) steps once each
// interval, and the time of what came in counts from the end of its
// transition (Session::transition_ms_on): a five-second slide is five
// seconds at full strength. The clock keeps each stack's deadline and runs
// the steps that are due. It reads no clock of its own: times are
// milliseconds on a steady clock its driver reads, so a change to the wall
// clock neither moves a slide early nor holds it, and a test runs hours of
// slides at once.
//
// One clock per show, which whatever works the show drives: the operator's
// StackController, or a schedule playing the show.

#include "seventhslide/session/auto_advance.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::session {

class Session;

/// One stack's step at its deadline.
struct StackAdvance {
    std::string stack_id;
    AdvanceTick tick;

    [[nodiscard]] bool operator==(const StackAdvance&) const noexcept = default;
};

/// What times the steps of a show's stacks: its advance clock, however its
/// driver keeps it (AdvanceClock). Whatever lands items on the stacks (a
/// played section, a schedule) tells it so.
class IStepTimer {
public:
    IStepTimer() = default;
    virtual ~IStepTimer() = default;
    IStepTimer(const IStepTimer&) = delete;
    IStepTimer& operator=(const IStepTimer&) = delete;
    IStepTimer(IStepTimer&&) = delete;
    IStepTimer& operator=(IStepTimer&&) = delete;

    /// Stack ``stack_id``'s auto-advance was just set
    /// (``AdvanceClock::reset``).
    virtual void settings_set(std::string_view stack_id) = 0;
    /// What stack ``stack_id`` shows just came in by other than a step
    /// (``AdvanceClock::restart``).
    virtual void came_in(std::string_view stack_id) = 0;
};

class AdvanceClock {
public:
    /// Milliseconds on the driver's steady clock.
    using Ms = std::int64_t;

    /// Stack ``stack_id``'s auto-advance was set at ``now``: advancing, it
    /// next steps one interval from now, never early against a deadline
    /// kept for the settings before; not advancing, it has no deadline.
    void reset(const Session& session, std::string_view stack_id, Ms now);
    /// What stack ``stack_id`` shows came in at ``now`` by other than a step
    /// (a take): advancing, it has its whole interval from the end of its
    /// transition.
    void restart(const Session& session, std::string_view stack_id, Ms now);
    /// Step every advancing stack whose deadline has come by ``now``, in
    /// ``Session::advancing_stack_ids`` order, and set when each next moves:
    /// one that moved, from the end of what came in. One that ran out has
    /// no deadline (the session switched it off), nor has one no longer
    /// advancing; one advancing with none yet counts from now.
    [[nodiscard]] std::vector<StackAdvance> run(Session& session, Ms now);
    /// When the next step is due: the soonest deadline of a stack still
    /// advancing. None while no stack is.
    [[nodiscard]] std::optional<Ms> next_due(const Session& session) const;

private:
    /// Stack ``stack_id`` advances: it steps ``after_ms`` plus its interval
    /// from ``now``.
    void schedule(const Session& session, std::string_view stack_id, Ms now, int after_ms);

    /// When each stack next steps, by stack id.
    std::map<std::string, Ms, std::less<>> due_;
};

} // namespace seventhslide::session
