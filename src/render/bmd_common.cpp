// What DeckLink's input and output do that needs no driver: a mode's
// rate, 2vuy to RGB, the sound kept on a card, and which drivers the build
// can use and what it says about the others. Built on every system, so
// the tests hold it to the same numbers wherever the SDK is not wired up.

#include <seventhslide/render/bmd_input.hpp>
#include <seventhslide/render/bmd_output.hpp>
#include <seventhslide/render/bmd_runtime.hpp>
#include <seventhslide/render/frame_rate.hpp>
#include <seventhslide/render/pixel_pack.hpp>

#include <seventhslide/audio/audio_format.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace seventhslide::render {

namespace {

/// Desktop Video 16.0: the SDK release that last changed an interface this
/// build calls (IDeckLinkOutput, IDeckLinkInput, IDeckLinkProfileAttributes,
/// IDeckLinkVideoBuffer). A driver answers only the interface ids of its own
/// release and those before it.
constexpr long long k_oldest_driver = 0x10000000;

}  // namespace

bool bmd_driver_supported(long long api_version) noexcept
{
    return api_version >= k_oldest_driver;
}

BmdDriverState bmd_driver_state(bool answered, long long api_version, bool iterates) noexcept
{
    if (!answered && !iterates) {
        return BmdDriverState::Missing;
    }
    if (api_version > 0 && !bmd_driver_supported(api_version)) {
        return BmdDriverState::Outdated;
    }
    return iterates ? BmdDriverState::Ready : BmdDriverState::Unanswering;
}

QString bmd_api_version_text(long long api_version)
{
    return QStringLiteral("%1.%2.%3")
        .arg((api_version >> 24) & 0xff)
        .arg((api_version >> 16) & 0xff)
        .arg((api_version >> 8) & 0xff);
}

QString bmd_unavailable_message(BmdDriverState state, const QString& version)
{
    const QString installed = version.isEmpty()
                                  ? QStringLiteral("Desktop Video is installed")
                                  : QStringLiteral("Desktop Video %1 is installed").arg(version);
    switch (state) {
    case BmdDriverState::Missing:
        return QStringLiteral(
            "Blackmagic driver not found. Install the free Desktop Video software, version "
            "16.0 or later, from blackmagicdesign.com/support, then restart SeventhSlide. "
            "SeventhSlide does not bundle it.");
    case BmdDriverState::Outdated:
        return QStringLiteral(
                   "%1, but SeventhSlide needs version 16.0 or later. Update it from "
                   "blackmagicdesign.com/support, then restart SeventhSlide.")
            .arg(installed);
    case BmdDriverState::Unanswering:
        return QStringLiteral(
                   "%1, but its driver does not answer. Reinstall it from "
                   "blackmagicdesign.com/support, then restart SeventhSlide.")
            .arg(installed);
    case BmdDriverState::Ready:
        break;
    }
    return {};
}

QString bmd_no_device_message()
{
    return QStringLiteral(
        "No Blackmagic output device found. Desktop Video is installed, but no card "
        "with an output was detected. Connect a DeckLink or UltraStudio device, then "
        "reopen this dialog. On a card with switchable profiles, check that the "
        "sub-device is set to output.");
}

double BmdDisplayModeInfo::fps() const noexcept
{
    if (frame_duration <= 0 || time_scale <= 0) {
        return 0.0;
    }
    return double(time_scale) / double(frame_duration);
}

std::chrono::nanoseconds BmdDisplayModeInfo::tick_interval() const noexcept
{
    const double f = fps();
    if (f <= 0.0) {
        // A sink's own default; better than dividing by zero.
        return frame_period(k_default_frame_rate);
    }
    // As any destination of its rate, so they tick together.
    return frame_period(std::clamp(f, 1.0, 250.0));
}

QImage bmd_uyvy_to_image(const std::uint8_t* data, int width, int height, int row_bytes)
{
    if (data == nullptr || width <= 0 || height <= 0 || row_bytes < width * 2) {
        return {};
    }
    // Video range (Y 16-235, C 16-240) to full-range RGB, in 16.16 fixed
    // point, in the matrix the output packs with (video_yuv_matrix).
    const bool hd = video_yuv_matrix(height) == YuvMatrix::Bt709;
    const int ky = 76309;                     // 1.164
    const int kr = hd ? 117489 : 104597;      // 1.793 / 1.596
    const int kgu = hd ? 13975 : 25675;       // 0.213 / 0.392
    const int kgv = hd ? 34925 : 53279;       // 0.533 / 0.813
    const int kb = hd ? 138438 : 132201;      // 2.112 / 2.017
    const auto clamp8 = [](int v) { return static_cast<std::uint32_t>(std::clamp(v >> 16, 0, 255)); };
    QImage out(width, height, QImage::Format_RGB32);
    for (int y = 0; y < height; ++y) {
        const std::uint8_t* src = data + static_cast<std::ptrdiff_t>(y) * row_bytes;
        auto* dst = reinterpret_cast<std::uint32_t*>(out.scanLine(y));
        for (int x = 0; x < width; x += 2) {
            const int u = src[0] - 128;
            const int y0 = (src[1] - 16) * ky;
            const int v = src[2] - 128;
            const int y1 = (src[3] - 16) * ky;
            src += 4;
            const int r = kr * v;
            const int g = -kgu * u - kgv * v;
            const int b = kb * u;
            dst[x] = 0xff000000u | (clamp8(y0 + r) << 16) | (clamp8(y0 + g) << 8) | clamp8(y0 + b);
            if (x + 1 < width) {
                dst[x + 1] = 0xff000000u | (clamp8(y1 + r) << 16) | (clamp8(y1 + g) << 8)
                             | clamp8(y1 + b);
            }
        }
    }
    return out;
}

std::uint32_t bmd_audio_target_frames(const BmdDisplayModeInfo& mode) noexcept
{
    constexpr std::uint32_t floor = audio::k_sample_rate / 25;  // 40 ms
    if (mode.time_scale <= 0 || mode.frame_duration <= 0) {
        return floor;
    }
    const auto per_frame = static_cast<std::uint32_t>(
        std::llround(double(audio::k_sample_rate) * double(mode.frame_duration)
                     / double(mode.time_scale)));
    return std::max(floor, 2 * per_frame);
}

std::uint32_t bmd_audio_top_up(std::uint32_t buffered, std::uint32_t target) noexcept
{
    return buffered >= target ? 0 : target - buffered;
}

void bmd_audio_pack(const float* in, std::size_t samples, std::int32_t* out) noexcept
{
    constexpr double full = 2147483647.0;
    for (std::size_t i = 0; i < samples; ++i) {
        const double v = std::clamp(double(in[i]), -1.0, 1.0);
        out[i] = static_cast<std::int32_t>(std::lround(v * full));
    }
}

} // namespace seventhslide::render
