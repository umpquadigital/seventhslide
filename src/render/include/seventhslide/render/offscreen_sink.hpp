#pragma once

// Shared base for offscreen audience sinks (destinations that render into a
// transport instead of onto a QScreen): v4l2loopback virtual cameras, NDI
// senders, Blackmagic DeckLink cards and SRT streams.
// Seam: Qt Gui only. Transport specifics live in the subclass.

#include "seventhslide/geom/canvas.hpp"
#include "seventhslide/layout/qt_font_faces.hpp"
#include "seventhslide/render/output_view.hpp"
#include "seventhslide/render/scene_presenter.hpp"
#include "seventhslide/scene/scene_frame.hpp"

#include <QColor>
#include <QImage>
#include <QObject>
#include <QRgb>
#include <QSize>
#include <QString>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

class QTimer;

namespace seventhslide::audio {
class Mixer;
}

namespace seventhslide::render {

/// Round down to an even dimension, floored at 2. Most video transports
/// (YUYV 4:2:2, NDI UYVY) cannot carry odd widths.
[[nodiscard]] int even_dim(int n);

/// The first tick after ``now`` (since the clock's start) of a beat every
/// ``period`` from that start: destinations of one period tick together, so
/// they can share a composite.
[[nodiscard]] std::chrono::steady_clock::time_point next_beat(
    std::chrono::steady_clock::time_point now, std::chrono::nanoseconds period) noexcept;

/// When a destination that ticks every ``period`` ticks next, its tick due at
/// ``due`` having come at ``now``: a period after it was due, so what each is
/// late by never adds up. A whole period behind or more, it goes on at the
/// beat's next tick (``next_beat``) rather than make up for what it missed.
[[nodiscard]] std::chrono::steady_clock::time_point next_tick_due(
    std::chrono::steady_clock::time_point due, std::chrono::nanoseconds period,
    std::chrono::steady_clock::time_point now) noexcept;

/**
 * SceneFrame -> offscreen transport.
 *
 * Owns the transport and the delivery cadence; what to show and how to draw it
 * belongs to a ScenePresenter. A ~30 fps timer keeps re-delivering the last
 * frame so receivers see a live stream on a static slide.
 *
 * A sink makes its own presenter, so one works standalone. Destinations that
 * share an output are given a shared presenter instead (see
 * ``set_presenter``), and then the scene is composited once for all of them
 * rather than once each - and its background images decoded once.
 *
 * Transitions come from the presenter, using the same fade state machine and
 * easing curve audience windows use, so a cross-fade looks the same on an NDI
 * receiver as it does in the operator preview.
 *
 * Subclasses implement only the transport: ``on_start`` / ``on_stop`` /
 * ``deliver``. ``deliver`` is told whether the image actually changed, so a
 * sink with an expensive encode (YUYV) can cache its encoded buffer and skip
 * the work on keepalive ticks.
 *
 * The picture is asked of the presenter without waiting (``request``): its
 * thread composites, and ``deliver`` is called back on this thread a moment
 * later. One request is in flight at a time; a tick meanwhile asks again
 * once it lands.
 *
 * Lifetime: a subclass destructor MUST call ``stop()`` itself. The base
 * destructor cannot, because ``on_stop()`` is virtual and the subclass is
 * already gone by then.
 */
class OffscreenSink : public QObject {
    Q_OBJECT

public:
    /// The keepalive's cadence unless a sink has its own: 33 ms, about 30 a
    /// second.
    static constexpr int k_keepalive_ms = 33;

    ~OffscreenSink() override;

    /// Open the transport for an output of ``size``: at (or near) that, or at
    /// its view's part of it (``set_view``). ``target`` is the sink key: a
    /// device path for virtual cameras, a source name for NDI.
    bool start(const QString& target, QSize size);
    void stop();

    [[nodiscard]] bool is_live() const noexcept { return live_; }
    [[nodiscard]] QString target() const { return target_; }
    [[nodiscard]] QString last_error() const { return last_error_; }
    [[nodiscard]] QSize output_size() const noexcept { return size_; }

    /// Show ``frame``. Starts a cross-fade when the theme asks for one and the
    /// outgoing frame is compatible; otherwise snaps.
    void present(scene::SharedSceneFrame frame);
    /// The presenter was given a new frame by its owner (a shared presenter):
    /// follow its canvas size and deliver.
    void presentation_changed();
    void set_background_video_frame(QImage frame);
    /// The sources' latest pictures: videos, pages, live sources (see
    /// ScenePresenter::set_source_frames).
    void set_source_frames(const SourceFrames& frames);
    void set_static_root(std::filesystem::path root);
    void set_font_faces(const layout::QtFontFaces* faces) noexcept
    {
        presenter_->set_font_faces(faces);
    }
    /// For tests: freeze the fade clocks and drive progress directly, so a
    /// transition can be inspected without waiting on the wall clock.
    void set_fade_progress_for_test(double t);

