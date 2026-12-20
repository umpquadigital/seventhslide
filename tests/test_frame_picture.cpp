// The picture of the operator's previews (FramePicture), on a graphics API.
// Qt's offscreen platform draws in software, with a texture for each picture,
// so this runs only with a display, with Qt WebEngine's tests ("Hidden tests"
// in docs/BUILDING.md).

#include <catch2/catch_test_macros.hpp>

#include "frame_picture.hpp"
#include "test_qt_app.hpp"
#include "test_wait.hpp"

#include <QColor>
#include <QImage>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSGImageNode>
#include <QSize>

#include <atomic>

namespace {

/// An item showing a FramePicture, which says what texture it was given.
class PictureItem final : public QQuickItem {
public:
    explicit PictureItem(QQuickItem* parent)
        : QQuickItem(parent)
    {
        setFlag(ItemHasContents, true);
    }

    void show(QSize size, const QColor& color)
    {
        QImage picture(size, QImage::Format_ARGB32_Premultiplied);
        picture.fill(color);
        if (picture_.take(picture)) {
            update();
        }
    }
    [[nodiscard]] const QSGTexture* texture() const { return texture_.load(); }

protected:
    QSGNode* updatePaintNode(QSGNode* old, UpdatePaintNodeData* /*data*/) override
    {
        auto* node = static_cast<QSGImageNode*>(picture_.paint(*this, old));
        texture_ = node != nullptr ? node->texture() : nullptr;
        return node;
    }

private:
    seventhslide::app::FramePicture picture_;
    std::atomic<const QSGTexture*> texture_{nullptr};
};

}  // namespace

TEST_CASE("A preview keeps one texture while its pictures keep their size", "[webengine][.]")
{
#if !SEVENTHSLIDE_RENDER_RHI
    SKIP("built without Qt's QRhi");
#else
    if (!qEnvironmentVariableIsSet("SEVENTHSLIDE_TEST_WEBENGINE")) {
        SKIP("set SEVENTHSLIDE_TEST_WEBENGINE=1 to run");
    }
    seventhslide::test::ensure_qt_application();
    QQuickWindow window;
    window.resize(160, 90);
    auto* item = new PictureItem(window.contentItem());
    item->setSize(QSizeF(160, 90));
    const auto shows = [&](const QColor& color) {
        return seventhslide::test::wait_until([&] {
            const QImage shown = window.grabWindow();
            return !shown.isNull() && shown.pixelColor(shown.width() / 2, shown.height() / 2) == color;
        });
    };
    // Several times the item's size, so it is the mipmaps that show.
    item->show(QSize(1280, 720), Qt::red);
    window.show();
    // A window not yet exposed is grabbed through a QRhi of the grab's own.
    REQUIRE(seventhslide::test::wait_until([&] { return window.isExposed(); }));
    REQUIRE(shows(Qt::red));
    // A display was asked for: it has a graphics API.
    REQUIRE(window.rhi() != nullptr);
    const QSGTexture* const first = item->texture();
    REQUIRE(first != nullptr);
    CHECK(first->hasMipmaps());

    for (const QColor& color : {QColor(Qt::green), QColor(Qt::blue), QColor(Qt::red)}) {
        item->show(QSize(1280, 720), color);
        REQUIRE(shows(color));
        CHECK(item->texture() == first);
    }
    // Another size: a texture of its own.
    item->show(QSize(640, 360), Qt::green);
    REQUIRE(shows(Qt::green));
    CHECK(item->texture()->textureSize() == QSize(640, 360));
#endif
}
