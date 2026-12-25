#pragma once

// A live source's thumbnail in the Live tab: the still LiveLibraryController
// takes once each time the tab shows. Drawn as LiveFrameItem draws, from the
// library rather than a show.

#include "bound_link.hpp"
#include "frame_picture.hpp"

#include <QtQml/qqmlregistration.h>
#include <QQuickItem>
#include <QString>

// The property's type is only named here; moc needs it whole to register it.
Q_MOC_INCLUDE("session_facade.hpp")

namespace seventhslide::app {

class SessionFacade;

/// QML: ``LiveThumbItem { session: root.session; sourceKey: "ndi:HOST (Cam)" }``
class LiveThumbItem : public QQuickItem {
    Q_OBJECT
    QML_ELEMENT
    /// The session whose Live tab it is of; null draws nothing.
    Q_PROPERTY(seventhslide::app::SessionFacade* session READ session WRITE setSession NOTIFY sessionChanged)
    Q_PROPERTY(QString sourceKey READ sourceKey WRITE setSourceKey NOTIFY sourceKeyChanged)

public:
    explicit LiveThumbItem(QQuickItem* parent = nullptr);

    [[nodiscard]] SessionFacade* session() const;
    void setSession(SessionFacade* session);
    [[nodiscard]] QString sourceKey() const { return key_; }
    void setSourceKey(const QString& key);

signals:
    void sessionChanged();
    void sourceKeyChanged();

protected:
    QSGNode* updatePaintNode(QSGNode* old, UpdatePaintNodeData* data) override;
    /// The picture shown; null for none.
    [[nodiscard]] const QImage& frame() const noexcept { return picture_.image(); }

private:
    void take_frame();

    BoundLink<SessionFacade> link_;
    QString key_;
    FramePicture picture_;
};

} // namespace seventhslide::app
