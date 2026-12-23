#include <seventhslide/render/presenter_view.hpp>

#include <seventhslide/render/destination.hpp>
#if SEVENTHSLIDE_RENDER_RHI
#include <seventhslide/render/picture_texture.hpp>
#endif
#include <seventhslide/render/scene_presenter.hpp>

#include <QMetaObject>
#include <QQuickWindow>
#include <QSGSimpleRectNode>
#include <QSGSimpleTextureNode>
#include <QSGTexture>
#include <QTransform>

#include <algorithm>
#include <utility>

namespace seventhslide::render {
namespace {

/// A picture's node. Owns exactly the texture it shows, replacing and
/// deleting it explicitly (on the render thread, where nodes live).
class SurfaceNode final : public QSGSimpleTextureNode {
public:
    SurfaceNode()
    {
        setOwnsTexture(false);
        setFiltering(QSGTexture::Linear);
    }
    ~SurfaceNode() override { delete texture_; }
    SurfaceNode(const SurfaceNode&) = delete;
    SurfaceNode& operator=(const SurfaceNode&) = delete;

    /// Show ``picture`` in ``window``, if it does not already: on a graphics
    /// API, in the texture shown now while it fits; on the software renderer,
    /// which draws only its own textures, in a new one.
    void show(QImage picture, QQuickWindow& window)
    {
        if (picture.cacheKey() == shown_) {
            return;
        }
        shown_ = picture.cacheKey();
#if SEVENTHSLIDE_RENDER_RHI
        if (window.rhi() != nullptr) {
            if (auto* kept = dynamic_cast<PictureTexture*>(texture_);
                kept != nullptr && kept->fits(picture)) {
                kept->set_picture(std::move(picture));
                markDirty(QSGNode::DirtyMaterial);  // the same texture, with new pixels
                return;
            }
            replace(new PictureTexture(std::move(picture)));
            return;
        }
#endif
        replace(window.createTextureFromImage(picture));
    }

private:
    void replace(QSGTexture* texture)
    {
        setTexture(texture);
        delete texture_;
        texture_ = texture;
    }

    QSGTexture* texture_ = nullptr;
    /// The picture's ``QImage::cacheKey``.
    qint64 shown_ = 0;
};

/// The composite, over the video it has a hole for, if any.
class LayersNode final : public QSGNode {
public:
    LayersNode() { appendChildNode(composite_); }

    void show(PresentedLayers layers, QQuickWindow& window)
    {
        size_ = layers.image.size();
        target_ = layers.target;
        source_ = layers.source;
        composite_->show(std::move(layers.image), window);
        if (layers.video.isNull()) {
            delete video_;  // which takes it out of this node
            video_ = nullptr;
        } else if (video_ != nullptr) {
            video_->show(std::move(layers.video), window);
        } else {
            // Added with its texture: the software renderer reads it then.
            video_ = new SurfaceNode();
            video_->show(std::move(layers.video), window);
            prependChildNode(video_);
        }
    }

