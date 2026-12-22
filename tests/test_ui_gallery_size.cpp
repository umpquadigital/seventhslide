// The Controller's gallery: how many slides or images stand side by side,
// set from its header and kept on this computer, and the edge that marks the
// live and the next one.

#include <catch2/catch_test_macros.hpp>

#include "facade_all.hpp"
#include "operator_ui.hpp"
#include "rundown_adds.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"
#include "test_wait.hpp"
#include "ui_test_helpers.hpp"

#include <seventhslide/db/media_repository.hpp>

#include <QColor>
#include <QCoreApplication>
#include <QImage>
#include <QList>
#include <QPointF>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QRectF>
#include <QSettings>
#include <QSignalSpy>
#include <QSizeF>
#include <QString>
#include <QTest>

#include <algorithm>
#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

using namespace seventhslide::test::rundown_adds;

using seventhslide::app::ControllerLayout;
using seventhslide::app::SessionFacade;
using seventhslide::test::OperatorUi;
using seventhslide::test::centre_of;
using seventhslide::test::click;
using seventhslide::test::drag;
using seventhslide::test::laid_out;
using seventhslide::test::wait_until;

namespace {

/// Every item shown under ``root`` that is named ``name``.
std::vector<QQuickItem*> shown_named(QQuickItem* root, const QString& name)
{
    std::vector<QQuickItem*> found;
    for (QQuickItem* item : seventhslide::test::visible_items_of(root, "QQuickItem")) {
        if (item->objectName() == name) {
            found.push_back(item);
        }
    }
    return found;
}

/// The picture of each thumb shown under ``root``.
QList<QQuickItem*> thumb_pictures(QQuickItem* root)
{
    QList<QQuickItem*> out;
    for (auto* thumb : shown_named(root, QStringLiteral("wellThumb"))) {
        out += seventhslide::test::visible_items_of(thumb, "QQuickImage");
    }
    return out;
}

/// The one item shown in ``window`` that is named ``name``.
QQuickItem* shown_one(QQuickWindow* window, const char* name)
{
    const auto found = shown_named(window->contentItem(), QString::fromLatin1(name));
    INFO(name);
    REQUIRE(found.size() == 1);
    return found.front();
}

/// A library whose service holds one folder of forty images.
void build_images(SessionFacade& facade)
{
    using seventhslide::db::MediaKind;
    REQUIRE(facade.open_memory_database());
    REQUIRE(facade.library()->createService(QStringLiteral("Svc")) > 0);
    const auto folder = facade.media_repo()->folders(MediaKind::Image).create("Pack");
    for (int i = 0; i < 40; ++i) {
        const std::string file = "image-" + std::to_string(i) + ".png";
        facade.media_repo()->upsert_file(MediaKind::Image, file, file);
        (void)facade.media_repo()->add_folder_item(MediaKind::Image, folder, file);
    }
    facade.refresh_library();
    REQUIRE(add_image_folder(*facade.library_show().rundown(), static_cast<qint64>(folder)));
}

/// Where the top of image ``index``'s thumb stands below ``gallery``'s; none
/// while it has no thumb.
std::optional<qreal> thumb_top(QQuickItem* gallery, int index)
{
    for (auto* thumb : shown_named(gallery, QStringLiteral("wellThumb"))) {
        if (thumb->parentItem()->property("index").toInt() == index) {
            return thumb->mapToItem(gallery, QPointF()).y();
        }
    }
    return std::nullopt;
}

/// How many stand side by side in ``gallery``.
int columns(const QQuickItem* gallery)
{
    return gallery->property("columnCount").toInt();
}

}  // namespace

TEST_CASE("How many the gallery shows side by side is kept on this computer", "[app][gallery]")
{
    seventhslide::test::ensure_qt_application();
    ControllerLayout().setGalleryColumns(0);

    ControllerLayout layout;
    QSignalSpy changed(&layout, &ControllerLayout::galleryColumnsChanged);
    CHECK(layout.galleryColumns() == 0);

    layout.setGalleryColumns(5);
    CHECK(layout.galleryColumns() == 5);
    CHECK(changed.count() == 1);
    CHECK(ControllerLayout().galleryColumns() == 5);
    layout.setGalleryColumns(5);
    CHECK(changed.count() == 1);

    layout.setGalleryColumns(-3);
    CHECK(layout.galleryColumns() == 0);
    CHECK(ControllerLayout().galleryColumns() == 0);

    // A setting no column count can be read from is as many as fit.
    QSettings().setValue(QStringLiteral("controller/galleryColumns"), QStringLiteral("many"));
    CHECK(ControllerLayout().galleryColumns() == 0);
    QSettings().remove(QStringLiteral("controller/galleryColumns"));
}

