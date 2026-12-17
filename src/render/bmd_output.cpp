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
/// BGRA (its alpha as ``alpha`` says) or as 8-bit 4:2:2 over black in the
/// matrix of a picture ``rows`` high. False when it could not.
bool fill_card_frame(const QImage& image, bool bgra, BgraAlpha alpha, std::uint8_t* dst,
                     int stride, int rows)
{
    if (!bgra) {
        return pack_yuv422(image, Yuv422Order::Uyvy, video_yuv_matrix(rows), dst, stride);
    }
    // Qt's ARGB32 is B,G,R,A in memory on little-endian - exactly
    // bmdFormat8BitBGRA. DeckLink pads rows, so the tail of each row - and
    // any row the image is too short to cover - is cleared, not left as
    // whatever the frame held.
    return write_bgra(image, alpha, dst, stride, rows);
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

/// How often the writer asks the card about its input while it keys over it.
constexpr std::chrono::milliseconds k_input_poll{500};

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
    /// What the card says of the input it keys over, when that is a reason
    /// the key cannot work. Unknown also when all is well, or when the card
    /// does not say.
    enum class Input { Unknown, NoSignal, OtherMode };

    QString mode_key;
    /// The operator's settings. Set on the GUI thread; the writer reads them
    /// to turn the keyer on, off or to the other kind between frames.
    std::atomic<bool> alpha{false};
    /// Fill and key on two connectors (external keying), not over the
    /// card's input (internal).
    std::atomic<bool> external{false};
    /// External keying's fill is premultiplied (shaped), else straight.
    std::atomic<bool> premultiplied{true};

    // Resolved mode, cached against the device + key it was resolved for.
    mutable std::optional<BmdDisplayModeInfo> mode_cache;
    mutable QString cache_device;
    mutable QString cache_key;

    // Published by the worker once the device is open, read by the GUI thread
    // (``deliver`` sends nothing before).
    std::atomic<int> row_bytes{0};
    std::atomic<int> frame_rows{0};
    /// The open card keys over its input (internal) or sends fill and key
    /// (external).
    std::atomic<bool> has_internal{false};
    std::atomic<bool> has_external{false};
    /// The open output can key: in BGRA, in a mode the keyer takes.
    std::atomic<bool> can_key{false};
    /// The keyer refused to turn on as that kind; it is not asked to again
    /// until the output starts again.
    std::atomic<bool> internal_refused{false};
    std::atomic<bool> external_refused{false};
    /// The keyer is on now.
    std::atomic<bool> keying{false};
    /// Keying over its input, what the card says of that input.
    std::atomic<Input> input{Input::Unknown};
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

    /// Keying is asked for as ``as_external`` and the open card can key so.
    [[nodiscard]] bool keys(bool as_external) const noexcept
    {
        if (!alpha || !can_key) {
            return false;
        }
        return as_external ? has_external && !external_refused
                           : has_internal && !internal_refused;
    }

    /// Everything about keying back to a closed card's.
    void reset_keying() noexcept
    {
        has_internal = false;
        has_external = false;
        can_key = false;
        internal_refused = false;
        external_refused = false;
        keying = false;
        input = Input::Unknown;
    }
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

void BmdSink::set_external_key(bool on)
{
    if (d_->external.exchange(on) == on) {
        return;
    }
    // Painted again: the writer switches the keyer over a clear frame, and
    // a fresh picture follows it.
    mark_dirty();
    emit statusChanged();
}

void BmdSink::set_premultiplied_fill(bool on)
{
    if (d_->premultiplied.exchange(on) != on) {
        mark_dirty();
    }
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
        return s;
    }
    if (!d_->alpha) {
        return s;
    }
    const bool external = d_->external;
    if (external ? d_->external_refused : d_->internal_refused) {
        s.error = QStringLiteral("The Blackmagic device's keyer would not turn on.");
    } else if (external && !d_->has_external) {
        s.error = QStringLiteral("This Blackmagic device cannot send fill and key.");
    } else if (!external && !d_->has_internal) {
        s.error = QStringLiteral("This Blackmagic device cannot key over its input.");
    } else if (!d_->can_key) {
        s.error = QStringLiteral("This Blackmagic device cannot key in %1.").arg(s.mode_name);
    } else if (!external && d_->keying) {
        switch (d_->input.load()) {
        case Impl::Input::NoSignal:
            s.error = QStringLiteral(
                "There is no signal on the Blackmagic device's input to key over.");
            break;
        case Impl::Input::OtherMode:
            s.error = QStringLiteral(
                          "The Blackmagic device's input is not in %1, so it cannot key over it.")
                          .arg(s.mode_name);
            break;
        case Impl::Input::Unknown:
            break;
        }
    }
    return s;
}

