#pragma once

// A live picture and sound read through FFmpeg as they arrive: a capture
// device (V4L2, DirectShow, AVFoundation through libavdevice), and FFmpeg's
// own test sources (lavfi) for the tests. Read on a thread of its own; the
// latest picture is kept and the sound pushed to a StreamSource. An input
// that cannot be opened, or that stops, is tried again every two seconds
// until it is back. A capture device given by its name is looked for on
// that thread before each try, so the window's thread never lists devices.
// Reading is paced by the input's own timestamps, so an input that runs
// faster than real time (a test source) does not flood; one that arrives in
// real time (a device, a network stream) is never held back behind the time
// it arrives.
// Seam: FFmpeg, Qt Gui (the pictures are QImages).

#include <seventhslide/audio/stream_source.hpp>

#include <QImage>
#include <QSize>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace seventhslide::app {

/// A capture device on this computer, as FFmpeg lists it.
struct CaptureDevice {
    /// What it calls itself ("HD Pro Webcam C920"); a second of the same
    /// name has " (2)" after it, the one in the later port (the same one
    /// each time while both stay where they are).
    std::string name;
    /// What FFmpeg opens: ``/dev/video0``; DirectShow's and AVFoundation's
    /// own names.
    std::string url;
    /// What FFmpeg is told as it opens it: on macOS the frame rate the
    /// device runs at, as avfoundation otherwise asks for 29.97 and will
    /// not open a camera that has no such rate.
    std::map<std::string, std::string> options;
};

/// A device as listed, before two of the same name are told apart.
struct ListedDevice {
    CaptureDevice device;
    /// What tells it from another of its name, the same from one start to
    /// the next: where it is plugged in.
    std::string order;
};

/// Two devices of the same name told apart by where they are, not by the
/// order they were listed in (which may change): the later one by
/// ``order`` gets " (2)", and so on.
[[nodiscard]] std::vector<CaptureDevice> tell_apart(std::vector<ListedDevice> listed);

/// FFmpeg's device input on this platform: ``v4l2``, ``dshow`` or
/// ``avfoundation``.
[[nodiscard]] const char* capture_input_format();
/// The capture devices on this computer now (video ones). Never on the
/// window's thread: listing opens each device, and some systems take long.
[[nodiscard]] std::vector<CaptureDevice> capture_devices();
/// ``capture_devices`` as listed within the last second: one listing at a
/// time, shared by whoever asks meanwhile (every reader looking for its
/// device, the Live tab's search).
[[nodiscard]] std::vector<CaptureDevice> capture_devices_recent();

/// Where a capture device is looked for (``capture_devices_recent`` unless
/// a test gives its own). Called on a reader's thread.
using CaptureDeviceLister = std::function<std::vector<CaptureDevice>()>;

/// Whether a stream at ``url`` comes as it is sent (SRT, RTMP, RTSP, UDP,
/// RTP, TCP) rather than as fast as it can be read (HLS, HTTP, a file).
[[nodiscard]] bool arrives_in_real_time(std::string_view url);

/// How long to hold each packet so they are handed on at the pace their
/// stamps give.
///
/// An input read as fast as it can be (a file, HLS) starts the clock at its
/// first packet; a packet stamped more than five seconds ahead of it is a
/// jump in the stamps, and starts it again.
///
/// An input that arrives in real time (a device, a network stream) is handed
/// on as it comes, and paced only to even out what comes bunched:
/// - Its clock starts at a packet the reader waited for that has the latest
///   stamp so far. Until then each packet is handed on at once: one that was
///   there already when asked for (read ahead as the input opened, or queued
///   while the reader was held up) is behind, and is caught up. A stream
///   whose latest stamps never come to a reader waiting for them is not
///   paced.
/// - When the reader has not waited for a packet over a second of the
///   stamps, it is behind, or the stamps jumped ahead: the clock stops, and
///   starts again as at first. So it does when the stamps start again more
///   than five seconds below the latest.
/// - It is paced a little faster than its stamps (1/64), so a delay it holds
///   drains.
/// - A late packet the reader waited for, with the latest stamp so far, moves
///   the clock later by as much, within a slack: at most 100 ms at once,
///   refilled by 1/32 of the time that passes. So a sender whose clock runs
///   slow or fast builds no delay, and one that stalls and then sends what it
///   held adds little more than the slack. Packets waited for that stay later
///   than the slack for a second were stamped late by their sender (it
///   paused, and its stamps went on where they were): the clock starts again.
/// - A late packet the reader did not wait for, or stamped before the latest
///   (B-frames, sound and picture), is handed on at once and moves nothing.
/// - Stamps handed on at once that get more than ten seconds ahead of the
///   time that took, before the clock has run ten seconds of them without
///   stopping, were sent faster than real time: the clock starts, and the
///   input is not judged behind again.
class StampPacer {
public:
    using Clock = std::chrono::steady_clock;

