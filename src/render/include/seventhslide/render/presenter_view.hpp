#pragma once

// A Qt Quick item showing one output's ScenePresenter: how an audience window
// draws, the same way NDI, Blackmagic and virtual camera destinations do.
//
// The presenter composites (once per size for every destination on the
// output, with its cached cross-fade layers) and this item uploads the result
// as a texture, the same one from picture to picture on a graphics API
// (``PictureTexture``). It keeps no scene state of its own - no fade engine,
// no image cache, no video frames - so a window cannot disagree with the
// other destinations about what the output shows or whether a transition
// runs.
//
// It looks at the presenter on the beat of its frame rate (``set_frame_rate``)
// only while something moves there: a transition or a build running on its
// clock, or a new picture, which another may follow (a video's). Otherwise it
// sleeps, and the presenter (``ScenePresenter::watch``) wakes it when what it
// shows changes: a new frame, a clock's next second, a source's picture. Woken
// again within a picture's time, it waits for its beat, so sources faster than
// it do not have it composite each of their pictures.
//
// In an output window a GPU draws, it draws a video, a web page or a live
// source itself (``set_draws_video``): a texture of its own, which the GPU
// scales, under the composite, which has a hole for it and is neither painted
// nor uploaded again when only that picture is new.
//
// Used on the GUI thread, but for updatePaintNode, which runs on the render
// thread while the GUI thread waits. The presenter's worker composites: this
// asks for a picture and shows it when it comes, never compositing on the
// window's thread or the render thread.

#include "seventhslide/render/frame_rate.hpp"
#include "seventhslide/render/output_view.hpp"
#include "seventhslide/render/scene_presenter.hpp"

#include <QColor>
#include <QQuickItem>

#include <chrono>
#include <cstdint>
#include <limits>
#include <memory>

namespace seventhslide::render {

class PresenterView final : public QQuickItem {
    Q_OBJECT

public:
    /// ``role`` is who sees it: an output window's is a destination.
    explicit PresenterView(QQuickItem* parent = nullptr,
                           PresenterSeat::Role role = PresenterSeat::Role::Preview);

    /// The presentation to show. Not owned; must outlive the view or be
    /// replaced before it goes.
    void set_presenter(ScenePresenter* presenter);
    [[nodiscard]] ScenePresenter* presenter() const noexcept { return presenter_; }

    /// Bars around a canvas whose aspect differs from the item's, and the fill
    /// before there is anything to show.
    void set_letterbox(const QColor& color);

    /// Show ``view``'s part of the output (all of it by default), kept in
    /// its shape inside the item. Taken as it is drawn (``as_drawn``).
    void set_view(const OutputView& view);
    /// The view it shows (``set_view``).
    [[nodiscard]] const OutputView& view() const noexcept { return view_; }

    /// Show at most ``rate`` pictures a second (``is_frame_rate``; 30
    /// by default).
    void set_frame_rate(double rate);
    /// How long a picture lasts at its frame rate.
    [[nodiscard]] std::chrono::nanoseconds period() const { return timer_->period(); }

    /// Looking at the presenter on each tick, as something moves or just did.
    [[nodiscard]] bool is_ticking() const { return timer_->is_active(); }

    /// Look at the presenter now rather than when it next wakes the view or
    /// on the next tick (which does the same): advance any transition and ask
    /// for a new picture when it moved. It keeps ticking while something
    /// moves, and stops once nothing does.
    void refresh();

    /// Composite no taller than ``max_height`` device pixels (0: the item's
    /// own size), in the item's shape, and stretch that over the item: see
    /// ``destination_send_size``.
    void set_max_height(int max_height);

    /// Draw a video itself where it can (``ScenePresenter::request_layers``).
    /// Off until told.
    void set_draws_video(bool draws);

    /// Size in device pixels the view composites at.
    [[nodiscard]] QSize pixel_size() const;

protected:
    QSGNode* updatePaintNode(QSGNode* old, UpdatePaintNodeData* data) override;
    void geometryChange(const QRectF& next, const QRectF& previous) override;
    void itemChange(ItemChange change, const ItemChangeData& value) override;

private:
    /// Ask for a new picture if there is one: whether there was.
    bool look();
    /// The presenter's picture changed: look at once if not ticking, or on
    /// the beat if it looked less than a picture's time ago.
    void wake();
    /// The worker's picture, asked for under ``view``, arrived.
    void take_picture(PresentedLayers picture, const OutputView& view);
    /// What it showed is gone from its window: ask for the picture again.
    void show_again();

    ScenePresenter* presenter_ = nullptr;
    QColor letterbox_{Qt::black};
    OutputView view_;
    int max_height_ = 0;
    bool draws_video_ = false;
    PresenterSeat::Role role_;
    BeatTimer* timer_ = nullptr;
    /// When it last looked at the presenter.
    std::chrono::steady_clock::time_point looked_;
    /// The presenter's calls to ``wake``, while held.
    std::shared_ptr<void> watch_;
    /// This view at the presenter.
    std::shared_ptr<PresenterSeat> seat_;
    /// A look is queued from ``wake``.
    bool wake_queued_ = false;
    /// Its window's ``sceneGraphInvalidated``, to ``show_again``.
    QMetaObject::Connection invalidated_;
    /// No revision: none asked for since the presenter or the window
    /// changed. Neither a presenter's (from 1 up) nor none's (0).
    static constexpr std::uint64_t k_unasked = std::numeric_limits<std::uint64_t>::max();
    /// Presentation revision (and shape) last asked for.
    std::uint64_t shown_revision_ = k_unasked;
    QSize shown_size_;
    QRgb shown_letterbox_ = 0;
    OutputView shown_view_;
    /// A picture is being composited; one more is wanted when it comes.
    bool in_flight_ = false;
    bool again_ = false;
    /// The worker's picture, uploaded and released in updatePaintNode.
    PresentedLayers pending_;
    /// The presenter had something to show when last asked.
    bool has_picture_ = false;
};

}  // namespace seventhslide::render
