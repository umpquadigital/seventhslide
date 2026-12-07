#include "function_image_provider.hpp"

#include "entry_error.hpp"

#include <QColor>
#include <QUrl>

#include <utility>

namespace seventhslide::app {

FunctionImageProvider::FunctionImageProvider(Draw draw, std::optional<Placeholder> placeholder)
    : QQuickImageProvider(QQuickImageProvider::Image)
    , draw_(std::move(draw))
    , placeholder_(std::move(placeholder))
{
}

QImage FunctionImageProvider::requestImage(const QString& id, QSize* size,
                                           const QSize& requestedSize)
try {
    ImageRequest request{.path = id, .query = {}, .id = id, .requested = requestedSize};
    if (const auto q = id.indexOf(QLatin1Char('?')); q >= 0) {
        request.query.setQuery(id.mid(q + 1));
        request.path = id.left(q);
    }
    request.path = QUrl::fromPercentEncoding(request.path.toUtf8());

    QImage img = draw_ ? draw_(request) : QImage();
    if (img.isNull() && placeholder_) {
        img = QImage(placeholder_->size(requestedSize), QImage::Format_ARGB32_Premultiplied);
        img.fill(QColor::fromRgb(placeholder_->colour));
    }
    if (size != nullptr && !img.isNull()) {
        *size = img.size();
    }
    return img;
} catch (const std::exception& ex) {
    // Qt's pixmap loader cannot take an exception; a failed picture is left
    // blank (and logged) rather than ending the process.
    (void)report_entry_error("requestImage", ex);
    return {};
}

} // namespace seventhslide::app
