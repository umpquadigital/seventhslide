#pragma once

// A show playing a signage program's schedule exactly as a signage machine
// does (signage::Runner), on the wall clock: Run schedule on an operator's
// computer, and a signage machine itself.
//
// It is told the schedule (``set_schedule``: the entries, their times in the
// program's time zone, the stacks with Loop on, and which entries are
// ready) and, while it plays, carries the plan out: now, when the plan next
// changes, when a stack steps (``stepped``), when what plays starts or stops
// showing or ends (``playing_changed``), and at least once a minute, as the
// wall clock may be set or the computer wake from sleep. Each is run once,
// after what asks for it has finished.
//
// Seam: Qt Core (the clock, timers). Call on the GUI thread.

#include <seventhslide/model/signage_program.hpp>
#include <seventhslide/session/advance_clock.hpp>
#include <seventhslide/session/session.hpp>
#include <seventhslide/signage/runner.hpp>

#include <QObject>
#include <QString>
#include <QTimeZone>

#include <cstdint>
#include <functional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

class QTimer;

namespace seventhslide::app {

class SchedulePlayer final : public QObject {
    Q_OBJECT

public:
    /// What of its show it plays.
    struct Show {
        session::Session& session;
        /// What times the show's steps (its AdvanceTimer).
        signage::IStepTimer& timer;
        /// What stack ``stack_id`` plays is in trouble
        /// (ShowEngine::program_in_trouble).
        std::function<bool(std::string_view stack_id)> in_trouble;
    };

    /// Plays ``show``'s rundown, the schedule, whose parts outlive it.
    explicit SchedulePlayer(Show show, QObject* parent = nullptr);
    ~SchedulePlayer() override;
    SchedulePlayer(const SchedulePlayer&) = delete;
    SchedulePlayer& operator=(const SchedulePlayer&) = delete;
    SchedulePlayer(SchedulePlayer&&) = delete;
    SchedulePlayer& operator=(SchedulePlayer&&) = delete;

    /// The schedule: ``entries`` (as the rundown has them, by id), their
    /// times read in ``zone``, the stacks with Loop on, and the entries
    /// ``ready`` to play (``signage/plan.hpp``). Playing, it follows at
    /// once.
    void set_schedule(const QTimeZone& zone,
                      const std::vector<model::SignageEntry>& entries,
                      std::set<std::string, std::less<>> looping,
                      std::set<std::int64_t> ready);
    /// Which entries are ready changed: files came, or a source.
    void set_ready(std::set<std::int64_t> ready);

    /// Play from now.
    void start();
    /// Stop: what it played clears, and each stack steps as it did before.
    void stop();
    [[nodiscard]] bool playing() const noexcept { return playing_; }

    /// The show's stacks took ``steps``: a turn may have ended.
    void stepped(const std::vector<session::StackAdvance>& steps);
    /// A video or sound ended, or a page or a source began or stopped
    /// showing: a turn may have ended, or be in trouble.
    void playing_changed();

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
    /// Carry the plan out now, and wake when it next changes.
    void run();
    /// ``run``, once, after what asks for it has finished.
    void run_soon();

    Show show_;
    signage::Runner runner_;
    std::set<std::int64_t> ready_;
    bool playing_ = false;
    bool run_queued_ = false;
    QTimer* wake_ = nullptr;
};

}  // namespace seventhslide::app