    explicit StampPacer(bool real_time) noexcept
        : real_time_(real_time)
    {
    }

    /// How long to wait at ``now`` before handing on a packet stamped
    /// ``stamp`` seconds. ``waited``: the reader waited for it to come (it
    /// was not there already when asked for).
    [[nodiscard]] std::chrono::milliseconds wait(double stamp, Clock::time_point now,
                                                 bool waited) noexcept;

private:
    [[nodiscard]] Clock::time_point due(double stamp) const noexcept;
    void start(double stamp, Clock::time_point now) noexcept;
    void stop(Clock::time_point now) noexcept;

    bool real_time_;
    bool started_ = false;
    Clock::time_point wall_start_;
    double stamp_start_ = 0.0;
    /// A packet has come since the stamps last started again, and the latest
    /// stamp among them.
    bool seen_ = false;
    double highest_ = 0.0;
    /// The latest stamp when the reader last waited for a packet.
    double waited_stamp_ = 0.0;
    /// When the clock last stopped, and the latest stamp then.
    Clock::time_point stopped_at_;
    double stopped_stamp_ = 0.0;
    /// How far the stamps handed on at once got ahead of the time that took,
    /// in seconds, since the clock last ran ten seconds without stopping.
    double caught_up_ = 0.0;
    /// It was sent faster than real time: it is not judged behind.
    bool sent_ahead_ = false;
    /// How much later a late packet may still move the clock, in seconds, as
    /// of ``slack_at_``.
    double slack_ = 0.0;
    Clock::time_point slack_at_;
    /// Packets waited for have come later than the slack since
    /// ``late_since_``.
    bool late_ = false;
    Clock::time_point late_since_;
};

class FfmpegLiveInput {
public:
    struct Spec {
        /// FFmpeg's input format (``v4l2``, ``lavfi``); empty to let it guess.
        std::string format;
        std::string url;
        std::map<std::string, std::string> options;
        /// A capture device's name: before each try it is looked for with
        /// ``lister``, and the device found is read (its url and options in
        /// place of those above). Not found, it is ``device_missing`` until
        /// it is: so a device unplugged and another plugged in where it was
        /// is never shown under its name.
        std::string device;
        /// Where ``device`` is looked for; empty for capture_devices_recent.
        CaptureDeviceLister lister;
        /// It arrives in real time (a device, a network stream): see
        /// StampPacer.
        bool real_time = false;
    };
    struct Stats {
        QSize size;
        double frame_rate = 0.0;
        std::uint64_t frames = 0;
    };
    using FrameReady = std::function<void()>;

    /// How long between tries of an input that cannot be read.
    static constexpr int k_retry_ms = 2000;

    /// The sound goes to ``sound`` when given (one that outlives this input,
    /// so a stack's strip can keep it across inputs), else to its own.
    FfmpegLiveInput(Spec spec, FrameReady on_frame, audio::StreamSource* sound = nullptr);
    ~FfmpegLiveInput();
    FfmpegLiveInput(const FfmpegLiveInput&) = delete;
    FfmpegLiveInput& operator=(const FfmpegLiveInput&) = delete;

    /// The latest picture (RGB32); null before one.
    [[nodiscard]] QImage frame() const;
    [[nodiscard]] Stats stats() const;
    /// Why there are no pictures (FFmpeg's words); empty while there are.
    [[nodiscard]] std::string problem() const;
    /// The device named by ``Spec::device`` was not found the last time it
    /// was looked for (and has no picture, size or rate meanwhile).
    [[nodiscard]] bool device_missing() const;
    [[nodiscard]] audio::StreamSource& sound() noexcept;

    /// How long stopping waits for the reader before it lets it go. An
    /// input can block in FFmpeg minding no interrupt (avfoundation waits
    /// for a frame a camera never sends, V4L2 for the next frame); waiting
    /// on would hang the window. A stream's reader let go may still hold
    /// what it opened (a listening port) when the next opens it.
    static constexpr int k_stop_wait_ms = 1500;
    /// The same for a capture device (``Spec::device``), whose reader is
    /// stopped as the window's thread moves on: one opening the same device
    /// meanwhile waits for it to close it.
    static constexpr int k_device_stop_wait_ms = 50;

private:
    /// What the reader thread works on, shared with it: a reader that will
    /// not stop is let go holding it, and touches nothing else again.
    struct State;
    std::shared_ptr<State> state_;
    std::thread thread_;
};

} // namespace seventhslide::app