QColor BmdSink::letterbox_color() const
{
    // Transparent only where the card keys it: elsewhere the picture is sent
    // over black, as an output that is not keyed.
    return d_->keys(d_->external) ? QColor(Qt::transparent) : QColor(Qt::black);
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
    d_->reset_keying();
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
    d_->reset_keying();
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
    // Held while the output runs: what is set through it lasts that long.
    ComRef<IDeckLinkConfiguration> config;
    // What the card says of its input; null when it says nothing.
    ComRef<IDeckLinkStatus> card_status;
    BMDDisplayMode display_mode{};
    QString error;
    bool ok = false;
    bool audio_on_card = false;
    // The card takes BGRA (else 8-bit 4:2:2).
    bool bgra = true;
    // The keyer is on, and the card frame holds a picture painted for it or
    // the clear frame: never one painted opaque. ``on_external``: as fill
    // and key.
    bool keyer_on = false;
    bool on_external = false;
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
    // Turn the keyer on as ``external`` over a clear frame, so what it keys
    // first is nothing: the card's input alone, or a key of nothing, until a
    // picture painted for it comes - asked for at once, as a still slide
    // sends none of its own. Only once the clear frame is on air - never over
    // what was there - so a card that did not take it is asked again on the
    // next frame. A keyer that refuses is not asked to key so again; the
    // picture is then painted over black, as an output that is not keyed.
    const auto turn_keyer_on = [&](bool external) {
        filled = show_clear_frame(*output.get(), frame.get());
        if (!filled) {
            return;
        }
        if (keyer->Enable(external) == S_OK) {
            keyer->SetLevel(255);
            keyer_on = true;
            on_external = external;
            d_->keying = true;
        } else {
            (external ? d_->external_refused : d_->internal_refused) = true;
        }
        notify(true);
    };
    // Keying over its input, whether that input is one it can key over: a
    // signal, in the output's mode. Unknown when the card does not say - a
    // mode it could not detect included - so it never warns on a guess.
    const auto read_input = [&]() {
        using Input = Impl::Input;
        if (!card_status || !keyer_on || on_external) {
            return Input::Unknown;
        }
        bool locked = false;
        if (card_status->GetFlag(bmdDeckLinkStatusVideoInputSignalLocked, &locked) != S_OK) {
            return Input::Unknown;
        }
        if (!locked) {
            return Input::NoSignal;
        }
        int64_t detected = 0;
        if (card_status->GetInt(bmdDeckLinkStatusDetectedVideoInputMode, &detected) != S_OK) {
            return Input::Unknown;
        }
        const auto input_mode = std::uint32_t(detected);
        const std::uint32_t output_mode = display_mode;
        if (input_mode == 0 || input_mode == std::uint32_t(bmdModeUnknown)
            || bmd::same_signal(input_mode, output_mode)) {
            return Input::Unknown;
        }
        return Input::OtherMode;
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

        display_mode = bmd::display_mode_from_key(mode.key);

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
        // turned on, off or to the other kind while the output runs. It keys
        // BGRA alone.
        const BmdDeviceInfo info = bmd::describe(device.get());
        if (info.supports_internal_key || info.supports_external_key) {
            IDeckLinkKeyer* raw_keyer = nullptr;
            if (device->QueryInterface(IID_IDeckLinkKeyer, reinterpret_cast<void**>(&raw_keyer))
                    == S_OK
                && raw_keyer != nullptr) {
                keyer = ComRef<IDeckLinkKeyer>(raw_keyer);
                d_->has_internal = info.supports_internal_key;
                d_->has_external = info.supports_external_key;
                d_->can_key = pixel_format == bmdFormat8BitBGRA
                              && bmd::output_keys(*output.get(), display_mode);
            }
        }
        // Keyed over its input, the card is in the program's path: captions
        // and timecode come from the input, not the blank ones of the
        // graphic. A card without the setting keys as it does.
        if (info.supports_internal_key) {
            IDeckLinkConfiguration* raw_config = nullptr;
            if (device->QueryInterface(IID_IDeckLinkConfiguration,
                                       reinterpret_cast<void**>(&raw_config))
                    == S_OK
                && raw_config != nullptr) {
                config = ComRef<IDeckLinkConfiguration>(raw_config);
                config->SetInt(bmdDeckLinkConfigInternalKeyingAncillaryDataSource,
                               bmdInternalKeyingUsesAncillaryDataFromInputSignal);
            }
            // Asked whether there is a picture to key over.
            IDeckLinkStatus* raw_status = nullptr;
            if (device->QueryInterface(IID_IDeckLinkStatus, reinterpret_cast<void**>(&raw_status))
                    == S_OK
                && raw_status != nullptr) {
                card_status = ComRef<IDeckLinkStatus>(raw_status);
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
        if (const bool external = d_->external; keyer && d_->keys(external)) {
            turn_keyer_on(external);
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
    // The input is asked about on the first wake, and at once whenever the
    // keyer turns on, off or to the other kind.
    auto next_input_poll = std::chrono::steady_clock::time_point{};
    while (true) {
        auto next = d_->frames.wait(frame_period);
        if (next.stopped) {
            break;
        }
        const bool was_keyed = keyer_on;
        const bool was_external = on_external;
        // Keying follows the settings between frames, so the card never
        // restarts for them.
        const bool want_external = d_->external;
        const bool want_key = keyer && d_->keys(want_external);
        if (keyer_on && (!want_key || on_external != want_external)) {
            // Off, or to the other kind, which turns on below over a clear
            // frame of its own: it never keys a picture packed for this one.
            keyer->Disable();
            keyer_on = false;
            d_->keying = false;
            notify(true);
        }
        if (!keyer_on && want_key) {
            turn_keyer_on(want_external);
        }
        if (audio_on_card && (keyer_on != was_keyed || on_external != was_external)) {
            // The clear frames shown to turn the keyer took frames of the
            // sound the card holds: topped up before the picture's own show.
            write_audio(*output.get(), d_->drift, audio_target, audio_floats, audio_ints);
        }
        if (const auto now = std::chrono::steady_clock::now();
            now >= next_input_poll || keyer_on != was_keyed || on_external != was_external) {
            next_input_poll = now + k_input_poll;
            if (const auto input = read_input(); d_->input.exchange(input) != input) {
                notify(false);
            }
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
                // Internal keying takes straight alpha; fill and key
                // premultiplied (shaped) or straight, as the operator says.
                const BgraAlpha alpha = !keyer_on ? BgraAlpha::Opaque
                                        : on_external && d_->premultiplied
                                            ? BgraAlpha::Premultiplied
                                            : BgraAlpha::Straight;
                filled = fill_card_frame(image, bgra, alpha,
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
    card_status.reset();
    config.reset();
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
