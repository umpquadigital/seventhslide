#pragma once

// How the Controller is laid out on this computer: how many slides or images
// its gallery shows side by side. Kept per computer, like the Library
// panel's tabs: it is what this operator can read at this screen, not part
// of the library. QML reads it as ``session.controllerLayout``.

#include <QtQml/qqmlregistration.h>
#include <QObject>

namespace seventhslide::app {

class ControllerLayout : public QObject {
    Q_OBJECT
    QML_ANONYMOUS

    /// How many slides or images the gallery shows side by side; 0 for as
    /// many as fit at their usual size. A gallery shows no more than it can
    /// keep readable (ControllerGallery's mostColumns); this stays as asked,
    /// for a wider one.
    Q_PROPERTY(int galleryColumns READ galleryColumns WRITE setGalleryColumns
                   NOTIFY galleryColumnsChanged)

public:
    /// Read from this computer's settings.
    explicit ControllerLayout(QObject* parent = nullptr);

    [[nodiscard]] int galleryColumns() const noexcept { return gallery_columns_; }
    void setGalleryColumns(int count);

signals:
    void galleryColumnsChanged();

private:
    int gallery_columns_;
};

} // namespace seventhslide::app