    [[nodiscard]] bool is_fading() const noexcept { return presenter_->is_fading(); }

    /// What the destination list shows about a running sink. A transport
    /// leaves the fields it has nothing to say about at their defaults.
    struct Status {
        /// Receivers connected (NDI); -1 when unknown.
        int receivers = -1;
        /// Program / preview tally from a downstream switcher (NDI).
        bool on_program = false;
        bool on_preview = false;
        /// The broadcast mode a fixed-format transport opened (Blackmagic).
        QString mode_name;
        /// The transport's own keyer is on (Blackmagic).
        bool keying = false;
        /// A stream's (SRT): where it is ("waiting", "sending", ... as
        /// stream::state_name says), the encoder it opened and whether that
        /// is hardware, its bitrate, and why it is retrying or failed.
        QString stream_state;
        QString encoder;
        bool hardware_encoder = false;
        int bitrate_kbps = 0;
        QString error;
        /// The picture is keyed and nothing in it is see-through: keyed, it
        /// covers the whole program (``solid_key``). Filled by
        /// OutputWindowHost::sink_status, not by a sink's own ``status``.
        bool solid_key = false;
    };
    /// What the sink says now. A sink whose status can change on its own (a
    /// receiver connecting) says so with ``statusChanged``.
    [[nodiscard]] virtual Status status() const { return {}; }

    /// The last picture was asked for keyed (over a transparent letterbox)
    /// and nothing in it is see-through, sampled on a grid. Says so with
    /// ``statusChanged``. False while not live or sending no pictures.
    [[nodiscard]] bool solid_key() const noexcept { return solid_key_; }

    /// Send an alpha channel over a transparent background, so a downstream
    /// switcher can key the output. A transport that cannot carry alpha
    /// ignores it. NDI and Blackmagic take it at once on a live sink.
    virtual void set_alpha_enabled(bool /*on*/) {}

    /// Send output ``output_id``'s mix from ``mixer`` with the pictures (the
    /// destination's "Send audio"). Null, or ``on`` false, sends pictures
    /// only. Takes effect at once on a live sink. ``mixer`` must outlive the
    /// sink, or be taken back first (``set_audio(nullptr, ...)``). A
    /// transport that carries no sound ignores it.
    virtual void set_audio(audio::Mixer* /*mixer*/, std::string /*output_id*/, bool /*on*/) {}
    /// Sending sound now: live, given a mixer, switched on, and able to.
    [[nodiscard]] virtual bool sending_audio() const { return false; }

    /// Draw no taller than ``max_height`` (0: the size of the output, or of
    /// its view's part), in that shape: see ``destination_send_size``. The transport's own
    /// limits apply after (``negotiate_size``). A live sink resizes at once.
    void set_max_height(int max_height);

    /// Send ``view``'s part of the output (all of it by default), at the
    /// part's size in canvas pixels: a quarter of a 1920x1080 output sends
    /// 960x540. ``max_height`` and the transport's limits apply after; a
    /// transport of a fixed size (Blackmagic) shows the part inside it. A
    /// live sink resizes at once. Taken as it is drawn (``as_drawn``).
    void set_view(const OutputView& view);

    /// Send pictures (on by default). Off draws and delivers nothing, so a
    /// transport that carries sound sends that alone. Takes effect at once
    /// on a live sink.
    void set_video_enabled(bool on);

    /// Draw from ``presenter`` instead of this sink's own. Not owned, and it
    /// must outlive the sink. Set before ``start`` so the first composite is
    /// already shared.
    void set_presenter(ScenePresenter* presenter);
    [[nodiscard]] ScenePresenter& presenter() noexcept { return *presenter_; }

signals:
    /// ``status`` changed on its own: receivers came or went, a stream
    /// connected or lost its receiver.
    void statusChanged();

protected:
    explicit OffscreenSink(QObject* parent = nullptr);

    /// Open the transport. ``target()`` is already set; ``size`` is the
    /// negotiated size. Set ``last_error`` on failure. May call
    /// ``set_output_size`` if the transport picks a different size.
    virtual bool on_start(QSize size) = 0;

    /// Close the transport. Must be safe to call when never started.
    virtual void on_stop() = 0;

