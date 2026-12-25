#pragma once

// What each kind of output destination is called and drawn as, the same on
// every computer: destination_kind_row's words, for a view that has only a
// kind's name; and the channels a sound can be put on. ``DestinationText`` in
// QML.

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

    /// Kind ``type`` (``ndi``) as destination_kind_row gives it: {type, label,
    /// hint, icon}; a display's for a type it does not know.
    Q_INVOKABLE [[nodiscard]] static QVariantMap kind(const QString& type);
    /// The channels a destination's sound can be put on, on a device with
    /// ``device_channels`` (0: not known), as sound_channel_rows gives them:
    /// {key, first, channels, label}.
    Q_INVOKABLE [[nodiscard]] static QVariantList soundChannels(int device_channels);
};

} // namespace seventhslide::app
