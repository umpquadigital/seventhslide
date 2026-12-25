// DeckLink where its SDK is not wired up (Windows): the driver is never
// found, so Blackmagic shows greyed out with a reason, there are no devices
// and no inputs, and a sink fails to start, as on a Linux machine without
// Desktop Video. What needs no driver is bmd_common.cpp's.
//
// Wiring a system up means its own SDK headers in third_party/decklink
// (Windows: generated from the SDK's DeckLinkAPI.idl, the driver reached
// through COM), building bmd_runtime/bmd_input/bmd_output.cpp there in place
// of this file, and bmd_internal.hpp's adopt_string for its strings. The
// DeckLink objects want their thread in a multithreaded apartment there
// (CoInitializeEx with COINIT_MULTITHREADED), and BMDDisplayMode is an enum:
// a mode read from its key needs a cast.

#include <seventhslide/render/bmd_input.hpp>
#include <seventhslide/render/bmd_output.hpp>
#include <seventhslide/render/bmd_runtime.hpp>

#include <QColor>

#include <chrono>

namespace seventhslide::render {

BmdDriverState bmd_runtime_state()
{
    return BmdDriverState::Missing;
}

bool bmd_runtime_available()
{
    return false;
}

QString bmd_runtime_version()
{
    return {};
}

void bmd_runtime_refresh() {}

QString bmd_missing_message()
{
    return QStringLiteral(
        "Blackmagic devices are not supported on this system yet: SeventhSlide uses "
        "Desktop Video's devices on Linux and macOS only so far.");
}

std::vector<BmdDeviceInfo> bmd_list_devices()
{
    return {};
}

std::vector<BmdDisplayModeInfo> bmd_list_display_modes(const QString& device_id)
{
    Q_UNUSED(device_id);
    return {};
}

std::vector<BmdDeviceInfo> bmd_list_input_devices()
{
    return {};
}

struct BmdReceiver::Impl {};

BmdReceiver::BmdReceiver(QString device_name, FrameReady on_frame, audio::StreamSource& sound)
{
    Q_UNUSED(device_name);
    Q_UNUSED(on_frame);
    Q_UNUSED(sound);
}

BmdReceiver::~BmdReceiver() = default;

bool BmdReceiver::available() const noexcept
{
    return false;
}

QString BmdReceiver::problem() const
{
    return bmd_missing_message();
}

QImage BmdReceiver::frame() const
{
    return {};
}

BmdReceiver::Stats BmdReceiver::stats() const
{
    return {};
}

struct BmdSink::Impl {};

BmdSink::BmdSink(QObject* parent) : OffscreenSink(parent), d_(std::make_unique<Impl>()) {}

BmdSink::~BmdSink()
{
    stop();
}

void BmdSink::set_mode_key(QString key)
{
    Q_UNUSED(key);
}

void BmdSink::set_alpha_enabled(bool on)
{
    Q_UNUSED(on);
}

void BmdSink::set_external_key(bool on)
{
    Q_UNUSED(on);
}

void BmdSink::set_premultiplied_fill(bool on)
{
    Q_UNUSED(on);
}

bool BmdSink::keying_active() const noexcept
{
    return false;
}

OffscreenSink::Status BmdSink::status() const
{
    return {};
}

void BmdSink::set_audio(audio::Mixer* mixer, std::string output_id, bool on)
{
    Q_UNUSED(mixer);
    Q_UNUSED(output_id);
    Q_UNUSED(on);
}

void BmdSink::push(const float* frames, std::size_t count)
{
    Q_UNUSED(frames);
    Q_UNUSED(count);
}

bool BmdSink::on_start(QSize size)
{
    Q_UNUSED(size);
    set_last_error(bmd_missing_message());
    return false;
}

void BmdSink::on_stop() {}

void BmdSink::deliver(const QImage& image, bool changed)
{
    Q_UNUSED(image);
    Q_UNUSED(changed);
}

bool BmdSink::on_resize(QSize size)
{
    Q_UNUSED(size);
    return false;
}

QSize BmdSink::negotiate_size(QSize want) const
{
    return OffscreenSink::negotiate_size(want);
}

QColor BmdSink::letterbox_color() const
{
    return OffscreenSink::letterbox_color();
}

std::chrono::nanoseconds BmdSink::tick_interval() const
{
    return OffscreenSink::tick_interval();
}

BmdDisplayModeInfo BmdSink::active_mode() const
{
    return {};
}

} // namespace seventhslide::render
