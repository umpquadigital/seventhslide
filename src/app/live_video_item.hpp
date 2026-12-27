#pragma once

// A video or a live source (camera) in a well of the Controller: the one its
// side shows, drawn from its frames themselves rather than reloaded through
// an image provider on every frame.

#include "live_frame_item.hpp"

#include <QtQml/qqmlregistration.h>

namespace seventhslide::app {

/// QML: ``LiveVideoItem { show: root.show; view: well.view }``
class LiveVideoItem : public LiveFrameItem {
    Q_OBJECT
    QML_ELEMENT

protected:
    void connect_show(ShowConsole& show) override;

private:
    void take_frame() override;
};

} // namespace seventhslide::app
