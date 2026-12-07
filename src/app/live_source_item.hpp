#pragma once

// A live source (camera) in a well of the Controller: the picture of the one
// its side shows, as it arrives. No transport: a live source cannot be paused
// or sought.

#include "live_frame_item.hpp"

#include <QtQml/qqmlregistration.h>

namespace seventhslide::app {

/// QML: ``LiveSourceItem { show: root.show; view: well.view }``
class LiveSourceItem : public LiveFrameItem {
    Q_OBJECT
    QML_ELEMENT

public:
    explicit LiveSourceItem(QQuickItem* parent = nullptr);

protected:
    void connect_show(ShowConsole& show) override;

private:
    void take_frame() override;
};

} // namespace seventhslide::app
