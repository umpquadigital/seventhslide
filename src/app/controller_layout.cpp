#include "controller_layout.hpp"

#include <QSettings>

#include <algorithm>

namespace seventhslide::app {

namespace {

const QString k_gallery_columns_setting = QStringLiteral("controller/galleryColumns");

/// A column count as stored; unset or nonsense is as many as fit.
int normalized_gallery_columns(int count)
{
    return std::max(count, 0);
}

}  // namespace

ControllerLayout::ControllerLayout(QObject* parent)
    : QObject(parent)
    , gallery_columns_(
          normalized_gallery_columns(QSettings().value(k_gallery_columns_setting).toInt()))
{
}

void ControllerLayout::setGalleryColumns(int count)
{
    const int next = normalized_gallery_columns(count);
    if (gallery_columns_ == next) {
        return;
    }
    gallery_columns_ = next;
    QSettings().setValue(k_gallery_columns_setting, gallery_columns_);
    emit galleryColumnsChanged();
}

} // namespace seventhslide::app
