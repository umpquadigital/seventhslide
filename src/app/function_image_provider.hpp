#pragma once

// An image provider whose picture is a function's. Every ``image://`` scheme
// the operator QML loads from, but the icons, is one: it reads the request's
// id once (its path, decoded, and its query), asks the function for the
// picture, paints a placeholder where it draws none, and keeps an exception
// from reaching Qt's pixmap reader, which cannot take one.
//
// image_providers.cpp registers each scheme with its function.

#include <QImage>
#include <QQuickImageProvider>
#include <QRgb>
#include <QSize>
#include <QString>
#include <QUrlQuery>

#include <functional>
#include <optional>

namespace seventhslide::app {

/// One request of a provider.
struct ImageRequest {
    /// The id's path, before any ``?``, percent-decoded.
    QString path;
    /// The id's query (``?...``), as given.
    QUrlQuery query;
    /// The id whole, as Qt passed it: what a cache keys by.
    QString id;
    /// The size QML asked for; empty when it set no ``sourceSize``.
    QSize requested;
};

/// The wells behind thumbnails, as Style.qml names them: ``thumbWell``
/// behind output previews and library tiles, ``thumbWellDark`` behind theme
/// previews and services. A placeholder takes the colour of the well it sits
/// in.
inline constexpr QRgb k_thumb_well = 0xff141414;
inline constexpr QRgb k_thumb_well_dark = 0xff0d0d0d;

class FunctionImageProvider : public QQuickImageProvider {
public:
    using Draw = std::function<QImage(const ImageRequest&)>;
    /// What stands in for a picture the function did not draw: its size for
    /// the size asked for, and its colour.
    struct Placeholder {
        std::function<QSize(const QSize& requested)> size;
        QRgb colour = k_thumb_well;
    };

    /// Without a placeholder, a picture not drawn is a null image.
    explicit FunctionImageProvider(Draw draw,
                                   std::optional<Placeholder> placeholder = std::nullopt);

    [[nodiscard]] QImage requestImage(const QString& id, QSize* size,
                                      const QSize& requestedSize) override;

private:
    Draw draw_;
    std::optional<Placeholder> placeholder_;
};

} // namespace seventhslide::app
