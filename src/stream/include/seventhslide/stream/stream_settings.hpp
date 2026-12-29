#pragma once

// How a destination streams: over SRT or RTMP, where to (or which port to wait
// on), or into which file, how much delay it may trade for reliability, which
// video codec, and at what bitrate. The rules that turn those few choices into
// encoder and connection settings live here, so the editor offers and the
// streamer uses the same.

#include <optional>
#include <string>
#include <string_view>

namespace seventhslide::stream {

/// Pictures a second a stream is sent at unless its destination has another
/// frame rate.
inline constexpr double k_frame_rate = 30;
/// The port a new destination waits on, or counts up from.
inline constexpr int k_default_port = 9000;

enum class StreamKind {
    Srt,
    /// RTMP or RTMPS, to a service (YouTube, Facebook) or a server.
    Rtmp,
    /// Into a file on this computer.
    Recording,
};

/// SRT: who opens the connection.
enum class SrtMode {
    /// This computer waits on a port; a receiver (OBS, vMix, a decoder)
    /// connects to it.
    Listener,
    /// This computer connects out to a receiver waiting at an address.
    Caller,
};

/// What the stream trades: delay against how much loss it survives and how
/// much network it takes.
enum class StreamPreset {
    /// A local network: little buffering, a higher bitrate, a keyframe each
    /// second.
    LowDelay,
    /// The internet or a weak link: a second and a half of buffering for
    /// resending what is lost, a lower bitrate, a keyframe every two seconds.
    Reliable,
};

enum class VideoCodec { H265, H264 };

enum class RecordingFormat { Mp4, Mkv };

struct StreamSettings {
    /// Its destination's, not a choice.
    StreamKind kind = StreamKind::Srt;

    // ---- SRT ------------------------------------------------------------
    SrtMode mode = SrtMode::Listener;
    /// Caller: the receiver's host name or address. A listener waits on
    /// every address this computer has, and keeps this for a switch back.
    std::string host;
    int port = k_default_port;
    /// Encrypts the stream; the receiver must give the same. Empty sends it
    /// unencrypted. SRT takes 10 to 79 characters.
    std::string passphrase;

    // ---- RTMP -----------------------------------------------------------
    /// "rtmp://" or "rtmps://", a host and the application there, as the
    /// service gives it.
    std::string server;
    /// Whoever has it can broadcast on the operator's channel: never shown,
    /// nor put in an error.
    std::string stream_key;

    // ---- Recording ------------------------------------------------------
    std::string folder;
    /// Without the number and the extension each recording's file is given.
    std::string file_name = "Recording";
    RecordingFormat format = RecordingFormat::Mp4;

    // ---- Every kind -----------------------------------------------------
    StreamPreset preset = StreamPreset::LowDelay;
    VideoCodec codec = VideoCodec::H265;
    /// 0 picks one for the preset, codec and size (``auto_bitrate_kbps``).
    int bitrate_kbps = 0;

    [[nodiscard]] bool operator==(const StreamSettings&) const = default;
};

/// What a new destination of ``kind`` streams with. RTMP and a recording:
/// H.264, which every service takes and every player opens.
[[nodiscard]] StreamSettings new_stream(StreamKind kind);

[[nodiscard]] std::string_view mode_name(SrtMode mode);
[[nodiscard]] std::optional<SrtMode> mode_from_name(std::string_view name);
[[nodiscard]] std::string_view preset_name(StreamPreset preset);
[[nodiscard]] std::optional<StreamPreset> preset_from_name(std::string_view name);
[[nodiscard]] std::string_view codec_name(VideoCodec codec);
[[nodiscard]] std::optional<VideoCodec> codec_from_name(std::string_view name);
/// Its files' extension, without the dot.
[[nodiscard]] std::string_view format_name(RecordingFormat format);
[[nodiscard]] std::optional<RecordingFormat> format_from_name(std::string_view name);

/// What is wrong with ``settings``, for the operator; empty when nothing.
/// Settings may be right and still not be enough to send: see
/// ``missing_to_send``.
[[nodiscard]] std::string validate(const StreamSettings& settings);
/// What ``settings`` still need before anything can be sent (a caller's
/// address, a stream key), for the operator; empty when nothing. Kept apart
/// from ``validate`` so the editor can save them one at a time.
[[nodiscard]] std::string missing_to_send(const StreamSettings& settings);

/// How long a receiver waits for what was lost to be sent again, the
/// stream's delay over the network's own.
[[nodiscard]] int latency_ms(StreamPreset preset);
/// Seconds between keyframes: how soon a receiver that joins (or loses a
/// picture) has one again.
[[nodiscard]] int keyframe_seconds(StreamPreset preset);
/// The bitrate ``codec`` is given at ``width`` x ``height`` under ``preset``
/// when the operator leaves it automatic: in proportion to the picture's
/// area, from what 1080p wants. Twice the ``frame_rate`` wants half as much
/// again: the nearer two pictures are, the more alike.
[[nodiscard]] int auto_bitrate_kbps(VideoCodec codec, StreamPreset preset, int width, int height,
                                    double frame_rate = k_frame_rate);
[[nodiscard]] int bitrate_kbps(const StreamSettings& settings, int width, int height,
                               double frame_rate = k_frame_rate);

/// Where the stream goes or waits: "srt://studio.local:9000" for a caller,
/// "srt://:9000" for a listener (on every address), and an RTMP server's
/// "rtmps://host", without what may be secret (its path and login); empty
/// while it has none. For a recording, what its files are named.
[[nodiscard]] std::string address_text(const StreamSettings& settings);

}  // namespace seventhslide::stream
