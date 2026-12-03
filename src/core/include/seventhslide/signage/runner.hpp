#pragma once

// A show's session playing its schedule: the plan (plan.hpp) carried out on
// its stacks, exactly as a signage machine plays it.
//
// The session's open rundown is the schedule: a row per entry, keyed by the
// entry's id, its data as the entry plays (``play_data``), its stack its pin
// or its content's. The Runner is told each entry's times and speed
// (``set_schedule``) and lands each entry the plan picks itself, live
// (``Session::select_service_item``, Land::Live), leaving the operator's
// focus alone. A turn ends when:
// - its steps or its time ran out: the stack's auto-advance, which the
//   Runner sets from the speed (through off), ran out on it (``stepped``);
// - its video or audio ended (``Session::program_media_ended``);
// - it failed: it was in trouble for ``k_fail_ms`` on end, counted from
//   when trouble was first seen, as it landed or after (a file that will
//   not play, a page that does not load, a source that sends nothing);
// - something else was put on its stack;
// - the plan takes it off (its end passed, it was removed or moved).
// A stack the plan leaves with nothing clears.
//
// Its clock is an argument: it is told the time at every call, and says
// when to call next (``Outcome::wake``), so a test runs a week of schedule
// at once. Steps are timed by the show's advance clock, which the Runner
// tells of every entry it lands (IStepTimer); its steps come back through
// ``stepped``. The caller learns a video ended, or trouble began, however
// it can, and runs the Runner then.
//
// An edit applies at once (``set_schedule``, then ``run``): a new end or
// time from now, a new speed from the next step; an entry removed, or moved
// off its stack, is taken off. A stack whose position is removed goes on
// after the entry that stood before it.
//
// Seam: plain C++20.

#include "seventhslide/session/advance_clock.hpp"
#include "seventhslide/session/session.hpp"
#include "seventhslide/signage/plan.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace seventhslide::signage {

/// What times the steps of a show's stacks: its advance clock, however its
/// driver keeps it (session::AdvanceClock).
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

/// When an entry is due and how long it plays: what the Runner needs of an
/// entry beside its row.
struct EntryTiming {
    std::int64_t id = 0;
    std::optional<Instant> starts;
    std::optional<Instant> ends;
    std::int64_t speed_ms = 0;

    [[nodiscard]] bool operator==(const EntryTiming&) const = default;
};

/// Why an entry did not play, or stopped.
enum class EntryProblem {
    /// Due, and a file it uses is not here: passed over.
    NotReady,
    /// It would not play: its turn ended.
    Failed,
};

class Runner {
public:
    /// How long an entry may be in trouble before it fails.
    static constexpr Instant k_fail_ms = 10000;

    /// What the caller knows of the show now.
    struct Probe {
        /// The entries whose files are all here.
        std::set<std::int64_t> ready;
        /// What stack ``stack_id`` plays is in trouble: not playing, not
        /// loaded, sending nothing. Null for never.
        std::function<bool(std::string_view stack_id)> in_trouble;
    };

    struct Outcome {
        /// A stack's content changed: what follows the session follows.
        bool changed = false;
        /// When to run again; none while nothing will change by time alone.
        std::optional<Instant> wake;
    };

    /// Plays ``session``'s rundown, its steps timed by ``timer``. Both must
    /// outlive it.
    Runner(session::Session& session, IStepTimer& timer);

    /// Each entry's times and speed, and the stacks with Loop on. A new
    /// speed of an entry playing applies from its next step. ``run`` next
    /// to follow the rest.
    void set_schedule(std::vector<EntryTiming> timings, std::set<std::string, std::less<>> looping);
    /// The steps the show's advance clock took: an entry whose stack ran out
    /// has ended its turn.
    void stepped(const std::vector<session::StackAdvance>& steps);
    /// End the turns that ended, plan at ``now``, and land or clear what the
    /// plan says.
    Outcome run(Instant now, const Probe& probe);
    /// Clear every stack it plays on, give each the auto-advance it had
    /// before, and forget what it did. True when a stack cleared.
    bool stop();

    /// What each stack is doing.
    [[nodiscard]] const StackStates& states() const noexcept { return states_; }
    /// The entries that did not play, or stopped, by id: one not ready while
    /// it is due and not ready, one that failed until it next plays.
    [[nodiscard]] const std::map<std::int64_t, EntryProblem>& problems() const noexcept
    {
        return problems_;
    }
    /// The schedule as planning sees it, in list order: each entry of the
    /// session's rundown on the stack it plays on, with its times.
    [[nodiscard]] std::vector<PlanEntry> plan_entries() const;

private:
    /// The timing of entry ``id``; null when it has none.
    [[nodiscard]] const EntryTiming* timing(std::int64_t id) const;
    /// Entry ``id``'s row in the rundown; -1 when it has none.
    [[nodiscard]] int row_of(std::int64_t id) const;
    /// How stack ``stack_id`` steps while entry ``id`` of ``item_type``
    /// plays at ``speed_ms``.
    [[nodiscard]] static session::AutoAdvanceState pacing(std::string_view item_type,
                                                          std::int64_t speed_ms);
    /// Whether entry ``id``'s turn on stack ``stack_id`` is over at ``now``.
    [[nodiscard]] bool turn_over(const std::string& stack_id,
                                 std::int64_t id,
                                 Instant now,
                                 const Probe& probe);
    /// Put entry ``id`` live on stack ``stack_id``. False when it has no row.
    bool land(const std::string& stack_id, std::int64_t id);
    void clear(const std::string& stack_id);
    /// The nearest entry before ``id`` as last planned that ``entries`` still
    /// has; none when no entry before it is left.
    [[nodiscard]] std::optional<std::int64_t> kept_before(std::int64_t id,
                                                          std::span<const PlanEntry> entries) const;

    session::Session& session_;
    IStepTimer& timer_;
    std::map<std::int64_t, EntryTiming> timings_;
    std::set<std::string, std::less<>> looping_;
    StackStates states_;
    /// The stacks whose auto-advance ran out since the last run.
    std::set<std::string, std::less<>> ran_out_;
    /// Since when each stack's entry has been in trouble.
    std::map<std::string, Instant, std::less<>> trouble_since_;
    std::map<std::int64_t, EntryProblem> problems_;
    /// The entries in list order, as last planned.
    std::vector<std::int64_t> order_;
    /// Each stack's auto-advance before the Runner first set it.
    std::map<std::string, session::AutoAdvanceState, std::less<>> advance_before_;
};

}  // namespace seventhslide::signage
