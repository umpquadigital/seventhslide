// The app's live receivers (see live_receiver.hpp): NDI, capture devices and
// streams through FFmpeg, and DeckLink inputs.

#include "live_receiver.hpp"

#include "ffmpeg_live_input.hpp"

#include <seventhslide/render/bmd_input.hpp>
#include <seventhslide/render/ndi_receive.hpp>
#include <seventhslide/render/ndi_runtime.hpp>

#include <QMetaObject>
#include <QTimer>

#include <seventhslide/audio/stream_source.hpp>

#include <atomic>
#include <map>
#include <memory>
#include <utility>

namespace seventhslide::app {
namespace {

/// How often a receiver with no picture yet looks again at why it has none.
constexpr int k_watch_ms = 500;

/// What a receiver says of itself, from the reader it receives through.
template<typename Reader>
[[nodiscard]] LiveReceiver::Stats stats_of(const Reader& reader)
{
    return {reader.frame().size(), reader.frame_rate()};
}

/// What the app's receivers share. Pictures arrive on a receiving thread;
/// each is announced on the GUI thread (at most one announcement waiting at a
/// time) and kept there, so the last stays when the source stops sending, or
/// when the input it came from is made again. A receiver that has had no
/// picture for k_live_lost_ms, since it opened or since its last, is lost
/// until one comes. Until the first picture, why there is none is read every
/// k_watch_ms; from then on ``problem()`` is empty and nothing polls.
class HeldReceiver : public LiveReceiver {
public:
    HeldReceiver()
    {
        connect(&watch_, &QTimer::timeout, this, [this] { recheck(); });
        watch_.start(k_watch_ms);
        lose_.setSingleShot(true);
        connect(&lose_, &QTimer::timeout, this, [this] { set_lost(true); });
        lose_.start(k_live_lost_ms);
    }

    [[nodiscard]] QImage frame() const final { return held_; }
    [[nodiscard]] QString problem() const final { return held_.isNull() ? why() : QString(); }
    [[nodiscard]] bool lost() const final { return lost_; }
    [[nodiscard]] audio::AudioSource* sound() final { return &sound_; }

protected:
    /// The receiving side's latest picture; null when it has none.
    [[nodiscard]] virtual QImage latest() const = 0;
    /// Why there is no picture.
    [[nodiscard]] virtual QString why() const = 0;

    /// The receiving thread: a new picture.
    void post()
    {
        if (posted_.exchange(true)) {
            return;
        }
        QMetaObject::invokeMethod(
            this,
            [this] {
                posted_ = false;
                take();
            },
            Qt::QueuedConnection);
    }

    /// What ``problem()`` says may have changed: announced if it has.
    void recheck()
    {
        if (const auto now = problem(); now != said_) {
            said_ = now;
            emit problemChanged();
        }
    }

    audio::StreamSource sound_;

private:
    void take()
    {
        QImage next = latest();
        if (next.isNull()) {
            return;  // announced by an input since made again
        }
        held_ = std::move(next);
        lose_.start(k_live_lost_ms);
        watch_.stop();
        // Not lost before the new picture is announced, so an output showing
        // clear goes straight to that picture.
        set_lost(false);
        emit frameChanged();
        recheck();
    }

    void set_lost(bool lost)
    {
        if (lost_ != lost) {
            lost_ = lost;
            emit lostChanged();
        }
    }

    QTimer watch_;
    /// Runs out after k_live_lost_ms with no picture.
    QTimer lose_;
    std::atomic<bool> posted_{false};
    QImage held_;
    bool lost_ = false;
    QString said_;
};

/// An NDI source, received on the NdiReceiver's thread. NDI finds the source
/// again by itself when it comes back.
class NdiLiveReceiver final : public HeldReceiver {
public:
    NdiLiveReceiver(const model::LiveSource& source, LiveQuality quality)
        : name_(QString::fromStdString(source.name))
    {
        receiver_ = std::make_unique<render::NdiReceiver>(
            source.name, [this] { post(); }, sound_,
            quality == LiveQuality::Preview ? render::NdiReceiver::Bandwidth::Preview
                                            : render::NdiReceiver::Bandwidth::Full);
        recheck();
    }

    ~NdiLiveReceiver() override
    {
        // Its thread stops before anything it calls back into goes.
        receiver_.reset();
    }

    [[nodiscard]] Stats stats() const override { return stats_of(*receiver_); }

private:
    [[nodiscard]] QImage latest() const override { return receiver_->frame(); }
    [[nodiscard]] QString why() const override
    {
        if (!render::ndi_runtime_available()) {
            return render::ndi_missing_message();
        }
        if (!receiver_->available()) {
            return tr("This NDI runtime cannot receive sources.");
        }
        return tr("Waiting for “%1” on the network.").arg(name_);
    }

