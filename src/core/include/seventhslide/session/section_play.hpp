#pragma once

// A service's sections played as a whole (a divider's play button): the rows
// under the divider, one after another, each landed live on its own stack
// as a double-click on it would, the operator's focus left alone.
//
// What the divider keeps (model::Section) paces it. An item's slides each
// show for the section's time, through its stack's own auto-advance, and the
// item is done when that runs out on it: a one-slide item (a picture, a web
// page, a live source) shows for the time once. A video or sound that stops
// at its end plays to it (Session::program_media_ended); one that loops, or
// whose item waits to be played, shows for the time like a picture. A video
// starts even where videos sent live wait for Play (Land::Section): the
// section's Play started it.
//
// After the last item the section starts again (``loop``), the next section
// that has anything to play does (``play_next``), or it stops, its last item
// still showing. A next section that plays already is left to play on. What
// an earlier item put on another stack stays: music plays on until it ends,
// is cleared or is replaced.
//
// An item's actions run each time it is played. The divider's run as its
// section begins, not on each loop. A section started by an action runs no
// actions, and is left alone if it already plays. A row that an item's action
// played is passed over until the section starts again, and one that the
// divider's played for as long as the section plays.
//
// Sections play side by side (pictures on one stack, music on another). A
// section stops when its item is no longer what its stack shows (the
// operator, or another section, put something else there, or cleared it),
// when its stack's auto-advance is set by anyone else, when its item or its
// divider leaves the service, or when its item moves to another section. A
// section that stops leaves what it showed, and switches off the pacing it
// set, so whatever is put there next is not paced by it.
//
// Steps are timed by the show's advance clock (IStepTimer). ``stepped``
// only notes which stacks ran out; ``check`` acts on them, and on media
// that ended, so the caller runs it after each change, once the change is
// done.
//
// Seam: plain C++20.

#include "seventhslide/session/advance_clock.hpp"
#include "seventhslide/session/session.hpp"

#include <cstdint>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace seventhslide::session {

class SectionPlay {
public:
    /// Plays sections of ``session``, timed by ``timer``; both must outlive it.
    SectionPlay(Session& session, IStepTimer& timer);

    /// Play the section under divider ``divider_id`` from its first item that
    /// lands, from the start again if it plays. False when there is no such
    /// divider or nothing under it lands; a section that played then stops.
    bool start(std::int64_t divider_id, Actions actions = Actions::Run);
    /// Stop the section under ``divider_id``, if it plays.
    void stop(std::int64_t divider_id);
    /// The dividers whose sections play, in the order they started.
    [[nodiscard]] std::vector<std::int64_t> playing() const;

    /// The show's advance clock took these steps: note the stacks that ran
    /// out.
    void stepped(const std::vector<StackAdvance>& steps);
    /// Nothing plays and no section is asked for, so ``check`` has nothing to
    /// do.
    [[nodiscard]] bool idle() const;
    /// Go on from each item that is done, stop each section that no longer
    /// holds its stack, and play those that actions asked for. True when
    /// anything changed.
    bool check();

private:
    struct Run {
        /// The divider of the section it plays.
        std::int64_t divider_id = 0;
        /// The item it plays, and the stack that shows it.
        std::int64_t item_id = 0;
        std::string stack_id;
        /// The auto-advance it set on that stack.
        AutoAdvanceState pace;
        /// The item is video or sound that plays to its end.
        bool to_end = false;
        Actions actions = Actions::Run;
        /// What the divider's actions played as the section began.
        std::vector<std::int64_t> played_by_divider;
        /// What its items' actions played since the section last started.
        std::vector<std::int64_t> played;
    };

    /// Land ``row`` for ``run``, in the section under ``divider_row``.
    /// False when it does not land on a stack that keeps it as its row.
    bool land(Run& run, int row, int divider_row);
    /// Land the first row of ``rows`` that lands, for ``run``, passing over
    /// those that actions played.
    bool land_first(Run& run, std::span<const int> rows, int divider_row);
    /// ``run``'s item is done: play its section's next item, or the next
    /// section's first. False when there is none.
    bool go_on(Run& run, int row, int divider_row);
    /// ``run`` stops: the pacing it set on its stack goes off, unless
    /// another section now holds that stack.
    void end(const Run& run);
    /// ``run``'s stack is still paced as it set it (or ran out of it).
    [[nodiscard]] bool paced(const Run& run) const;
    /// ``run``'s item is done.
    [[nodiscard]] bool done(const Run& run) const;
    /// The row of the divider over ``row``; -1 for none.
    [[nodiscard]] int divider_over(int row) const;
    /// The rows under the divider at ``divider_row``, in order.
    [[nodiscard]] std::vector<int> rows_under(int divider_row) const;

    Session& session_;
    IStepTimer& timer_;
    std::vector<Run> runs_;
    /// Stacks whose auto-advance ran out since the last ``check``.
    std::set<std::string, std::less<>> ran_out_;
};

} // namespace seventhslide::session
