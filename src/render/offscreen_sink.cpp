#include <seventhslide/render/offscreen_sink.hpp>

#include <seventhslide/render/destination.hpp>

#include <QImage>
#include <QRgb>
#include <QTimer>

#include <algorithm>
#include <chrono>
#include <utility>

namespace seventhslide::render {
namespace {

/// No point of ``image`` is see-through: alpha 255 at the centre of every
/// cell of a 16 x 9 grid. Sampled, so a hole smaller than a cell can be
/// missed; a picture over a transparent background never covers.
[[nodiscard]] bool covers_frame(const QImage& image)
{
    if (image.isNull()) {
        return false;
    }
    if (!image.hasAlphaChannel()) {
        return true;
    }
    constexpr int k_cols = 16;
    constexpr int k_rows = 9;
    for (int row = 0; row < k_rows; ++row) {
        const int y = (2 * row + 1) * image.height() / (2 * k_rows);
        for (int col = 0; col < k_cols; ++col) {
            const int x = (2 * col + 1) * image.width() / (2 * k_cols);
            if (qAlpha(image.pixel(x, y)) != 255) {
                return false;
            }
        }
    }
    return true;
}

}  // namespace

int even_dim(int n)
{
    n = std::max(2, n);
    return n & ~1;
}

std::chrono::steady_clock::time_point next_beat(std::chrono::steady_clock::time_point now,
                                                std::chrono::nanoseconds period) noexcept
{
    Q_ASSERT(period.count() > 0);
    return now - now.time_since_epoch() % period + period;
}

std::chrono::steady_clock::time_point next_tick_due(std::chrono::steady_clock::time_point due,
                                                    std::chrono::nanoseconds period,
                                                    std::chrono::steady_clock::time_point now) noexcept
{
    const auto next = due + period;
    return next > now ? next : next_beat(now, period);
}

OffscreenSink::OffscreenSink(QObject* parent)
    : QObject(parent)
    , own_presenter_(std::make_unique<ScenePresenter>())
    , presenter_(own_presenter_.get())
{
    timer_ = new QTimer(this);
    timer_->setTimerType(Qt::PreciseTimer);
    timer_->setSingleShot(true);
    connect(timer_, &QTimer::timeout, this, [this]() {
        // Armed before the tick, so a stop the tick leads to is kept.
        due_ = next_tick_due(due_, period_, std::chrono::steady_clock::now());
        arm_timer();
        tick();
    });
}

OffscreenSink::~OffscreenSink()
{
    // Subclasses call stop() from their own destructor; on_stop() cannot be
    // dispatched from here. Just make sure the timer is quiet.
    if (timer_ != nullptr) {
        timer_->stop();
    }
}

void OffscreenSink::set_presenter(ScenePresenter* presenter)
{
    if (presenter == nullptr || presenter == presenter_) {
        return;
    }
    presenter_ = presenter;
    // Seated at the presenter it draws from now, and at no other.
    if (seat_) {
        seat_ = presenter_->seat();
    }
    own_presenter_.reset();
    seen_revision_ = 0;
    mark_dirty();
}

QSize OffscreenSink::negotiate_size(QSize want) const
{
    return {even_dim(want.width() > 0 ? want.width() : geom::k_reference_canvas.width),
            even_dim(want.height() > 0 ? want.height() : geom::k_reference_canvas.height)};
}

bool OffscreenSink::on_resize(QSize size)
{
    set_output_size(size);
    mark_dirty();
    return true;
}

QSize OffscreenSink::wanted_size() const
{
    const PixelRect part = region_pixels(full_size_.width(), full_size_.height(), view_.region);
    QSize want = destination_send_size(QSize(part.width, part.height), max_height_);
    // An odd side of a part with more of the canvas beside it is made even by
    // a pixel more, not less (as ``negotiate_size`` would): that pixel is
    // taken from beside the part, so it is still copied, where one fewer
    // would scale the whole composite down by a pixel.
    if (want.width() % 2 != 0 && part.width < full_size_.width()) {
        want.rwidth() += 1;
    }
    if (want.height() % 2 != 0 && part.height < full_size_.height()) {
        want.rheight() += 1;
    }
    return negotiate_size(want);
}

void OffscreenSink::follow_size()
{
    const QSize want = wanted_size();
    if (live_ && video_ && want != size_) {
        // A failed resize keeps the previous format rather than dropping
        // the stream out from under a live audience.
        on_resize(want);
    }
}

void OffscreenSink::sync_timer()
{
    if (live_ && video_) {
        due_ = next_beat(std::chrono::steady_clock::now(), period_);
        arm_timer();
    } else {
        timer_->stop();
    }
}

void OffscreenSink::arm_timer()
{
    const auto left = due_ - std::chrono::steady_clock::now();
    timer_->start(std::max(std::chrono::milliseconds(0),
                           std::chrono::ceil<std::chrono::milliseconds>(left)));
}

void OffscreenSink::set_max_height(int max_height)
{
    max_height = std::max(0, max_height);
    if (max_height == max_height_) {
        return;
    }
    max_height_ = max_height;
    follow_size();
    if (live_) {
        tick();
    }
}

void OffscreenSink::set_view(const OutputView& view)
{
    const OutputView drawn = as_drawn(view);
    if (drawn == view_) {
        return;
    }
    view_ = drawn;
    mark_dirty();
    follow_size();
    if (live_) {
        tick();
    }
}

void OffscreenSink::set_video_enabled(bool on)
{
    if (on == video_) {
        return;
    }
    video_ = on;
    sync_timer();
    if (!on) {
        // Sound alone paints nothing: its size no longer counts, and there
        // is no picture to key.
        seat_.reset();
        set_solid_key(false);
    } else if (live_) {
        seat_ = presenter_->seat();
    }
    if (on) {
        // Back to the current picture, at the size it has now.
        mark_dirty();
        follow_size();
        tick();
    }
}

bool OffscreenSink::start(const QString& target, QSize size)
{
    stop();
    last_error_.clear();
    target_ = target;
    full_size_ = size;
    size_ = wanted_size();
    if (!on_start(size_)) {
        target_.clear();
        return false;
    }
    live_ = true;
    dirty_ = true;
    seen_revision_ = 0;
    ++run_;
    in_flight_ = false;
    again_ = false;
    period_ = tick_interval();
    if (video_) {
        seat_ = presenter_->seat();
    }
    tick();
    sync_timer();
    return true;
}

void OffscreenSink::stop()
{
    if (timer_ != nullptr) {
        timer_->stop();
    }
    on_stop();
    live_ = false;
    solid_key_ = false;
    // Its shape is no longer kept composited for it.
    seat_.reset();
    target_.clear();
    ++run_;
    in_flight_ = false;
    again_ = false;
    // Settle whatever was in flight but keep the frame itself: a restart (an
    // alpha change, a format renegotiation) should come back on the current
    // slide, not replay half a fade against a stale clock. Only for a presenter
    // we own - a shared one still has live destinations drawing from it.
    if (own_presenter_) {
        own_presenter_->settle();
    }
}

void OffscreenSink::present(scene::SharedSceneFrame frame)
{
    presenter_->present(std::move(frame));
    presentation_changed();
}

void OffscreenSink::presentation_changed()
{
    const scene::SceneFrame* frame = presenter_->current_frame();
    if (frame != nullptr && frame->canvas_width > 0 && frame->canvas_height > 0) {
        full_size_ = QSize(frame->canvas_width, frame->canvas_height);
        follow_size();
    }
    if (live_) {
        tick();
    }
}

void OffscreenSink::set_fade_progress_for_test(double t)
{
    presenter_->set_fade_progress_for_test(t);
    if (live_) {
        tick();
    }
}

void OffscreenSink::set_source_frames(const SourceFrames& frames)
{
    presenter_->set_source_frames(frames);
}

void OffscreenSink::set_background_video_frame(QImage frame)
{
    presenter_->set_background_video_frame(std::move(frame));
}

void OffscreenSink::set_static_root(std::filesystem::path root)
{
    presenter_->set_static_root(std::move(root));
}

void OffscreenSink::set_solid_key(bool solid)
{
    if (std::exchange(solid_key_, solid) != solid) {
        emit statusChanged();
    }
}

void OffscreenSink::tick()
{
    if (!live_ || !video_ || !seat_) {
        return;
    }
    // While a transition runs the presentation moves on every step, so
    // ``changed`` stays true for its duration and a sink with an expensive
    // encode re-encodes for exactly that long.
    presenter_->advance();
    if (in_flight_) {
        again_ = true;  // asked again once the picture in hand arrives
        return;
    }
    const std::uint64_t revision = presenter_->revision();
    const bool changed = dirty_ || revision != seen_revision_;
    dirty_ = false;
    in_flight_ = true;
    const QSize size = size_;
    const QColor letterbox = letterbox_color();
    // Shared with every other destination on this output that asks for the same
    // size and letterbox; the first one here composites, the rest are handed
    // the same buffer. Deliberately not held in a member afterwards: a lasting
    // shallow copy would make the presenter's next paint detach, which is
    // exactly the buffer reuse we are here for.
    presenter_->request(*seat_, size, letterbox, view_, this,
                        [this, asked = Asked{run_, revision, changed, presenter_->is_fading(),
                                             size, letterbox.rgba(), view_}](
                            QImage image) {
                            take_picture(asked, std::move(image));
                        });
}

void OffscreenSink::take_picture(const Asked& asked, QImage image)
{
    if (asked.run != run_) {
        return;  // asked for before a stop or a start
    }
    in_flight_ = false;
    // A tick came meanwhile, or the size or view changed: ask again now.
    // Anything else waits for the timer.
    const bool stale = asked.size != size_ || asked.view != view_;
    bool again = std::exchange(again_, false) || stale;
    if (!live_ || !video_ || stale || image.isNull()) {
        // Not delivered: the next one counts as changed.
        dirty_ = true;
        again = again && live_ && video_;
    } else {
        seen_revision_ = asked.revision;
        picture_letterbox_ = asked.letterbox;
        deliver(image, asked.changed);
        // Asked over a transparent letterbox: the picture is to be keyed.
        // Not mid-transition, where one opaque background dissolving into
        // another is see-through for a moment: the settled pictures say.
        if (asked.changed && !asked.fading) {
            set_solid_key(qAlpha(asked.letterbox) == 0 && covers_frame(image));
        }
    }
    if (again) {
        tick();
    }
}

}  // namespace seventhslide::render
