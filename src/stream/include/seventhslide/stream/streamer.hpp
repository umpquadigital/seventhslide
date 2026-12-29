#pragma once

// One stream: pictures and sound encoded (H.264 or H.265, and AAC) and sent
// over SRT, to a receiver or whichever receiver connects, or over RTMP, to a
// service or a server, or recorded to a file, each time a new one.
//
// A thread of its own does everything that can wait - connecting, waiting
// for a receiver, encoding, sending - so neither the GUI thread (which hands
// in pictures) nor the mixer's clock (which hands in sound) does. It
// keeps the frame rate given to ``start`` steady by the system clock, the
// newest picture each time. While connected, a second thread takes the sound
// that time holds from a DriftBuffer in 10 ms blocks, as the buffer is made
// to be read, and each picture is sent with the sound taken since the last,
// so the two stay together however unevenly they arrive. A connection that is
// lost, or a receiver that cannot be reached, is tried again every two
// seconds (``Options``) until stopped; each connection starts its encoders
// afresh so the receiver has a keyframe at once, of the picture being sent.

#include "seventhslide/stream/encoder_catalog.hpp"
#include "seventhslide/stream/stream_settings.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace seventhslide::stream {

enum class StreamState {
    Stopped,
    /// An SRT listener: waiting for a receiver to connect.
    Waiting,
    /// Connecting to the receiver or the server, or making the file.
    Connecting,
    Sending,
    /// The other end went or could not be reached; trying again shortly.
    Retrying,
    /// It cannot stream at all (no encoder opens), or its recording stopped;
    /// ``error`` says why.
    Failed,
};

[[nodiscard]] std::string_view state_name(StreamState state);

struct StreamStatus {
    StreamState state = StreamState::Stopped;
    /// The encoder in use, once one has opened.
    EncoderInfo encoder;
    int bitrate_kbps = 0;
    /// The name of the file being recorded.
    std::string file;
    /// Why it is retrying or failed, kept until it sends again.
    std::string error;

    [[nodiscard]] bool operator==(const StreamStatus&) const = default;
};

class Streamer {
public:
    /// Told the status changed; called on the streaming thread.
    using StatusListener = std::function<void()>;

    /// How long it waits; tests shorten them.
    struct Options {
        /// How long after losing a receiver, or failing to reach one, it
        /// tries again.
        int retry_after_ms = 2000;
        /// How long an SRT caller waits for the receiver to answer.
        int connect_timeout_ms = 3000;
        /// How long an RTMP server may take to answer, or to take what is
        /// sent, before it is given up on.
        int rtmp_timeout_ms = 10000;
        /// The certificates an RTMPS server's is checked against, as the path
        /// of a PEM file, for an FFmpeg whose TLS library does not know the
        /// system's. Asked on the streaming thread; empty for none.
        std::function<std::string()> certificates;
        /// Tests: called on the streaming thread before each step that may
        /// block for long, opening a connection or a file and closing it.
        std::function<void()> before_blocking;
    };

    Streamer() : Streamer(Options{}) {}
    explicit Streamer(Options options);
    ~Streamer();

    /// Set before ``start``; it is called until ``stop`` returns.
    void set_status_listener(StatusListener listener);

    /// Stream at ``width`` x ``height`` (even sides) and ``frame_rate``
    /// pictures a second (``util::frame_ratio``), as ``settings`` says, in
    /// place of what was streaming. False, with ``error`` set and what was
    /// streaming carrying on, when the settings are invalid or incomplete.
    /// The new stream tries the codec's encoders if they have not been tried
    /// on this computer, without this waiting; finding none leaves it
    /// ``Failed``. ``stop`` meanwhile does not wait for them either;
    /// ``finish_stopped`` does.
    bool start(const StreamSettings& settings, int width, int height, std::string& error,
               double frame_rate = k_frame_rate);
    /// Stop sending, and leave the stream to end by itself, unheard (a goodbye,
    /// a recording's last write); ``finish_stopped`` waits for it. An SRT
    /// stream is given a quarter of a second to free its port first.
    void stop();

    /// Wait, at most ``limit``, until every stream that was stopped has ended,
    /// and the encoders streams asked for have all been tried. True once they
    /// have. The application's end waits for them, so FFmpeg and the GPU
    /// drivers are not at work while the program's libraries are torn down.
    [[nodiscard]] static bool finish_stopped(std::chrono::milliseconds limit);

    /// The GUI thread: the picture to send from now on, 8-bit B,G,R,X rows
    /// top first. Copied; scaled when it is not the size started at.
    void submit_picture(const std::uint8_t* pixels, int width, int height, int stride);
    /// The mixer's clock: ``count`` interleaved stereo frames at 48 kHz.
    /// Never blocks for long or allocates.
    void push_audio(const float* frames, std::size_t count);

    [[nodiscard]] StreamStatus status() const;

    // ---- For tests ----------------------------------------------------
    /// Pictures sent over the current connection.
    [[nodiscard]] std::int64_t pictures_sent() const noexcept;
    /// From ``start`` until ``stop``.
    [[nodiscard]] bool running() const noexcept;

private:
    struct Run;
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace seventhslide::stream
