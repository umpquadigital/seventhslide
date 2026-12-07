#pragma once

// The size an image request asks for, or a default when it asks for none,
// and the key a picture at that size is cached by.

#include <QSize>
#include <QString>

namespace seventhslide::app {

/// ``requested`` when it has an area, else ``fallback``. An image provider is
/// asked for an empty or invalid size when QML sets no ``sourceSize``.
[[nodiscard]] inline QSize size_or(const QSize& requested, const QSize& fallback)
{
    return requested.isEmpty() ? fallback : requested;
}

/// ``key@WxH``: what a cache of pictures at many sizes keys one by.
[[nodiscard]] inline QString sized_key(const QString& key, const QSize& size)
{
    return key + QLatin1Char('@') + QString::number(size.width()) + QLatin1Char('x')
           + QString::number(size.height());
}

}  // namespace seventhslide::app