    /// Over ``item``, the video past its hole by a pixel or two of the
    /// composite on each side: the composite is opaque there, and the hole's
    /// edges may fall between pixels, in it or on the screen.
    void place(const QRectF& item)
    {
        composite_->setRect(item);
        if (video_ == nullptr) {
            return;
        }
        const QRectF whole(QPointF(0, 0), QSizeF(size_));
        const QRectF drawn = QRectF(target_.toAlignedRect().adjusted(-1, -1, 1, 1)) & whole;
        video_->setRect(QTransform::fromTranslate(item.x(), item.y())
                            .scale(item.width() / whole.width(), item.height() / whole.height())
                            .mapRect(drawn));
        video_->setSourceRect(QTransform::fromTranslate(source_.x(), source_.y())
                                  .scale(source_.width() / target_.width(),
                                         source_.height() / target_.height())
                                  .translate(-target_.x(), -target_.y())
                                  .mapRect(drawn));
    }

private:
    SurfaceNode* const composite_ = new SurfaceNode();
    SurfaceNode* video_ = nullptr;
    /// The composite's size, and the hole and what fills it as in
    /// ``PresentedLayers``.
    QSize size_;
    QRectF target_;
    QRectF source_;
};

}  // namespace

PresenterView::PresenterView(QQuickItem* parent, PresenterSeat::Role role)
    : role_(role)
    , timer_(new BeatTimer(this))
{
    setFlag(ItemHasContents, true);
    // The beat every destination of its rate keeps (see OffscreenSink).
    // Started by ``tick`` when something moves.
    connect(timer_, &BeatTimer::tick, this, &PresenterView::tick);
    // Not given to QQuickItem's constructor: ``itemChange`` is not this
    // class's until that is done, and would miss the parent's window.
    setParent(parent);
    setParentItem(parent);
}

void PresenterView::set_presenter(ScenePresenter* presenter)
{
    if (presenter == presenter_) {
        return;
    }
    presenter_ = presenter;
    // The old presenter may have gone already: dropping its handle asks
    // nothing of it.
    watch_ = presenter_ != nullptr ? presenter_->watch([this] { wake(); }) : nullptr;
    seat_ = presenter_ != nullptr ? presenter_->seat(period(), role_) : nullptr;
    shown_revision_ = k_unasked;
    refresh();
}

void PresenterView::set_letterbox(const QColor& color)
{
    if (color == letterbox_) {
        return;
    }
    letterbox_ = color;
    refresh();
}

void PresenterView::set_view(const OutputView& view)
{
    const OutputView drawn = as_drawn(view);
    if (drawn == view_) {
        return;
    }
    view_ = drawn;
    refresh();
}

void PresenterView::set_max_height(int max_height)
{
    max_height = std::max(0, max_height);
    if (max_height == max_height_) {
        return;
    }
    max_height_ = max_height;
    refresh();
}

void PresenterView::set_frame_rate(double rate)
{
    if (!is_frame_rate(rate)) {
        return;
    }
    timer_->set_period(frame_period(rate));
    if (seat_) {
        seat_->set_period(period());
    }
}

void PresenterView::set_draws_video(bool draws)
{
    if (draws == draws_video_) {
        return;
    }
    draws_video_ = draws;
    show_again();
}

QSize PresenterView::pixel_size() const
{
    const qreal dpr = window() != nullptr ? window()->effectiveDevicePixelRatio() : 1.0;
    const QSize full(std::max(1, qRound(width() * dpr)), std::max(1, qRound(height() * dpr)));
    return destination_send_size(full, max_height_);
}

void PresenterView::refresh()
{
    tick();
}

void PresenterView::wake()
{
    // Ticking, the next tick finds it, on the view's beat. Asleep, a look as
    // soon as the window's thread is free: queued, so the presenter is not
    // looked at in the middle of its change, and a few changes in one pass
    // make one look.
    if (timer_->is_active() || wake_queued_) {
        return;
    }
    if (std::chrono::steady_clock::now() - looked_ < period()) {
        timer_->start();
        return;
    }
    wake_queued_ = true;
    QMetaObject::invokeMethod(
        this,
        [this] {
            wake_queued_ = false;
            tick();
        },
        Qt::QueuedConnection);
}

void PresenterView::tick()
{
    looked_ = std::chrono::steady_clock::now();
    if (presenter_ != nullptr) {
        presenter_->advance();
    }
    // A running change moves on each tick; a new picture may be followed by
    // another (a video's), so the tick after it looks again. Otherwise, asleep
    // until the presenter wakes it.
    const bool moved = look();
    if (moved || (presenter_ != nullptr && presenter_->is_fading())) {
        timer_->start();
    } else {
        timer_->stop();
    }
}

bool PresenterView::look()
{
    const std::uint64_t revision = presenter_ != nullptr ? presenter_->revision() : 0;
    const QSize size = pixel_size();
    if (revision == shown_revision_ && size == shown_size_ && letterbox_.rgba() == shown_letterbox_
        && view_ == shown_view_) {
        return false;
    }
    if (in_flight_) {
        again_ = true;  // asked again once the picture in hand arrives
        return true;
    }
    shown_revision_ = revision;
    shown_size_ = size;
    shown_letterbox_ = letterbox_.rgba();
    shown_view_ = view_;
    if (presenter_ == nullptr || !presenter_->has_content()) {
        has_picture_ = false;
        pending_ = {};
        update();
        return true;
    }
    in_flight_ = true;
    presenter_->request_layers(*seat_, size, letterbox_, view_, draws_video_, this,
                               [this, view = view_](PresentedLayers picture) {
                                   take_picture(std::move(picture), view);
                               });
    return true;
}

void PresenterView::take_picture(PresentedLayers picture, const OutputView& view)
{
    in_flight_ = false;
    if (view != view_) {
        // Another part since: not shown, not even for a frame. The look
        // that changed it is waiting on this one.
        again_ = false;
        tick();
        return;
    }
    // Shared with every other destination on this output asking for the same
    // shape; released once uploaded.
    pending_ = std::move(picture);
    has_picture_ = !pending_.image.isNull();
    update();
    if (again_) {
        again_ = false;
        tick();
    }
}

void PresenterView::geometryChange(const QRectF& next, const QRectF& previous)
{
    QQuickItem::geometryChange(next, previous);
    if (next.size() != previous.size()) {
        refresh();
    }
}

void PresenterView::itemChange(ItemChange change, const ItemChangeData& value)
{
    QQuickItem::itemChange(change, value);
    if (change == ItemSceneChange) {
        // Its nodes, and the picture in them, stay with the window it leaves.
        // In another, it asks for the picture again, and again whenever that
        // window's scene graph is invalidated (its graphics lost), which
        // deletes them too. Out of any window, it shows nothing until it is
        // in one.
        disconnect(invalidated_);
        invalidated_ = {};
        if (value.window != nullptr) {
            invalidated_ = connect(value.window, &QQuickWindow::sceneGraphInvalidated, this,
                                   &PresenterView::show_again, Qt::QueuedConnection);
            show_again();
        }
    } else if (change == ItemDevicePixelRatioHasChanged) {
        // The pixels it composites at follow its window's ratio: the window
        // moved to a screen of another ratio.
        refresh();
    }
}

void PresenterView::show_again()
{
    shown_revision_ = k_unasked;
    refresh();
}

QSGNode* PresenterView::updatePaintNode(QSGNode* old, UpdatePaintNodeData* /*data*/)
{
    const QRectF rect = boundingRect();
    auto* picture = dynamic_cast<LayersNode*>(old);
    if (!pending_.image.isNull()) {
        if (picture == nullptr) {
            delete old;
            picture = new LayersNode();
        }
        picture->show(std::exchange(pending_, {}), *window());
        picture->place(rect);
        return picture;
    }
    if (has_picture_ && picture != nullptr) {
        // Asked to repaint with nothing new (the scene graph re-synced): keep
        // what is on screen.
        picture->place(rect);
        return picture;
    }
    // Nothing presented yet: the letterbox colour.
    auto* fill = dynamic_cast<QSGSimpleRectNode*>(old);
    if (fill == nullptr) {
        delete old;
        fill = new QSGSimpleRectNode();
    }
    fill->setRect(rect);
    fill->setColor(letterbox_);
    return fill;
}

}  // namespace seventhslide::render
