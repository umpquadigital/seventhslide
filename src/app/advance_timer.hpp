#pragma once

// A show's auto-advance on time: its session::AdvanceClock, woken when the
// next step is due.
//
// The clock keeps the deadlines; this reads a monotonic clock for it and
// sleeps until the soonest, so a stack steps on its deadline, not on the
// next poll. Whatever works the show tells it when a stack's settings are
// set or what a stack shows came in by other than a step, and hears every
// step it takes (``stepped``): the operator's StackController, a played
// section (session::SectionPlay) and a schedule playing the show
// (signage::Runner), the last two through session::IStepTimer.
// ShowEngine owns one per show, and follows and presents each step that
// moves what is live.
//
// Seam: Qt Core. Call on the GUI thread.

#include <seventhslide/session/advance_clock.hpp>

#include <QElapsedTimer>
#include <QObject>
#include <QString>

#include <optional>
#include <string_view>
#include <vector>

class QTimer;

namespace seventhslide::session {
class Session;
}

namespace seventhslide::app {

class AdvanceTimer : public QObject, public session::IStepTimer {
    Q_OBJECT

public:
    /// Steps the stacks of ``session``, which must outlive it.
    explicit AdvanceTimer(session::Session& session, QObject* parent = nullptr);

    /// Stack ``stack_id``'s auto-advance was just set
    /// (``AdvanceClock::reset``).
    void settings_set(std::string_view stack_id) override;
    /// What stack ``stack_id`` shows just came in by other than a step
    /// (``AdvanceClock::restart``).
    void came_in(std::string_view stack_id) override;
    /// Which stacks advance may have changed (stacks were removed): sleep
    /// until the next step of those that still do.
    void follow();
    /// How long until the next step, in milliseconds (0 when it is due);
    /// none while no stack advances.
    [[nodiscard]] std::optional<session::AdvanceClock::Ms> next_step_in() const;

signals:
    /// The steps taken at a deadline; never empty.
    void stepped(const std::vector<session::StackAdvance>& steps);
    /// A step failed: why, for the operator. The next is taken a little later.
    void errorOccurred(const QString& message);

private:
    [[nodiscard]] session::AdvanceClock::Ms now() const;
    /// Wake at the clock's next deadline; with none, not at all.
    void arm();
    void on_due();

    session::Session& session_;
    session::AdvanceClock clock_;
    QElapsedTimer steady_;
    QTimer* wake_ = nullptr;
};

} // namespace seventhslide::app
