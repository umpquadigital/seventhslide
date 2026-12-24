#include "build_preview_item.hpp"

#include "slide_edit_session.hpp"

#include <seventhslide/render/presenter_view.hpp>

namespace seventhslide::app {

BuildPreviewItem::BuildPreviewItem(QQuickItem* parent)
    : QQuickItem(parent)
    , view_(new render::PresenterView(this))
{
}

SlideAnimationsSession* BuildPreviewItem::animations() const
{
    return animations_.get();
}

void BuildPreviewItem::setAnimations(SlideAnimationsSession* animations)
{
    if (!animations_.reset(animations)) {
        return;
    }
    view_->set_presenter(animations != nullptr ? animations->presenter() : nullptr);
    if (animations != nullptr) {
        // The presenter goes with its session; the view must not outlive it.
        animations_.keep(connect(animations, &QObject::destroyed, this,
                                 [this] { setAnimations(nullptr); }));
    }
    emit animationsChanged();
}

void BuildPreviewItem::geometryChange(const QRectF& newGeometry, const QRectF& oldGeometry)
{
    QQuickItem::geometryChange(newGeometry, oldGeometry);
    view_->setSize(newGeometry.size());
}

}  // namespace seventhslide::app
