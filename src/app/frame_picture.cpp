#include "frame_picture.hpp"

#if SEVENTHSLIDE_RENDER_RHI
#include <seventhslide/render/picture_texture.hpp>
#endif

#include <QQuickItem>
#include <QQuickWindow>
#include <QSGImageNode>

#include <utility>

namespace seventhslide::app {

namespace {

/// Show ``picture`` by ``node``: on a graphics API, in the texture it shows
/// now while it fits; on the software renderer, which draws only its own
/// textures, in a new one.
void show(QSGImageNode& node, const QImage& picture, const QQuickWindow& window)
{
#if SEVENTHSLIDE_RENDER_RHI
    if (window.rhi() != nullptr) {
        if (auto* kept = dynamic_cast<render::PictureTexture*>(node.texture());
            kept != nullptr && kept->fits(picture)) {
            kept->set_picture(picture);
            node.markDirty(QSGNode::DirtyMaterial);  // the same texture, with new pixels
            return;
        }
        node.setTexture(new render::PictureTexture(picture));
        return;
    }
#endif
    node.setTexture(window.createTextureFromImage(picture, QQuickWindow::TextureHasMipmaps));
}

}  // namespace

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
        show(*node, frame_, *window);
        upload_ = false;
    }
    node->setRect(item.boundingRect());
    return node;
}

}  // namespace seventhslide::app
