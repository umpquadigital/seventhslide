#pragma once

// A web page in a well of the Controller: the page its side shows, worked
// from there (see WebPageItem).

#include "web_page_item.hpp"

#include <QtQml/qqmlregistration.h>
#include <QString>

namespace seventhslide::app {

/// QML: ``LiveWebItem { show: root.show; view: well.view }``
class LiveWebItem : public WebPageItem {
    Q_OBJECT
    QML_ELEMENT

public:
    explicit LiveWebItem(QQuickItem* parent = nullptr);

protected:
    void connect_show(ShowConsole& show) override;
    /// The side's page's renderer; null when it shows none.
    [[nodiscard]] WebRenderer* renderer() const override;
    /// The show console's (the operator window's).
    [[nodiscard]] PointerConfinement* pointer_confinement() const override;

private:
    /// Take the page's latest picture if it is a new one.
    void take_frame() override;

    /// The page's source, as last shown.
    QString source_;
};

} // namespace seventhslide::app