    /// Hand one rendered frame to the transport, on the GUI thread.
    /// ``changed`` is false on keepalive ticks where the image is byte-for-byte
    /// the one passed last time. The image is the presenter's: a sink that
    /// keeps it (to convert it on a thread of its own) makes the presenter
    /// paint the next one into its spare buffer, so it lets go once done.
    virtual void deliver(const QImage& image, bool changed) = 0;

    /// Retarget a live transport to a new canvas size. The default accepts any
    /// size (NDI carries per-frame dimensions); sinks that must renegotiate a
    /// fixed format override this. Returning false keeps the previous size
    /// rather than dropping the stream.
    virtual bool on_resize(QSize size);

    /// The size this sink can actually carry for a requested canvas size.
    [[nodiscard]] virtual QSize negotiate_size(QSize want) const;

    /// Background for letterbox bars and for the no-frame fill. Sinks that
    /// carry alpha may return a transparent color.
    [[nodiscard]] virtual QColor letterbox_color() const { return QColor(Qt::black); }

    /// Keepalive cadence, kept without drift (``next_tick_due``). Read when
    /// the transport opens.
    [[nodiscard]] virtual std::chrono::nanoseconds tick_interval() const
    {
        return std::chrono::milliseconds(k_keepalive_ms);
    }

    void set_last_error(QString text) { last_error_ = std::move(text); }
    void set_output_size(QSize size) { size_ = size; }
    void mark_dirty() { dirty_ = true; }

    /// Ask for the picture and deliver it when it comes. No-op when not
    /// live, or with video off.
    void tick();
    /// A picture has been asked for and not delivered yet.
    [[nodiscard]] bool delivering() const noexcept { return in_flight_; }
    /// Inside ``deliver``: the letterbox the picture was asked with, which
    /// may be other than ``letterbox_color`` now when that changed while it
    /// was being painted.
    [[nodiscard]] QColor picture_letterbox() const { return QColor::fromRgba(picture_letterbox_); }

private:
    /// What a picture was asked for with (``tick``).
    struct Asked {
        std::uint64_t run = 0;
        std::uint64_t revision = 0;
        bool changed = false;
        /// A transition was running.
        bool fading = false;
        QSize size;
        QRgb letterbox = 0;
        OutputView view;
    };
    /// The picture ``tick`` asked for has come: deliver it, unless the sink
    /// stopped, started again or changed size or view meanwhile.
    void take_picture(const Asked& asked, QImage image);

    /// ``solid_key`` is now ``solid``; a change is signalled.
    void set_solid_key(bool solid);

    /// The size to draw at for the full size ``full_size_``: the view's part
    /// of it, limited by ``max_height_``, then as the transport can carry it.
    [[nodiscard]] QSize wanted_size() const;
    /// A live sink moves to ``wanted_size`` when that changed.
    void follow_size();
    /// The keepalive timer runs while live and sending pictures.
    void sync_timer();
    /// Set the timer, which takes whole milliseconds, for ``due_``.
    void arm_timer();

    QTimer* timer_ = nullptr;
    /// The keepalive's period (``tick_interval``), and when its next tick is
    /// due: set when the keepalive starts, then moved on by its own ticks
    /// alone, not by those a change asks for.
    std::chrono::nanoseconds period_ = std::chrono::milliseconds(k_keepalive_ms);
    std::chrono::steady_clock::time_point due_;
    bool live_ = false;
    bool dirty_ = true;
    QString target_;
    QString last_error_;
    QSize size_{geom::k_reference_canvas.width, geom::k_reference_canvas.height};
    /// What it would draw at in full: the size it was started at, then each
    /// presented frame's canvas.
    QSize full_size_{geom::k_reference_canvas.width, geom::k_reference_canvas.height};
    int max_height_ = 0;
    OutputView view_;
    bool video_ = true;
    bool solid_key_ = false;

    /// Presentation revision last delivered, so a sink knows the picture moved
    /// without keeping dirty state of its own.
    std::uint64_t seen_revision_ = 0;
    /// The letterbox of the picture being delivered (``picture_letterbox``).
    QRgb picture_letterbox_ = 0;
    /// A picture is on its way (``tick``), and another tick came meanwhile.
    bool in_flight_ = false;
    bool again_ = false;
    /// Counts starts and stops, so a picture asked for before one is dropped.
    std::uint64_t run_ = 0;

    /// Used unless a shared one is installed; ``presenter_`` points at whichever
    /// is in force and is never null.
    std::unique_ptr<ScenePresenter> own_presenter_;
    ScenePresenter* presenter_ = nullptr;
    /// This sink at ``presenter_``, while it is started with its picture on.
    std::shared_ptr<PresenterSeat> seat_;
};

}  // namespace seventhslide::render
