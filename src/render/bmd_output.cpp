#include <seventhslide/render/bmd_output.hpp>

#include "bmd_internal.hpp"

#include <seventhslide/render/latest_frame.hpp>
#include <seventhslide/render/pixel_pack.hpp>

#include <seventhslide/audio/audio_format.hpp>
#include <seventhslide/audio/drift_buffer.hpp>

#include <QColor>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

namespace seventhslide::render {
namespace {

using bmd::ComRef;

/// Windows wants the DeckLink objects in an MTA; the worker thread is that
/// apartment. A no-op everywhere else.
struct ComScope {
#if defined(_WIN32)
    ComScope() { ::CoInitializeEx(nullptr, COINIT_MULTITHREADED); }
    ~ComScope() { ::CoUninitialize(); }
#else
    ComScope() = default;
#endif
    ComScope(const ComScope&) = delete;
    ComScope& operator=(const ComScope&) = delete;
};

/// Pick a mode when the operator has not chosen one: the most ordinary
/// progressive 1080 the card offers, else the first mode it lists.
[[nodiscard]] std::optional<BmdDisplayModeInfo> default_mode(
    const std::vector<BmdDisplayModeInfo>& modes)
{
    if (modes.empty()) {
        return std::nullopt;
    }
    for (const auto& m : modes) {
        if (m.width == 1920 && m.height == 1080 && !m.interlaced) {
            return m;
        }
    }
    return modes.front();
}

/// Write ``image`` into a card frame of ``rows`` rows of ``stride`` bytes, as
/// BGRA (with its alpha for the keyer when ``keyed``, else opaque) or as 8-bit
/// 4:2:2 in the matrix of a picture ``rows`` high. False when it could not.
bool fill_card_frame(const QImage& image, bool bgra, bool keyed, std::uint8_t* dst, int stride,
                     int rows)
{
    if (!bgra) {
        return pack_yuv422(image, Yuv422Order::Uyvy, video_yuv_matrix(rows), dst, stride);
    }
    // Qt's ARGB32 is B,G,R,A in memory on little-endian - exactly
    // bmdFormat8BitBGRA. DeckLink pads rows, so the tail of each row - and
    // any row the image is too short to cover - is cleared, not left as
    // whatever the frame held.
    return write_bgra(image, keyed, dst, stride, rows);
}

/// Clear ``frame`` to fully transparent black: keyed, it shows nothing.
bool clear_card_frame(IDeckLinkMutableVideoFrame* frame)
{
    // The access ends before the frame is shown: the card reads it then.
    const bmd::FrameBytes bytes(frame, bmdBufferAccessWrite);
    if (bytes.get() == nullptr) {
        return false;
    }
    const std::size_t size = std::size_t(frame->GetRowBytes()) * std::size_t(frame->GetHeight());
    std::memset(bytes.get(), 0, size);
    return true;
}

/// Clear ``frame`` and show it until it is what the card puts out: shown
/// twice, as a show may return before its frame is on air. False when the
/// card did not take it.
bool show_clear_frame(IDeckLinkOutput& output, IDeckLinkMutableVideoFrame* frame)
{
    return clear_card_frame(frame) && output.DisplayVideoFrameSync(frame) == S_OK
           && output.DisplayVideoFrameSync(frame) == S_OK;
}

/// Failed shows in a row before the card counts as having stopped taking
/// pictures: one may fail on its own.
constexpr int k_failed_shows_reported = 3;

/// Top the card's sound up from ``drift`` (see bmd_audio_top_up).
void write_audio(IDeckLinkOutput& output, audio::DriftBuffer& drift, std::uint32_t target,
                 std::vector<float>& floats, std::vector<std::int32_t>& ints)
{
    std::uint32_t buffered = 0;
    if (output.GetBufferedAudioSampleFrameCount(&buffered) != S_OK) {
        return;
    }
    const std::uint32_t frames = bmd_audio_top_up(buffered, target);
    if (frames == 0) {
        return;
    }
    const std::size_t samples = std::size_t(frames) * audio::k_channels;
    floats.resize(samples);
    ints.resize(samples);
    drift.pull(floats.data(), frames);
    bmd_audio_pack(floats.data(), samples, ints.data());
    std::uint32_t written = 0;
    output.WriteAudioSamplesSync(ints.data(), frames, &written);
}

}  // namespace

struct BmdSink::Impl {
    QString mode_key;
    /// The operator's setting. Set on the GUI thread; the writer reads it to
    /// turn the keyer on or off between frames.
    std::atomic<bool> alpha{false};