TEST_CASE("The Controller's size slider sets how many images stand side by side",
          "[ui][gallery]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    build_images(facade);
    OperatorUi ui(facade);
    QQuickWindow* window = ui.window();
    window->requestActivate();
    REQUIRE(QTest::qWaitForWindowActive(window));
    auto* layout = facade.controllerLayout();

    // Nothing live: no gallery to size.
    CHECK(shown_named(window->contentItem(), QStringLiteral("gallerySize")).empty());
    REQUIRE(facade.library_show().live()->selectServiceItemAtImage(0, 20, /*live=*/true));

    REQUIRE(wait_until([&] {
        return !shown_named(window->contentItem(), QStringLiteral("thumbEdge")).empty();
    }));
    laid_out(window);
    auto* gallery = shown_one(window, "wellGallery");
    auto* slider = shown_one(window, "gallerySizeSlider");
    auto* smaller = shown_one(window, "gallerySmaller");
    auto* larger = shown_one(window, "galleryLarger");
    const int fitting = columns(gallery);
    CHECK(fitting == gallery->property("fittingColumns").toInt());
    const int most = slider->property("from").toInt();
    CHECK(most >= fitting);
    // What a change sets going done: the settling it leaves for later, and
    // the layout after.
    const auto settled = [&] {
        for (int i = 0; i < 2; ++i) {
            QCoreApplication::processEvents();
            laid_out(window);
        }
    };
    // The knob at ``count`` across.
    const auto knob_at = [&](int count) {
        return wait_until([&] { return slider->property("value").toInt() == count; });
    };

    SECTION("- and + step by one")
    {
        click(window, centre_of(smaller));
        CHECK(layout->galleryColumns() == fitting + 1);
        CHECK(columns(gallery) == fitting + 1);
        click(window, centre_of(larger));
        CHECK(columns(gallery) == fitting);
    }

    SECTION("each end stops, its button off")
    {
        layout->setGalleryColumns(1);
        CHECK_FALSE(larger->isEnabled());
        CHECK(smaller->isEnabled());
        click(window, centre_of(larger));
        CHECK(layout->galleryColumns() == 1);
        layout->setGalleryColumns(most);
        CHECK(larger->isEnabled());
        CHECK_FALSE(smaller->isEnabled());
        click(window, centre_of(smaller));
        CHECK(layout->galleryColumns() == most);
    }

    SECTION("dragged right it shows fewer, larger ones, and left more")
    {
        const QPoint middle = centre_of(slider);
        const QPoint reach(static_cast<int>(slider->width()), 0);
        drag(window, middle, middle + reach);
        CHECK(layout->galleryColumns() == 1);
        CHECK(knob_at(1));
        drag(window, middle + QPoint(static_cast<int>(slider->width()) / 2 - 4, 0), middle - reach);
        CHECK(layout->galleryColumns() == most);
        CHECK(knob_at(most));
    }

    SECTION("a double-click goes back to as many as fit")
    {
        layout->setGalleryColumns(most);
        REQUIRE(knob_at(most));
        QTest::mouseDClick(window, Qt::LeftButton, {}, centre_of(slider));
        CHECK(knob_at(fitting));
        CHECK(layout->galleryColumns() == 0);
        CHECK(columns(gallery) == fitting);
        CHECK_FALSE(slider->property("pressed").toBool());
    }

    SECTION("the arrow keys still step the images")
    {
        click(window, centre_of(slider));
        const int asked = layout->galleryColumns();
        const int at = facade.library_show().program()->lineCursor();
        QTest::keyClick(window, Qt::Key_Right);
        CHECK(wait_until([&] { return facade.library_show().program()->lineCursor() == at + 1; }));
        CHECK(layout->galleryColumns() == asked);
    }

    SECTION("the live one stays in view at every size")
    {
        for (const int count : {1, 2, most, 3}) {
            INFO(count << " across");
            layout->setGalleryColumns(count);
            settled();
            const auto top = thumb_top(gallery, 20);
            REQUIRE(top.has_value());
            CHECK(*top >= 0);
            CHECK(*top + gallery->property("thumbH").toReal() <= gallery->height());
        }
    }

    SECTION("more asked for than this window's slider offers shows its most")
    {
        layout->setGalleryColumns(24);
        CHECK(columns(gallery) == most);
        CHECK(slider->property("from").toInt() == most);
        CHECK(knob_at(most));
        CHECK_FALSE(smaller->isEnabled());
        // Kept as asked, for a wider window.
        CHECK(layout->galleryColumns() == 24);
        QTest::mouseDClick(window, Qt::LeftButton, {}, centre_of(slider));
        CHECK(knob_at(fitting));
        CHECK(layout->galleryColumns() == 0);
    }

    SECTION("a narrow gallery offers no more than keeps its thumbs readable")
    {
        layout->setGalleryColumns(24);
        window->resize(760, window->height());
        settled();
        const int narrow = slider->property("from").toInt();
        CHECK(narrow < most);
        CHECK(columns(gallery) == narrow);
        CHECK(gallery->property("thumbH").toInt()
              >= gallery->property("shortestThumb").toInt());
        CHECK(layout->galleryColumns() == 24);
    }

    SECTION("a wider window's longer range leaves the knob at the count")
    {
        layout->setGalleryColumns(2);
        window->resize(4600, window->height());
        REQUIRE(wait_until([&] { return slider->property("from").toInt() > most; }));
        CHECK(columns(gallery) == 2);
        CHECK(knob_at(2));
    }

    SECTION("the pointer over it moves nothing in the header")
    {
        auto* size = shown_one(window, "gallerySize");
        const QRectF before(size->position(), size->size());
        // From elsewhere: a move to where the pointer was left is no move.
        QTest::mouseMove(window, QPoint(1, 1));
        QTest::mouseMove(window, centre_of(slider));
        // Its tip comes up, saying how many.
        CHECK(wait_until([&] {
            return seventhslide::test::visible_text_under(
                       window->contentItem(), QString::number(fitting) + QStringLiteral(" across"))
                   != nullptr;
        }));
        settled();
        CHECK(QRectF(size->position(), size->size()) == before);
    }

    SECTION("with Follow live line off, the row at the top stays there")
    {
        auto* column = ui.find_component("ControllerColumn");
        REQUIRE(column != nullptr);
        // In the top row, or shown in a gallery scrolled as far as it goes.
        const auto at_top = [&](int index) {
            settled();
            const auto top = thumb_top(gallery, index);
            return top && *top >= 0
                   && (*top < 10 || gallery->property("atYEnd").toBool());
        };
        REQUIRE(column->setProperty("autoScroll", false));
        layout->setGalleryColumns(4);
        settled();
        // Scrolled to its fifth row, as by hand.
        REQUIRE(thumb_top(gallery, 16).has_value());
        REQUIRE(gallery->setProperty("contentY",
                                     gallery->property("contentY").toReal()
                                         + *thumb_top(gallery, 16) - 3));
        REQUIRE(at_top(16));
        // Through sizes 16 is not the first of a row at: the same one stays.
        for (const int count : {8, 4, 3, 4, 5, 6, 5, 4, 2, 1, 2, 4}) {
            INFO(count << " across");
            layout->setGalleryColumns(count);
            CHECK(at_top(16));
        }
    }

    SECTION("pictures are asked for in steps, not at every width")
    {
        const std::set<int> steps{160, 320, 512, 1024, 1920};
        std::set<int> asked;
        layout->setGalleryColumns(3);
        for (int i = 0; i < 12; ++i) {
            const qreal before = gallery->width();
            window->resize(window->width() + 2, window->height());
            REQUIRE(wait_until([&] { return gallery->width() > before; }));
            const QSizeF size = gallery->property("pictureSize").toSizeF();
            asked.insert(static_cast<int>(std::max(size.width(), size.height())));
        }
        CHECK(asked.size() <= 2);
        // And the thumbs ask for that.
        const auto asked_by_thumbs = [&] {
            std::set<std::pair<int, int>> sizes;
            for (auto* picture : thumb_pictures(gallery)) {
                const QSize s = picture->property("sourceSize").toSize();
                sizes.insert({s.width(), s.height()});
            }
            return sizes;
        };
        for (const int count : {1, 2, 3, 5, most}) {
            layout->setGalleryColumns(count);
            settled();
            const QSizeF size = gallery->property("pictureSize").toSizeF();
            const int edge = static_cast<int>(std::max(size.width(), size.height()));
            INFO(count << " across, asked for at " << edge);
            CHECK(steps.contains(edge));
            CHECK((edge == 1920 || edge >= gallery->property("thumbW").toReal()));
            CHECK(asked_by_thumbs()
                  == std::set<std::pair<int, int>>{{qRound(size.width()), qRound(size.height())}});
        }
    }

    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("The live and the next image are edged alike, over the picture", "[ui][gallery]")
{
    seventhslide::test::ensure_qt_application();
    SessionFacade facade;
    build_images(facade);
    OperatorUi ui(facade);
    QQuickWindow* window = ui.window();
    REQUIRE(facade.library_show().live()->selectServiceItemAtImage(0, 0, /*live=*/true));
    REQUIRE(wait_until([&] {
        return shown_named(window->contentItem(), QStringLiteral("thumbEdge")).size() > 1;
    }));

    auto* style = qmlEngine(window)->singletonInstance<QObject*>("SeventhSlide", "Style");
    REQUIRE(style != nullptr);
    const auto live = style->property("liveThumbEdge").value<QColor>();
    const auto next = style->property("thumbNext").value<QColor>();
    int live_edges = 0;
    int next_edges = 0;
    for (auto* edge : shown_named(shown_one(window, "wellGallery"), QStringLiteral("thumbEdge"))) {
        auto* border = edge->property("border").value<QObject*>();
        REQUIRE(border != nullptr);
        const auto colour = border->property("color").value<QColor>();
        const bool is_live = colour == live;
        const bool is_next = colour == next;
        live_edges += is_live;
        next_edges += is_next;
        if (is_live || is_next) {
            CHECK(border->property("width").toInt() == 3);
            // On the picture's own edge, and drawn after it.
            CHECK(edge->size() == edge->parentItem()->size());
            CHECK(edge->z() > 0);
        }
    }
    CHECK(live_edges == 1);
    CHECK(next_edges == 1);

    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}

TEST_CASE("A gallery's pictures keep the thumbs' rounded corners", "[ui][gallery]")
{
    using seventhslide::db::MediaKind;
    seventhslide::test::ensure_qt_application();
    const seventhslide::test::TempDir dir;
    SessionFacade facade;
    REQUIRE(facade.open_database(dir.path / "library.db"));
    // White pictures, so a corner of one is plain on the dark well.
    const auto images = facade.media_root() / "images";
    std::filesystem::create_directories(images);
    const auto folder = facade.media_repo()->folders(MediaKind::Image).create("White");
    for (int i = 0; i < 6; ++i) {
        const std::string file = "white-" + std::to_string(i) + ".png";
        QImage picture(160, 90, QImage::Format_RGB32);
        picture.fill(Qt::white);
        REQUIRE(picture.save(QString::fromStdString((images / file).string())));
        facade.media_repo()->upsert_file(MediaKind::Image, file, file);
        (void)facade.media_repo()->add_folder_item(MediaKind::Image, folder, file);
    }
    facade.refresh_library();
    REQUIRE(facade.library()->createService(QStringLiteral("Svc")) > 0);
    REQUIRE(add_image_folder(*facade.library_show().rundown(), static_cast<qint64>(folder)));
    OperatorUi ui(facade);
    QQuickWindow* window = ui.window();
    REQUIRE(QTest::qWaitForWindowExposed(window));
    REQUIRE(facade.library_show().live()->selectServiceItemAtImage(0, 0, /*live=*/true));

    // Every thumb's picture in.
    const auto pictures = [&] { return thumb_pictures(window->contentItem()); };
    REQUIRE(wait_until([&] {
        const auto shown = pictures();
        return shown.size() == 6 && std::ranges::all_of(shown, [](QQuickItem* image) {
                   return image->property("status").toInt() == 1;  // Image.Ready
               });
    }));
    laid_out(window);

    const QImage shot = window->grabWindow();
    const qreal dpr = shot.devicePixelRatio();
    // Dark: the well, not the white picture.
    const auto dark = [&](QPointF at) {
        const QColor c = shot.pixelColor((at * dpr).toPoint());
        return c.red() < 80 && c.green() < 80 && c.blue() < 80;
    };
    for (auto* image : pictures()) {
        auto* thumb = image->parentItem();
        const QRectF r = thumb->mapRectToScene(QRectF(QPointF(), thumb->size()));
        INFO("thumb at " << r.x() << "," << r.y());
        // Its corners' outermost pixels show the well; a little in from
        // them, along its top, the picture.
        CHECK(dark(r.topLeft()));
        CHECK(dark(r.topRight() + QPointF(-1, 0)));
        CHECK(dark(r.bottomLeft() + QPointF(0, -1)));
        CHECK(dark(r.bottomRight() + QPointF(-1, -1)));
        const QColor inside = shot.pixelColor(((r.topLeft() + QPointF(r.width() / 2, 10)) * dpr).toPoint());
        CHECK(inside.lightness() > 200);
    }

    INFO(ui.warnings());
    CHECK(ui.warnings().empty());
}
