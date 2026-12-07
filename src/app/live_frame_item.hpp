#pragma once

// A picture from a show that changes many times a second, drawn stretched to
// the item: the live video's frame, a live web page's, a live source's, of
// the side its view shows (SideView). Each new picture goes to the GPU once;
// the item's implicit size is the picture's, so a parent can fit it by
// aspect.

#include "frame_picture.hpp"
#include "show_bound_item.hpp"
#include "side_view.hpp"

#include <QtQml/qqmlregistration.h>
#include <QImage>
#include <QPointer>

namespace seventhslide::app {

class LiveFrameItem : public ShowBoundItem {
    Q_OBJECT
    QML_ANONYMOUS
    /// The side whose picture it shows.
    Q_PROPERTY(seventhslide::app::SideView* view READ view WRITE setView NOTIFY viewChanged)

public:
    explicit LiveFrameItem(QQuickItem* parent = nullptr);

    [[nodiscard]] SideView* view() const { return view_; }
    void setView(SideView* view);

signals:
    void viewChanged();

protected:
    /// Take the side's picture as it is now, if it is a new one: on another
    /// view, another show, another stack in focus, and whatever the item
    /// follows of its show (``connect_show``).
    virtual void take_frame() = 0;
    void show_changed() override { take_frame(); }
    /// Show ``frame`` if it is a new picture (null: none, and no size).
    void show_frame(QImage frame);
    [[nodiscard]] const QImage& frame() const noexcept { return picture_.image(); }

    QSGNode* updatePaintNode(QSGNode* old, UpdatePaintNodeData* data) override;

private:
    QPointer<SideView> view_;
    FramePicture picture_;
};

} // namespace seventhslide::app
