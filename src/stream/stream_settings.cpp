#include "seventhslide/stream/stream_settings.hpp"

#include <seventhslide/util/enum_names.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string_view>

namespace seventhslide::stream {
namespace {

constexpr util::Named<SrtMode> k_modes[] = {
    {SrtMode::Listener, "listener"},
    {SrtMode::Caller, "caller"},
};
constexpr util::Named<StreamPreset> k_presets[] = {
    {StreamPreset::LowDelay, "low_delay"},
    {StreamPreset::Reliable, "reliable"},
};
constexpr util::Named<VideoCodec> k_codecs[] = {
    {VideoCodec::H265, "h265"},
    {VideoCodec::H264, "h264"},
};
constexpr util::Named<RecordingFormat> k_formats[] = {
    {RecordingFormat::Mp4, "mp4"},
    {RecordingFormat::Mkv, "mkv"},
};

/// SRT's own limits on a passphrase.
constexpr std::size_t k_passphrase_min = 10;
constexpr std::size_t k_passphrase_max = 79;

/// Kept within what a network and a receiver can reasonably take.
constexpr int k_min_bitrate_kbps = 500;
constexpr int k_max_bitrate_kbps = 50'000;

/// ``server``'s host and port, without its login; empty when it is not an
/// RTMP address.
std::string_view rtmp_host(std::string_view server)
{
    const auto scheme = server.find("://");
    if (scheme == std::string_view::npos
        || (server.substr(0, scheme) != "rtmp" && server.substr(0, scheme) != "rtmps")) {
        return {};
    }
    server.remove_prefix(scheme + 3);
    server = server.substr(0, server.find_first_of("/?#"));
    const auto login = server.rfind('@');
    return login == std::string_view::npos ? server : server.substr(login + 1);
}

std::string validate_srt(const StreamSettings& settings)
{
    if (settings.port < 1 || settings.port > 65535) {
        return "The port must be a number from 1 to 65535.";
    }
    // Only a caller's is used. One colon is a port typed into the address;
    // IPv6 has several.
    if (settings.mode == SrtMode::Caller
        && (settings.host.find_first_of(" /?#@") != std::string::npos
            || std::count(settings.host.begin(), settings.host.end(), ':') == 1)) {
        return "Enter the address as a host name or IP address, without srt:// or a port.";
    }
    if (!settings.passphrase.empty()
        && (settings.passphrase.size() < k_passphrase_min
            || settings.passphrase.size() > k_passphrase_max)) {
        return "A passphrase must be 10 to 79 characters long.";
    }
    return {};
}

std::string validate_rtmp(const StreamSettings& settings)
{
    if (!settings.server.empty()
        && (rtmp_host(settings.server).empty() || settings.server.find(' ') != std::string::npos)) {
        return "Enter the server as the service gives it, starting with rtmp:// or rtmps://.";
    }
    return {};
}

}  // namespace

StreamSettings new_stream(StreamKind kind)
{
    StreamSettings s;
    s.kind = kind;
    if (kind != StreamKind::Srt) {
        s.codec = VideoCodec::H264;
    }
    if (kind == StreamKind::Rtmp) {
        s.preset = StreamPreset::Reliable;
    }
    return s;
}

std::string_view mode_name(SrtMode mode)
{
    return util::name_of(k_modes, mode);
}

std::optional<SrtMode> mode_from_name(std::string_view name)
{
    return util::find_value(k_modes, name);
}

std::string_view preset_name(StreamPreset preset)
{
    return util::name_of(k_presets, preset);
}

std::optional<StreamPreset> preset_from_name(std::string_view name)
{
    return util::find_value(k_presets, name);
}

std::string_view codec_name(VideoCodec codec)
{
    return util::name_of(k_codecs, codec);
}

std::optional<VideoCodec> codec_from_name(std::string_view name)
{
    return util::find_value(k_codecs, name);
}

std::string_view format_name(RecordingFormat format)
{
    return util::name_of(k_formats, format);
}

std::optional<RecordingFormat> format_from_name(std::string_view name)
{
    return util::find_value(k_formats, name);
}

std::string validate(const StreamSettings& settings)
{
    if (settings.bitrate_kbps != 0
        && (settings.bitrate_kbps < k_min_bitrate_kbps
            || settings.bitrate_kbps > k_max_bitrate_kbps)) {
        return "The bitrate must be from 0.5 to 50 Mb/s.";
    }
    switch (settings.kind) {
    case StreamKind::Srt:
        return validate_srt(settings);
    case StreamKind::Rtmp:
        return validate_rtmp(settings);
    case StreamKind::Recording:
        break;
    }
    return {};
}

std::string missing_to_send(const StreamSettings& settings)
{
    switch (settings.kind) {
    case StreamKind::Srt:
        if (settings.mode == SrtMode::Caller && settings.host.empty()) {
            return "Enter the address of the receiver to send to.";
        }
        break;
    case StreamKind::Rtmp:
        if (settings.server.empty()) {
            return "Enter the server to stream to.";
        }
        if (settings.stream_key.empty()) {
            return "Enter the stream key.";
        }
        break;
    case StreamKind::Recording:
        if (settings.folder.empty()) {
            return "Choose the folder to record to.";
        }
        break;
    }
    return {};
}

int latency_ms(StreamPreset preset)
{
    // Low delay: SRT's own default, a few round trips on a LAN. Reliable:
    // enough for several resends across the internet.
    return preset == StreamPreset::LowDelay ? 120 : 1500;
}

int keyframe_seconds(StreamPreset preset)
{
    return preset == StreamPreset::LowDelay ? 1 : 2;
}

int auto_bitrate_kbps(VideoCodec codec, StreamPreset preset, int width, int height,
                      double frame_rate)
{
    // What 1080p at 30 fps wants: H.265 does about as well as H.264 at two
    // thirds of the bitrate; the reliable preset spends less of the link.
    int full_hd = 0;
    if (preset == StreamPreset::LowDelay) {
        full_hd = codec == VideoCodec::H265 ? 10'000 : 15'000;
    } else {
        full_hd = codec == VideoCodec::H265 ? 4'000 : 6'000;
    }
    const std::int64_t area = std::int64_t{std::max(width, 0)} * std::max(height, 0);
    // Half of it goes with the number of pictures.
    const std::int64_t wanted =
        std::llround(full_hd * (k_frame_rate + std::max(frame_rate, 0.0)) / (2 * k_frame_rate));
    if (area == 0) {
        return static_cast<int>(wanted);
    }
    const std::int64_t scaled = wanted * area / (1920 * 1080);
    return static_cast<int>(std::clamp<std::int64_t>(scaled, k_min_bitrate_kbps,
                                                     k_max_bitrate_kbps));
}

int bitrate_kbps(const StreamSettings& settings, int width, int height, double frame_rate)
{
    return settings.bitrate_kbps > 0
               ? settings.bitrate_kbps
               : auto_bitrate_kbps(settings.codec, settings.preset, width, height,
                                   frame_rate);
}

std::string address_text(const StreamSettings& settings)
{
    if (settings.kind == StreamKind::Recording) {
        return settings.file_name;
    }
    if (settings.kind == StreamKind::Rtmp) {
        const auto host = rtmp_host(settings.server);
        return host.empty() ? std::string()
                            : settings.server.substr(0, settings.server.find("://") + 3)
                                  + std::string(host);
    }
    const std::string port = std::to_string(settings.port);
    if (settings.mode == SrtMode::Listener) {
        return "srt://:" + port;
    }
    const bool v6 = settings.host.find(':') != std::string::npos;
    return "srt://" + (v6 ? "[" + settings.host + "]" : settings.host) + ":" + port;
}

}  // namespace seventhslide::stream
