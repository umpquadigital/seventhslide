#include "frame_picture.hpp"

#include <QQuickItem>
#include <QQuickWindow>
#include <QSGImageNode>

#include <utility>

namespace seventhslide::app {

bool FramePicture::take(QImage frame)
{
    if (frame.cacheKey() == frame_.cacheKey()) {
        return false;
    }
    frame_ = std::move(frame);
    upload_ = true;
    return true;
}

QSGNode* FramePicture::paint(QQuickItem& item, QSGNode* old)
{
    auto* node = static_cast<QSGImageNode*>(old);
    if (frame_.isNull() || item.width() <= 0 || item.height() <= 0) {
        delete node;
        upload_ = true;
        return nullptr;
    }
    auto* window = item.window();
    if (node == nullptr) {
        node = window->createImageNode();
        node->setOwnsTexture(true);
        node->setFiltering(QSGTexture::Linear);
        // The picture is usually several times the item's size: mipmaps keep
        // the downscale smooth.
        node->setMipmapFiltering(QSGTexture::Linear);
        upload_ = true;
    }
    if (upload_) {
        node->setTexture(window->createTextureFromImage(frame_, QQuickWindow::TextureHasMipmaps));
        upload_ = false;
    }
    node->setRect(item.boundingRect());
    return node;
}

}  // namespace seventhslide::app
