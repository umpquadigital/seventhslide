#pragma once

// How often a destination is drawn: the frame rates it can have, their exact
// periods, and the beat everything of one rate ticks on.
//
// Every beat counts from the steady clock's start, so destinations of one
// rate tick together, and one of 30 ticks on every other tick of one of 60:
// what one has had composited, the other can take as it is.
//
// Seam: Qt Core. A BeatTimer is used on its own thread.

#include <QObject>

#include <array>
#include <chrono>

class QTimer;

namespace seventhslide::render {

/// What a destination is drawn at until the operator picks another, and what
/// the operator's previews are drawn at, pictures a second.
inline constexpr double k_default_frame_rate = 30;

/// The frame rates picked from a list, slowest first. Any other from
/// ``k_min_frame_rate`` to ``k_max_frame_rate`` can be typed.
inline constexpr std::array<int, 6> k_frame_rates{15, 24, 25, 30, 50, 60};

/// The slowest a destination can be drawn: a stream's sound goes out with its
/// pictures, and a slide shows at the next one.
inline constexpr double k_min_frame_rate = 5;
inline constexpr double k_max_frame_rate = 120;

/// Whether a destination can be drawn at ``rate``.
[[nodiscard]] bool is_frame_rate(double rate) noexcept;

/// ``rate`` as it is kept: to three places.
[[nodiscard]] double kept_frame_rate(double rate) noexcept;

/// How long one picture of ``rate`` (``util::frame_ratio``, so 29.97 is
/// NTSC's exactly) lasts, to a few nanoseconds: twice what one of twice the
/// rate does, exactly, so that the beats of 15, 30 and 60, or 25 and 50,
/// never part.
[[nodiscard]] std::chrono::nanoseconds frame_period(double rate) noexcept;

/// How often web pages are drawn for destinations the fastest of which has
/// ``fastest`` a picture: as often, or twice as often while that is under 30 a
/// second.
[[nodiscard]] std::chrono::nanoseconds source_period_for(std::chrono::nanoseconds fastest) noexcept;

/// The first tick after ``now`` (since the clock's start) of a beat every
/// ``period`` from that start: destinations of one period tick together, so
/// they can share a composite.
[[nodiscard]] std::chrono::steady_clock::time_point next_beat(
    std::chrono::steady_clock::time_point now, std::chrono::nanoseconds period) noexcept;

/// When what ticks every ``period`` ticks next, its tick due at ``due``
/// having come at ``now``: a period after it was due, so what each is late by
/// never adds up. A whole period behind or more, it goes on at the beat's
/// next tick (``next_beat``) rather than make up for what it missed.
[[nodiscard]] std::chrono::steady_clock::time_point next_tick_due(
    std::chrono::steady_clock::time_point due, std::chrono::nanoseconds period,
    std::chrono::steady_clock::time_point now) noexcept;

/// Ticks on the beat of its period, without drift, while started.
class BeatTimer final : public QObject {
    Q_OBJECT

public:
    explicit BeatTimer(QObject* parent = nullptr);

    /// Tick every ``period``. Started, it goes on at the new beat's next tick.
    void set_period(std::chrono::nanoseconds period);
    [[nodiscard]] std::chrono::nanoseconds period() const noexcept { return period_; }

    /// Tick from the beat's next tick on. Started already, it goes on as it is.
    void start();
    void stop();
    [[nodiscard]] bool is_active() const;

signals:
    /// The next tick is set already, so a ``stop`` this leads to is kept.
    void tick();

private:
    /// Set the timer, which takes whole milliseconds, for ``due_``: at it or
    /// just after, never before.
    void arm();

    QTimer* timer_ = nullptr;
    std::chrono::nanoseconds period_ = frame_period(k_default_frame_rate);
    std::chrono::steady_clock::time_point due_;
};

}  // namespace seventhslide::render
