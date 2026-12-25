#pragma once

// A show playing a signage program's schedule exactly as a signage machine
// does (signage::Runner), on the wall clock: Run schedule on an operator's
// computer, and a signage machine itself.
//
// It is told the schedule (``set_schedule``: the program whose stacks loop or
// not, the entries, their times in its time zone, and which entries are
// ready) and, while it plays, carries the plan out: now, when the plan next
// changes, when its show's stacks step, when what plays there starts or stops
// showing or ends, and at least once a minute, as the wall clock may be set or
// the computer wake from sleep. Each is run once, after what asks for it has
// finished.
//
// Seam: Qt Core (the clock, timers). Call on the GUI thread.

#include <seventhslide/model/signage_program.hpp>
#include <seventhslide/session/advance_clock.hpp>
#include <seventhslide/signage/runner.hpp>

#include <QObject>
#include <QString>
#include <QTimeZone>

#include <cstdint>
#include <set>
#include <vector>

class QTimer;

namespace seventhslide::app {

class ShowEngine;

class SchedulePlayer final : public QObject {
    Q_OBJECT

public:
    /// Plays the rundown of ``engine``'s show, the schedule. ``engine``
    /// outlives it.
    explicit SchedulePlayer(ShowEngine& engine, QObject* parent = nullptr);

    /// The schedule: ``entries`` (as the rundown has them, by id), their
    /// times read in ``zone``, and the entries ``ready`` to play
    /// (``signage/plan.hpp``). Of ``program`` only its stacks' Loop is read:
    /// its entries are given apart, as they play here. Playing, it follows
    /// at once.
    void set_schedule(const model::SignageProgram& program,
                      const QTimeZone& zone,
                      const std::vector<model::SignageEntry>& entries,
                      std::set<std::int64_t> ready);
    /// The entries ready to play, as files came or went. The same ones
    /// again change nothing.
    void set_ready(std::set<std::int64_t> ready);

    /// Play from now.
    void start();
    /// Stop: what it played clears, and each stack steps as it did before.
    void stop();
    [[nodiscard]] bool playing() const noexcept { return playing_; }

    [[nodiscard]] const signage::Runner& runner() const noexcept { return runner_; }

signals:
    /// What plays changed, and with it the stacks' auto-advance: the show
    /// follows it.
    void liveChanged();
    /// The plan was carried out: what plays, and what did not, may differ.
    void ran();
    /// The plan could not be carried out: why, for the operator. It is tried
    /// again within the minute.
    void errorOccurred(const QString& message);

private:
    /// The show's stacks took ``steps``: a turn may have ended.
    void stepped(const std::vector<session::StackAdvance>& steps);
    /// A video or sound ended, or a page or a source began or stopped
    /// showing: a turn may have ended, or be in trouble.
    void playing_changed();
    /// Carry the plan out now, and wake when it next changes.
    void run();
    /// ``run``, once, after what asks for it has finished.
    void run_soon();

    ShowEngine& engine_;
    signage::Runner runner_;
    std::set<std::int64_t> ready_;
    bool playing_ = false;
    bool run_queued_ = false;
    QTimer* wake_ = nullptr;
};

}  // namespace seventhslide::app
