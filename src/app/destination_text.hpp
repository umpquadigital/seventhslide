#pragma once

// What each kind of output destination is called and drawn as, the same on
// every computer: destination_kind_row's words, for a view that names a kind
// before any editor has said which can be added. ``DestinationText`` in QML.

#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

namespace seventhslide::app {

class DestinationText : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

public:
    using QObject::QObject;

    /// Every kind, in the "add destination" menu's order, as
    /// destination_kind_row gives it: {type, label, hint, icon}.
    Q_INVOKABLE [[nodiscard]] static QVariantList kinds();
    /// The row for kind ``type`` (``ndi``); a display's for a type it does
    /// not know.
    Q_INVOKABLE [[nodiscard]] static QVariantMap kind(const QString& type);
};

} // namespace seventhslide::app