    // Resolved mode, cached against the device + key it was resolved for.
    mutable std::optional<BmdDisplayModeInfo> mode_cache;
    mutable QString cache_device;
    mutable QString cache_key;

    // Published by the worker once the device is open, read by the GUI thread
    // (``deliver`` sends nothing before).
    std::atomic<int> row_bytes{0};
    std::atomic<int> frame_rows{0};
    /// The open card has a keyer for its input (internal keying).
    std::atomic<bool> has_keyer{false};
    /// The open output can key with it: in BGRA, in a mode the keyer takes.
    std::atomic<bool> can_key{false};
    /// The keyer refused to turn on; it is not asked again until the output
    /// starts again.
    std::atomic<bool> keyer_refused{false};
    /// The keyer is on now.
    std::atomic<bool> keying{false};
    /// The card has refused the last few pictures (unplugged, or its
    /// profile changed under it).
    std::atomic<bool> show_failing{false};
    /// The card took audio output: it is playing what ``drift`` holds.
    std::atomic<bool> audio_ok{false};

    /// The output's mix, from the mixer's clock to the card's.
    audio::DriftBuffer drift;

    std::thread worker;
    /// The newest picture, for the worker to write into the card's frame; a
    /// keepalive shows the frame again as it is.
    LatestFrame frames;
    /// The open handshake: the worker says how opening went.
    std::mutex mu;
    std::condition_variable cv;
    bool stop = false;
    bool open_done = false;
    bool open_ok = false;
    QString open_error;
};

BmdSink::BmdSink(QObject* parent)
    : OffscreenSink(parent)
    , d_(std::make_unique<Impl>())
{
}

BmdSink::~BmdSink()
{
    stop();
}

void BmdSink::set_mode_key(QString key)
{
    d_->mode_key = std::move(key);
    d_->mode_cache.reset();
}

QString BmdSink::mode_key() const
{
    return d_->mode_key;
}

void BmdSink::set_alpha_enabled(bool on)
{
    if (d_->alpha == on) {
        return;
    }
    d_->alpha = on;
    // Painted again over the other letterbox: the writer keys only pictures
    // painted for it.
    mark_dirty();
}

bool BmdSink::alpha_enabled() const noexcept
{
    return d_->alpha;
}

bool BmdSink::keying_active() const noexcept
{
    return d_->keying.load();
}

void BmdSink::set_audio(audio::Mixer* mixer, std::string output_id, bool on)
{
    if (!link_.set(mixer, std::move(output_id), on)) {
        return;
    }
    // Left the mixer if it had joined: what is buffered was the old mix.
    d_->drift.reset();
    if (d_->audio_ok) {
        link_.join();
    }
}

void BmdSink::push(const float* frames, std::size_t count)
{
    d_->drift.push(frames, count);
}

OffscreenSink::Status BmdSink::status() const
{
    Status s;
    s.mode_name = active_mode().name;
    s.keying = keying_active();
    if (!is_live()) {
        return s;
    }
    if (d_->show_failing) {
        s.error = QStringLiteral(
            "The Blackmagic device stopped taking pictures. Check that it is still connected.");
    } else if (d_->alpha && d_->keyer_refused) {
        s.error = QStringLiteral("The Blackmagic device's keyer would not turn on.");
    } else if (d_->alpha && !d_->has_keyer) {
        s.error = QStringLiteral("This Blackmagic device cannot key over its input.");
    } else if (d_->alpha && !d_->can_key) {
        s.error = QStringLiteral("This Blackmagic device cannot key in %1.").arg(s.mode_name);
    }
    return s;
}

QColor BmdSink::letterbox_color() const
{
    // Transparent only where the card keys it: elsewhere the picture is sent
    // over black, as an output that is not keyed.
    return d_->alpha && d_->can_key ? QColor(Qt::transparent) : QColor(Qt::black);
}

BmdDisplayModeInfo BmdSink::resolve_mode() const
{
    const QString device = target();
    if (d_->mode_cache && d_->cache_device == device && d_->cache_key == d_->mode_key) {
        return *d_->mode_cache;
    }
    BmdDisplayModeInfo chosen;
    const auto modes = bmd_list_display_modes(device);
    if (!modes.empty()) {
        bool found = false;
        if (!d_->mode_key.isEmpty()) {
            for (const auto& m : modes) {
                if (m.key == d_->mode_key) {
                    chosen = m;
                    found = true;
                    break;
                }
            }
        }
        if (!found) {
            // A persisted mode the card no longer offers (profile change, or a
            // different card in the same slot) falls back rather than failing:
            // better a running output in a sane mode than a dark one.
            if (const auto fallback = default_mode(modes)) {
                chosen = *fallback;
            }
        }
    }
    d_->mode_cache = chosen;
    d_->cache_device = device;
    d_->cache_key = d_->mode_key;
    return chosen;
}

BmdDisplayModeInfo BmdSink::active_mode() const
{
    return resolve_mode();
}

QSize BmdSink::negotiate_size(QSize want) const
{
    const BmdDisplayModeInfo mode = resolve_mode();
    if (mode.width > 0 && mode.height > 0) {
        return {mode.width, mode.height};
    }
    // No device / no modes: keep the base's behaviour so the sink can still be
    // constructed and report a clean error from on_start.
    return OffscreenSink::negotiate_size(want);
}

int BmdSink::tick_interval_ms() const
{
    const BmdDisplayModeInfo mode = resolve_mode();
    if (mode.time_scale > 0 && mode.frame_duration > 0) {
        return mode.tick_interval_ms();
    }
    return OffscreenSink::tick_interval_ms();
}

bool BmdSink::on_resize(QSize size)
{
    // The mode is fixed for the life of the output. Refusing keeps the
    // previous format rather than dropping the feed out from under a live
    // audience - see OffscreenSink::follow_size.
    Q_UNUSED(size);
    return false;
}

bool BmdSink::on_start(QSize size)
{
    Q_UNUSED(size);
    if (!bmd_runtime_available()) {
        set_last_error(bmd_missing_message());
        return false;
    }
    if (target().isEmpty()) {
        set_last_error(bmd_no_device_message());
        return false;
    }
    const BmdDisplayModeInfo mode = resolve_mode();
    if (mode.width <= 0 || mode.height <= 0) {
        set_last_error(bmd_no_device_message());
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(d_->mu);
        d_->stop = false;
        d_->open_done = false;
        d_->open_ok = false;
        d_->open_error.clear();
    }
    d_->frames.reset();
    d_->row_bytes = 0;
    d_->frame_rows = 0;
    d_->has_keyer = false;
    d_->can_key = false;
    d_->keyer_refused = false;
    d_->keying = false;
    d_->show_failing = false;

    d_->worker = std::thread([this, mode]() { worker_loop(mode); });

    // Opening happens on the worker so the DeckLink objects live in the
    // apartment that drives them, but start() is synchronous, so wait for the
    // verdict before reporting success.
    std::unique_lock<std::mutex> lock(d_->mu);
    d_->cv.wait(lock, [this]() { return d_->open_done; });
    const bool ok = d_->open_ok;
    const QString err = d_->open_error;
    lock.unlock();

    if (!ok) {
        set_last_error(err.isEmpty() ? bmd_no_device_message() : err);
        {
            std::lock_guard<std::mutex> guard(d_->mu);
            d_->stop = true;
        }
        d_->cv.notify_all();
        if (d_->worker.joinable()) {
            d_->worker.join();
        }
        return false;
    }
    set_output_size(QSize(mode.width, mode.height));
    if (d_->audio_ok) {
        link_.join();
    }
    return true;
}

void BmdSink::on_stop()
{
    // The sound first: nothing pushes once the writer has gone.
    link_.leave();
    {
        std::lock_guard<std::mutex> lock(d_->mu);
        d_->stop = true;
    }
    d_->cv.notify_all();
    d_->frames.stop();
    if (d_->worker.joinable()) {
        d_->worker.join();
    }
    d_->frames.reset();
    d_->row_bytes = 0;
    d_->frame_rows = 0;
    d_->has_keyer = false;
    d_->can_key = false;
    d_->keyer_refused = false;
    d_->keying = false;
    d_->show_failing = false;
    d_->drift.reset();
}

void BmdSink::deliver(const QImage& image, bool changed)
{
    if (d_->row_bytes.load() <= 0 || d_->frame_rows.load() <= 0 || image.isNull()) {
        return;
    }
    // The card is fed continuously, but a static slide is packed once: a
    // keepalive shows the frame again. A picture painted over a transparent
    // letterbox is one the keyer may key.
    d_->frames.put(changed ? image : QImage(), picture_letterbox().alpha() == 0);
}

void BmdSink::worker_loop(BmdDisplayModeInfo mode)
{
    [[maybe_unused]] ComScope com;

    ComRef<IDeckLink> device;
    ComRef<IDeckLinkOutput> output;
    ComRef<IDeckLinkMutableVideoFrame> frame;
    ComRef<IDeckLinkKeyer> keyer;
    QString error;
    bool ok = false;
    bool audio_on_card = false;
    // The card takes BGRA (else 8-bit 4:2:2).
    bool bgra = true;
    // The keyer is on, and the card frame holds a picture painted for it or
    // the clear frame: never one painted opaque.
    bool keyer_on = false;
    // The card frame holds a picture to show again on a keepalive.
    bool filled = false;

    // Tell the window's thread the status changed, and with ``repaint`` that
    // the picture is to be painted again (over the other letterbox). Queued:
    // this thread never touches the sink's own state, and a call that comes
    // once the sink has gone is dropped with it.
    const auto notify = [this](bool repaint) {
        QMetaObject::invokeMethod(
            this,
            [this, repaint] {
                if (repaint) {
                    mark_dirty();
                }
                emit statusChanged();
            },
            Qt::QueuedConnection);
    };
    // Turn the keyer on over a clear frame, so what it keys first is
    // nothing: the card's input alone, until a picture painted for it comes.
    // Only once the clear frame is on air - never over what was there - so
    // a card that did not take it is asked again on the next frame. A keyer
    // that refuses is not asked again; the picture is then painted over
    // black, as an output that is not keyed.
    const auto turn_keyer_on = [&] {
        filled = show_clear_frame(*output.get(), frame.get());
        if (!filled) {
            return;
        }
        if (keyer->Enable(false) == S_OK) {
            keyer->SetLevel(255);
            keyer_on = true;
            d_->keying = true;
            notify(false);
        } else {
            d_->keyer_refused = true;
            d_->can_key = false;
            notify(true);
        }
    };

    do {
        device = bmd::find_device(target());
        if (!device) {
            error = bmd_no_device_message();
            break;
        }
        IDeckLinkOutput* raw_output = nullptr;
        if (device->QueryInterface(IID_IDeckLinkOutput, reinterpret_cast<void**>(&raw_output))
                != S_OK
            || raw_output == nullptr) {
            error = QStringLiteral("This Blackmagic device has no video output.");
            break;
        }
        output = ComRef<IDeckLinkOutput>(raw_output);

        const BMDDisplayMode display_mode = bmd::display_mode_from_key(mode.key);

        // BGRA first: it needs no colour conversion from what we render, and
        // it is the only way to carry alpha for the keyer. Not every output
        // card accepts it, so fall back to 8-bit YUV.
        BMDPixelFormat pixel_format = bmdFormat8BitBGRA;
        if (!bmd::output_supports(*output.get(), display_mode, pixel_format)) {
            pixel_format = bmdFormat8BitYUV;
            if (!bmd::output_supports(*output.get(), display_mode, pixel_format)) {
                error = QStringLiteral("This device cannot output %1.").arg(mode.name);
                break;
            }
        }

        if (output->EnableVideoOutput(display_mode, bmdVideoOutputFlagDefault) != S_OK) {
            // The usual cause by far: something else already owns this output.
            error = QStringLiteral(
                        "Could not open the Blackmagic output. Another application may "
                        "already be using this device.");
            break;
        }

        const int bytes_per_pixel = pixel_format == bmdFormat8BitBGRA ? 4 : 2;
        if (output->CreateVideoFrame(mode.width, mode.height, mode.width * bytes_per_pixel,
                                     pixel_format, bmdFrameFlagDefault, frame.receive())
                != S_OK
            || !frame) {
            error = QStringLiteral("Could not allocate a Blackmagic output frame.");
            output->DisableVideoOutput();
            break;
        }

        // The keyer is taken whether or not keying is on, so it can be
        // turned on and off while the output runs. Internal keying only: the
        // graphic is keyed over the card's own input. It keys BGRA alone.
        if (bmd::describe(device.get()).supports_internal_key) {
            IDeckLinkKeyer* raw_keyer = nullptr;
            if (device->QueryInterface(IID_IDeckLinkKeyer, reinterpret_cast<void**>(&raw_keyer))
                    == S_OK
                && raw_keyer != nullptr) {
                keyer = ComRef<IDeckLinkKeyer>(raw_keyer);
                d_->has_keyer = true;
                d_->can_key = pixel_format == bmdFormat8BitBGRA
                              && bmd::output_keys(*output.get(), display_mode);
            }
        }

        // Sound beside the pictures. A card that will not take it leaves the
        // pictures running alone.
        audio_on_card = output->EnableAudioOutput(bmdAudioSampleRate48kHz,
                                                  bmdAudioSampleType32bitInteger,
                                                  audio::k_channels,
                                                  bmdAudioOutputStreamContinuous)
                        == S_OK;
        d_->audio_ok = audio_on_card;

        bgra = pixel_format == bmdFormat8BitBGRA;
        d_->row_bytes = int(frame->GetRowBytes());
        d_->frame_rows = int(frame->GetHeight());
        // Keyed from the start: the output opens with the card's input
        // passing through, rather than black until the first picture.
        if (d_->alpha && d_->can_key) {
            turn_keyer_on();
        }
        ok = true;
    } while (false);

    {
        std::lock_guard<std::mutex> lock(d_->mu);
        d_->open_done = true;
        d_->open_ok = ok;
        d_->open_error = error;
    }
    d_->cv.notify_all();
    if (!ok) {
        return;
    }

    // A picture late from the GUI must not leave the sound short: without
    // one, the writer still wakes once a frame to top the sound up.
    const auto frame_period = std::chrono::milliseconds(std::max(1, mode.tick_interval_ms()));
    const std::uint32_t audio_target = bmd_audio_target_frames(mode);
    std::vector<float> audio_floats;
    std::vector<std::int32_t> audio_ints;
    const int stride = int(frame->GetRowBytes());
    const int rows = int(frame->GetHeight());
    int failed_shows = 0;
    while (true) {
        auto next = d_->frames.wait(frame_period);
        if (next.stopped) {
            break;
        }
        // Keying follows the setting between frames, so the card never
        // restarts for it.
        const bool want_key = keyer && d_->alpha && d_->can_key;
        if (keyer_on && !want_key) {
            keyer->Disable();
            keyer_on = false;
            d_->keying = false;
            notify(false);
        } else if (!keyer_on && want_key) {
            turn_keyer_on();
        }
        QImage image = std::move(next.image);
        const bool show = next.handed;
        // While the keyer is on, a picture painted over black (asked for
        // before keying was turned on, or since turned off and on again) is
        // never shown: keyed, it would be an opaque frame over the program.
        // The one painted for the keyer follows.
        if (!image.isNull() && (!keyer_on || next.keyable)) {
            // The access ends before the frame is shown: the card reads it then.
            const bmd::FrameBytes bytes(frame.get(), bmdBufferAccessWrite);
            if (bytes.get() != nullptr) {
                filled = fill_card_frame(image, bgra, keyer_on,
                                         static_cast<std::uint8_t*>(bytes.get()), stride, rows);
            }
        }
        image = QImage();  // the presenter's buffer, given back at once
        if (show && filled) {
            if (output->DisplayVideoFrameSync(frame.get()) == S_OK) {
                failed_shows = 0;
                if (d_->show_failing.exchange(false)) {
                    notify(false);
                }
            } else if (++failed_shows == k_failed_shows_reported) {
                d_->show_failing = true;
                notify(false);
            }
        }
        if (audio_on_card) {
            write_audio(*output.get(), d_->drift, audio_target, audio_floats, audio_ints);
        }
    }

    // Nothing keyed is left on the card: a clear frame, then the keyer off.
    // A card that holds its last frame once closed holds that one.
    if (keyer_on) {
        show_clear_frame(*output.get(), frame.get());
        keyer->Disable();
    }
    keyer.reset();
    frame.reset();
    if (output) {
        if (audio_on_card) {
            output->DisableAudioOutput();
        }
        output->DisableVideoOutput();
    }
    d_->audio_ok = false;
    d_->keying = false;
    d_->row_bytes = 0;
    d_->frame_rows = 0;
}

}  // namespace seventhslide::render
