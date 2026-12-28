#pragma once

// render::css_color for QML: the swatch and the string ColorPicker stores both
// come from the painter's parser.

#include <QtQml/qqmlregistration.h>

#include <QObject>
#include <QString>

namespace seventhslide::app {

class CssColor : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

public:
    /// ``render::css_color_hex``.
    Q_INVOKABLE QString canonical(const QString& css) const;
};

}  // namespace seventhslide::app
