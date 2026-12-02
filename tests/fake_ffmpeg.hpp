#pragma once

// What ffmpeg prints for -encoders, for tests that run none, and for the
// stand-ins (fake_tool.hpp) that are asked for it.

#include <initializer_list>
#include <string>
#include <string_view>

namespace seventhslide::test {

/// ffmpeg's list of its encoders: those Convert uses, all but ``without``,
/// among others whose names are like them.
[[nodiscard]] inline std::string encoder_listing(std::initializer_list<std::string_view> without = {})
{
    static constexpr std::string_view k_lines[] = {
        " V....D a64multi             Multicolor charset for Commodore 64 (codec a64_multi)",
        " V....D libaom-av1           libaom AV1 (codec av1)",
        " V..... libsvtav1            SVT-AV1(Scalable Video Technology for AV1) encoder (codec av1)",
        " V....D libx264              libx264 H.264 / AVC / MPEG-4 AVC / MPEG-4 part 10 (codec h264)",
        " V....D libx264rgb           libx264 H.264 / AVC / MPEG-4 part 10 RGB (codec h264)",
        " V....D libopenh264          OpenH264 H.264 / AVC / MPEG-4 AVC / MPEG-4 part 10 (codec h264)",
        " V....D libx265              libx265 H.265 / HEVC (codec hevc)",
        " VFS... mjpeg                MJPEG (Motion JPEG)",
        " VF...D png                  PNG (Portable Network Graphics) image",
        " VF...D prores               Apple ProRes",
        " VFS... prores_ks            Apple ProRes (iCodec Pro) (codec prores)",
        " V....D libvpx               libvpx VP8 (codec vp8)",
        " V....D libvpx-vp9           libvpx VP9 (codec vp9)",
        " V....D libwebp_anim         libwebp WebP image (codec webp)",
        " V....D libwebp              libwebp WebP image (codec webp)",
        " A....D aac                  AAC (Advanced Audio Coding)",
        " A....D alac                 ALAC (Apple Lossless Audio Codec)",
        " A....D flac                 FLAC (Free Lossless Audio Codec)",
        " A....D libmp3lame           libmp3lame MP3 (MPEG audio layer 3) (codec mp3)",
        " A..X.D opus                 Opus",
        " A....D libopus              libopus Opus (codec opus)",
        " A....D pcm_s16le            PCM signed 16-bit little-endian",
        " A....D pcm_s16le_planar     PCM signed 16-bit little-endian planar",
        " A..X.D vorbis               Vorbis",
        " A....D libvorbis            libvorbis (codec vorbis)",
        " S..... ssa                  ASS (Advanced SubStation Alpha) subtitle (codec ass)",
    };
    std::string out = "Encoders:\n"
                      " V..... = Video\n"
                      " A..... = Audio\n"
                      " S..... = Subtitle\n"
                      " .F.... = Frame-level multithreading\n"
                      " ..S... = Slice-level multithreading\n"
                      " ...X.. = Codec is experimental\n"
                      " ....B. = Supports draw_horiz_band\n"
                      " .....D = Supports direct rendering method 1\n"
                      " ------\n";
    for (const std::string_view line : k_lines) {
        const std::string_view rest = line.substr(8);
        const std::string_view name = rest.substr(0, rest.find(' '));
        bool left_out = false;
        for (const std::string_view w : without) {
            left_out = left_out || w == name;
        }
        if (!left_out) {
            out.append(line).append("\n");
        }
    }
    return out;
}

/// The lines of a stand-in's script that answer -encoders with ``listing``,
/// and run nothing more.
[[nodiscard]] inline std::string answer_encoders(const std::string& listing = encoder_listing())
{
    return "if [ \"$2\" = -encoders ]; then cat <<'ENCODERS'\n" + listing
           + "ENCODERS\nexit 0\nfi\n";
}

} // namespace seventhslide::test
