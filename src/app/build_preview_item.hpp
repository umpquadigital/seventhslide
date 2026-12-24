#pragma once

// The editor's build preview: the current slide played as an
// output would play it - it comes in, then each step's builds - over the
// stage, from the slide editor's own presenter.

#include "bound_link.hpp"

#include <QtQml/qqmlregistration.h>
#include <QQuickItem>

// The property's type is only named here; moc needs it whole to register it.
Q_MOC_INCLUDE("slide_edit_session.hpp")

namespace seventhslide::render {
class PresenterView;
}

namespace seventhslide::app {

class SlideAnimationsSession;

/// QML: ``BuildPreviewItem { animations: dialog.edit.animations }``.
class BuildPreviewItem : public QQuickItem {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(seventhslide::app::SlideAnimationsSession* animations READ animations WRITE setAnimations NOTIFY animationsChanged)

public:
    explicit BuildPreviewItem(QQuickItem* parent = nullptr);

    [[nodiscard]] SlideAnimationsSession* animations() const;
    void setAnimations(SlideAnimationsSession* animations);

signals:
    void animationsChanged();

protected:
    void geometryChange(const QRectF& newGeometry, const QRectF& oldGeometry) override;

private:
    BoundLink<SlideAnimationsSession> animations_;
    render::PresenterView* view_ = nullptr;
};

}  // namespace seventhslide::app