    QString name_;
    std::unique_ptr<render::NdiReceiver> receiver_;
};

/// A capture device or a stream, read through FFmpeg.
class FfmpegLiveReceiver final : public HeldReceiver {
public:
    /// ``waiting``: what ``problem()`` says while the input gives no reason.
    FfmpegLiveReceiver(QString name, FfmpegLiveInput::Spec spec, QString waiting)
        : name_(std::move(name))
        , waiting_(std::move(waiting))
    {
        input_ = std::make_unique<FfmpegLiveInput>(std::move(spec), [this] { post(); }, sound_);
        recheck();
    }

    ~FfmpegLiveReceiver() override { input_.reset(); }

    [[nodiscard]] Stats stats() const override { return stats_of(*input_); }

private:
    [[nodiscard]] QImage latest() const override { return input_->frame(); }
    [[nodiscard]] QString why() const override
    {
        if (input_->device_missing()) {
            return tr("Waiting for \u201c%1\u201d to be plugged in.").arg(name_);
        }
        const auto problem = QString::fromStdString(input_->problem());
        return problem.isEmpty() ? waiting_
                                 : QStringLiteral("\u201c%1\u201d: %2").arg(name_, problem);
    }

    QString name_;
    QString waiting_;
    std::unique_ptr<FfmpegLiveInput> input_;
};

/// A DeckLink input, by its device's name. Not connected (or the driver not
/// installed, or the input in use), it is looked for every two seconds until
/// it is.
class DeckLinkLiveReceiver final : public HeldReceiver {
public:
    explicit DeckLinkLiveReceiver(const model::LiveSource& source)
        : name_(QString::fromStdString(source.name))
    {
        connect(&look_, &QTimer::timeout, this, [this] {
            // A receiver that never started is made again; the sound it
            // feeds stays the one the stack's strip holds.
            if (!receiver_->available()) {
                open();
            }
        });
        look_.start(FfmpegLiveInput::k_retry_ms);
        open();
        recheck();
    }

    ~DeckLinkLiveReceiver() override { receiver_.reset(); }

    [[nodiscard]] Stats stats() const override { return stats_of(*receiver_); }

private:
    [[nodiscard]] QImage latest() const override { return receiver_->frame(); }
    [[nodiscard]] QString why() const override { return receiver_->problem(); }

    void open()
    {
        receiver_.reset();
        receiver_ = std::make_unique<render::BmdReceiver>(name_, [this] { post(); }, sound_);
    }

    QString name_;
    QTimer look_;
    std::unique_ptr<render::BmdReceiver> receiver_;
};

} // namespace

LiveReceiverFactory live_receiver_factory(CaptureDeviceLister devices)
{
    return [devices = std::move(devices)](const model::LiveSource& source,
                                          LiveQuality quality) -> std::unique_ptr<LiveReceiver> {
        if (source.kind == model::k_live_kind_ndi) {
            return std::make_unique<NdiLiveReceiver>(source, quality);
        }
        const QString name = QString::fromStdString(source.name);
        if (source.kind == model::k_live_kind_device) {
            // A device has no smaller stream: its thumbnail is the picture.
            return std::make_unique<FfmpegLiveReceiver>(
                name,
                FfmpegLiveInput::Spec{.format = capture_input_format(),
                                      .device = source.name,
                                      .lister = devices,
                                      .real_time = true},
                LiveReceiver::tr("Waiting for \u201c%1\u201d.").arg(name));
        }
        if (source.kind == model::k_live_kind_decklink) {
            return std::make_unique<DeckLinkLiveReceiver>(source);
        }
        if (source.kind == model::k_live_kind_stream && !source.url.empty()) {
            // A stalled stream is noticed within five seconds, and an RTSP
            // camera's pictures come over TCP, which loses none to the network.
            std::map<std::string, std::string> options{{"rw_timeout", "5000000"}};
            if (source.url.starts_with("rtsp")) {
                options.emplace("rtsp_transport", "tcp");
            }
            return std::make_unique<FfmpegLiveReceiver>(
                name,
                FfmpegLiveInput::Spec{.url = source.url,
                                      .options = std::move(options),
                                      .real_time = arrives_in_real_time(source.url)},
                LiveReceiver::tr("Connecting to \u201c%1\u201d.").arg(name));
        }
        return nullptr;
    };
}

} // namespace seventhslide::app
