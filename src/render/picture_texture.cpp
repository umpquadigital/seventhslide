#include <seventhslide/render/picture_texture.hpp>

#include <rhi/qrhi.h>

#include <QPixelFormat>
#include <QtGlobal>

#include <algorithm>
#include <utility>

namespace seventhslide::render {

PictureTexture::PictureTexture(QImage picture)
    : picture_(std::move(picture))
    , picture_size_(picture_.size())
    , picture_format_(picture_.format())
    , size_(picture_size_)
{
}

PictureTexture::~PictureTexture() = default;

bool PictureTexture::fits(const QImage& picture) const noexcept
{
    return picture.size() == picture_size_ && picture.format() == picture_format_;
}

void PictureTexture::set_picture(QImage picture)
{
    picture_ = std::move(picture);
}

qint64 PictureTexture::comparisonKey() const
{
    // As Qt's: by the texture, and two not made yet are never the same.
    return texture_ != nullptr ? qint64(texture_.get()) : qint64(this);
}

QRhiTexture* PictureTexture::rhiTexture() const
{
    return texture_.get();
}

QSize PictureTexture::textureSize() const
{
    return size_;
}

bool PictureTexture::hasAlphaChannel() const
{
    return QImage::toPixelFormat(picture_format_).alphaUsage() == QPixelFormat::UsesAlpha;
}

bool PictureTexture::hasMipmaps() const
{
    return texture_ != nullptr && texture_->flags().testFlag(QRhiTexture::MipMapped);
}

void PictureTexture::commitTextureOperations(QRhi* rhi, QRhiResourceUpdateBatch* updates)
{
    if (picture_.isNull()) {
        return;  // nothing new: the texture keeps the last picture
    }
    // Qt's image texture's steps (QSGPlainTexture::commitTextureOperations,
    // Qt 6.8), for a texture that clamps at its edges. Where a size that is
    // not a power of two can have no mipmaps, the material has turned their
    // filtering off before this. RGB32 and premultiplied ARGB32 are BGRA in
    // memory, so where the graphics take that they go up as they are.
    const bool bgra = (picture_.format() == QImage::Format_RGB32
                       || picture_.format() == QImage::Format_ARGB32_Premultiplied)
                      && rhi->isTextureFormatSupported(QRhiTexture::BGRA8);
    QImage upload =
        bgra ? picture_ : picture_.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    // Let go of the compositor's buffer, so it can paint into it again.
    picture_ = QImage();

    const int most = rhi->resourceLimit(QRhi::TextureSizeMax);
    if (upload.width() > most || upload.height() > most) {
        upload = upload.scaled(std::min(most, upload.width()), std::min(most, upload.height()),
                               Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }
    size_ = upload.size();

    const QRhiTexture::Format format = bgra ? QRhiTexture::BGRA8 : QRhiTexture::RGBA8;
    const bool mipmaps = mipmapFiltering() != QSGTexture::None;
    const QRhiTexture::Flags flags =
        mipmaps ? QRhiTexture::MipMapped | QRhiTexture::UsedWithGenerateMips : QRhiTexture::Flags();
    if (texture_ != nullptr
        && (texture_->pixelSize() != size_ || texture_->format() != format
            || texture_->flags() != flags)) {
        texture_.reset();
    }
    if (texture_ == nullptr) {
        texture_.reset(rhi->newTexture(format, size_, 1, flags));
        if (!texture_->create()) {
            qWarning("Failed to build a picture's texture (size %dx%d)", size_.width(),
                     size_.height());
            texture_.reset();
            return;
        }
    }
    if (upload.width() * 4 != upload.bytesPerLine()) {
        upload = upload.copy();
    }
    updates->uploadTexture(texture_.get(), upload);
    if (mipmaps) {
        updates->generateMips(texture_.get());
    }
}

}  // namespace seventhslide::render
