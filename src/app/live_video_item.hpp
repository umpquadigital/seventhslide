#pragma once

// A video in a well of the Controller: the one its side shows, drawn from
// its player's frames themselves rather than reloaded through an image
// provider on every frame.

#include "live_frame_item.hpp"

#include <QtQml/qqmlregistration.h>

namespace seventhslide::app {

/**
 * QML: ``LiveVideoItem { show: root.show; view: well.view }``
 *
 * Shows the current frame of the video its view's side shows, stretched to
 * the item. Its implicit size is the frame's, so a parent can fit it by
 * aspect; both are zero until a frame arrives.
 */
class LiveVideoItem : public LiveFrameItem {
    Q_OBJECT
    QML_ELEMENT

public:
    explicit LiveVideoItem(QQuickItem* parent = nullptr);

protected:
    void connect_show(ShowConsole& show) override;

private:
    /// Take the video's current frame if it is a new one.
    void take_frame() override;
};

} // namespace seventhslide::app
