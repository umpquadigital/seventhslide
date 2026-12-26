// ThemeGalleryView (src/ui/dialogs/ThemeGalleryView.qml): the gallery the output
// dialog and the theme picker share.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "facade_all.hpp"
#include "image_providers.hpp"
#include "test_qml.hpp"
#include "test_qt_app.hpp"
#include "test_temp_dir.hpp"
#include "ui_test_helpers.hpp"

#include <QQuickItem>
#include <QQuickWindow>
#include <QTest>
#include <QUrl>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>

#include <cmath>

namespace {

constexpr const char* k_gallery_qml = R"QML(
import QtQuick
import SeventhSlide
import SeventhSlide as Ui

Window {
    id: win
    required property SessionFacade facade
    width: 640; height: 400; visible: true
    property alias view: view
    property var held: null
    property string toggled: ""

    Ui.ThemeGalleryView {
        id: view
        anchors.fill: parent
        show: win.facade.libraryShow
        themes: [
            { id: "a", name: "Beta", tags: ["live", "stage"] },
            { id: "b", name: "alpha", tags: ["live"] },
            { id: "c", name: "Gamma", tags: [] }
        ]
        defaults: ({ song: { theme: "c" } })
        onDefaultToggled: function (category, field, themeId) {
            win.toggled = category + ":" + field + ":" + themeId
        }
    }

    function ids(list) { return list.map(function (t) { return t.id }).join(",") }
    function hold() { win.held = view.items }
    function stillHeld() { return win.held === view.items }
}
)QML";

struct GalleryWindow {
    // First member: the facade below needs the application to exist.
    bool app = (seventhslide::test::ensure_qt_application(), true);
    seventhslide::app::SessionFacade facade;
    seventhslide::test::QmlScene scene;
    QQuickWindow* window = nullptr;
    QObject* view = nullptr;

    GalleryWindow()
    {
        window = qobject_cast<QQuickWindow*>(
            scene.create(k_gallery_qml,
                         QUrl::fromLocalFile(QStringLiteral(SEVENTHSLIDE_UI_QML_DIR "/")),
                         {{QStringLiteral("facade"), QVariant::fromValue(&facade)}}));
        REQUIRE(window != nullptr);
        view = window->property("view").value<QObject*>();
        REQUIRE(view != nullptr);
    }

    [[nodiscard]] QString ids(const char* list) const
    {
        QVariant out;
        REQUIRE(QMetaObject::invokeMethod(window, "ids", Q_RETURN_ARG(QVariant, out),
                                          Q_ARG(QVariant, view->property(list))));
        return out.toString();
    }
    [[nodiscard]] bool call_bool(const char* method) const
    {
        QVariant out;
        REQUIRE(QMetaObject::invokeMethod(window, method, Q_RETURN_ARG(QVariant, out)));
        return out.toBool();
    }
};

}  // namespace

TEST_CASE("Theme gallery view narrows the owner's themes and keeps their order", "[ui][gallery]")
{
    GalleryWindow g;
    CHECK(g.ids("matches") == QStringLiteral("a,b,c"));
    CHECK(g.ids("items") == QStringLiteral("a,b,c"));

    // Part of a tag, in any case, with spaces around it.
    g.view->setProperty("searchText", QStringLiteral(" STAG "));
    CHECK(g.ids("matches") == QStringLiteral("a"));
    CHECK(g.view->property("filtered").toBool());
    // A name by the library's search rule: accents and case aside.
    g.view->setProperty("searchText", QStringLiteral("\u00c0LPH"));
    CHECK(g.ids("matches") == QStringLiteral("b"));

    g.view->setProperty("searchText", QString());
    g.view->setProperty("defaultsOnly", true);
    CHECK(g.ids("matches") == QStringLiteral("c"));
    // With no default set, none is listed.
    g.view->setProperty("defaults", QVariantMap{});
    CHECK(g.ids("matches").isEmpty());
}

TEST_CASE("Theme gallery view leads the unfiltered list with the Inherit tiles", "[ui][gallery]")
{
    GalleryWindow g;
    const auto tile = [](const QString& id) {
        return QVariantMap{{QStringLiteral("id"), id}, {QStringLiteral("caption"), id}};
    };
    g.view->setProperty("inheritTiles", QVariantList{tile(QString())});
    CHECK(g.ids("items") == QStringLiteral(",a,b,c"));
    // Each tile picks its own id, in the order given.
    g.view->setProperty("inheritTiles",
                        QVariantList{tile(QString()), tile(QStringLiteral("@above"))});
    CHECK(g.ids("items") == QStringLiteral(",@above,a,b,c"));

    // A search hides it: it is not a match for anything.
    g.view->setProperty("searchText", QStringLiteral("a"));
    CHECK(!g.ids("items").startsWith(QLatin1Char(',')));
}

TEST_CASE("Theme gallery view lists its tags by name, numbers by value", "[ui][gallery]")
{
    GalleryWindow g;
    const QStringList tags{QStringLiteral("zion"), QStringLiteral("set 10"), QStringLiteral("\u00e9clat"),
                           QStringLiteral("set 2")};
    g.view->setProperty("themes", QVariantList{QVariantMap{{QStringLiteral("id"), QStringLiteral("a")},
                                                           {QStringLiteral("name"), QStringLiteral("Alpha")},
                                                           {QStringLiteral("tags"), tags}}});
    QStringList listed;
    for (const auto& tag : g.view->property("tagCatalog").toList()) {
        listed << tag.toMap().value(QStringLiteral("name")).toString();
    }
    CHECK(listed
          == QStringList{QStringLiteral("\u00e9clat"), QStringLiteral("set 2"), QStringLiteral("set 10"),
                         QStringLiteral("zion")});

    // A search finds the theme by one, and a tag picked keeps it: these tags
    // are a QStringList, as the controller gives them, not a JS array.
    g.view->setProperty("searchText", QStringLiteral("zion"));
    REQUIRE(QMetaObject::invokeMethod(g.view, "toggleTag", Q_ARG(QVariant, QStringLiteral("set 2"))));
    CHECK(g.ids("matches") == QStringLiteral("a"));
}

TEST_CASE("Theme gallery view narrows to every tag picked in its tag menu", "[ui][gallery]")
{
    using seventhslide::test::centre_of;
    using seventhslide::test::visible_text_under;
    GalleryWindow g;
    auto* window = g.window;
    QTest::qWait(50);
    const auto toggle = [&](const char* tag) {
        REQUIRE(QMetaObject::invokeMethod(g.view, "toggleTag", Q_ARG(QVariant, QString::fromLatin1(tag))));
    };

    // The menu lists each tag with how many themes carry it.
    QStringList counts;
    for (const auto& tag : g.view->property("tagCatalog").toList()) {
        const auto row = tag.toMap();
        counts << row.value(QStringLiteral("name")).toString() + QLatin1Char(':')
                      + row.value(QStringLiteral("count")).toString();
    }
    CHECK(counts == QStringList{QStringLiteral("live:2"), QStringLiteral("stage:1")});
    QObject* menu = g.view->findChild<QObject*>(QStringLiteral("themeTagMenu"));
    REQUIRE(menu != nullptr);
    REQUIRE(QMetaObject::invokeMethod(menu, "toggle"));
    QTest::qWait(30);
    REQUIRE(g.view->property("menuOpen").toBool());
    CHECK(g.view->property("searchFocused").toBool());
    auto* list = qobject_cast<QQuickItem*>(menu->findChild<QObject*>(QStringLiteral("tagMenuList")));
    REQUIRE(list != nullptr);
    QQuickItem* live = visible_text_under(list, QStringLiteral("live"));
    REQUIRE(live != nullptr);
    CHECK(visible_text_under(list, QStringLiteral("2")) != nullptr);

    // A tag picked narrows the cards, leaves the list for a chip and keeps
    // the menu open; a second narrows to the themes with both.
    seventhslide::test::click(window, centre_of(live));
    QTest::qWait(30);
    CHECK(g.view->property("filterTags").toStringList() == QStringList{QStringLiteral("live")});
    CHECK(g.ids("matches") == QStringLiteral("a,b"));
    CHECK(g.view->property("menuOpen").toBool());
    auto* chips = qobject_cast<QQuickItem*>(menu->findChild<QObject*>(QStringLiteral("tagMenuChips")));
    REQUIRE(chips != nullptr);
    CHECK(visible_text_under(chips, QStringLiteral("live")) != nullptr);
    CHECK(visible_text_under(list, QStringLiteral("live")) == nullptr);
    toggle("STAGE");  // any case: as the catalog spells it
    CHECK(g.view->property("filterTags").toStringList()
          == (QStringList{QStringLiteral("live"), QStringLiteral("stage")}));
    CHECK(g.ids("matches") == QStringLiteral("a"));
    CHECK(g.view->property("filtered").toBool());
    QTest::qWait(30);
    CHECK(visible_text_under(window->contentItem(), QStringLiteral("2 tags")) != nullptr);
    // A tag no theme carries is not narrowed to.
    toggle("nowhere");
    CHECK(g.view->property("filterTags").toStringList().size() == 2);

    // Defaults only follows the tags in the same menu, and leaves it open.
    toggle("live");
    toggle("stage");
    QTest::qWait(30);
    QQuickItem* defaults =visible_text_under(window->contentItem(), QStringLiteral("Defaults only"));
    REQUIRE(defaults != nullptr);
    CHECK(defaults->mapToScene(QPointF(0, 0)).y() > list->mapToScene(QPointF(0, 0)).y());
    seventhslide::test::click(window, centre_of(defaults));
    QTest::qWait(30);
    CHECK(g.view->property("defaultsOnly").toBool());
    CHECK(g.view->property("menuOpen").toBool());
    CHECK(g.ids("matches") == QStringLiteral("c"));
    g.view->setProperty("defaultsOnly", false);
    toggle("live");
    toggle("stage");

    // Picking one again drops it; reset drops them all.
    toggle("live");
    CHECK(g.view->property("filterTags").toStringList() == QStringList{QStringLiteral("stage")});
    REQUIRE(QMetaObject::invokeMethod(g.view, "reset"));
    CHECK(g.view->property("filterTags").toStringList().isEmpty());
    CHECK(g.ids("matches") == QStringLiteral("a,b,c"));

    // A tag no theme carries any more is no longer narrowed to.
    toggle("stage");
    g.view->setProperty("themes", QVariantList{QVariantMap{{QStringLiteral("id"), QStringLiteral("a")},
                                                           {QStringLiteral("name"), QStringLiteral("Beta")},
                                                           {QStringLiteral("tags"), QVariantList{}}}});
    CHECK(g.view->property("filterTags").toStringList().isEmpty());

    // Two spellings are one tag: either shows the themes with each.
    const auto spelled = [](const char* id, const char* tag) {
        return QVariantMap{{QStringLiteral("id"), QString::fromLatin1(id)},
                           {QStringLiteral("name"), QString::fromLatin1(id)},
                           {QStringLiteral("tags"), QStringList{QString::fromUtf8(tag)}}};
    };
    g.view->setProperty("themes", QVariantList{spelled("a", "\u00c9cole"), spelled("b", "\u00e9cole")});
    REQUIRE(QMetaObject::invokeMethod(g.view, "toggleTag", Q_ARG(QVariant, QStringLiteral("\u00c9COLE"))));
    CHECK(g.view->property("filterTags").toStringList().size() == 1);
    CHECK(g.ids("matches") == QStringLiteral("a,b"));
}

TEST_CASE("Theme gallery view keeps its card list while only the selection moves", "[ui][gallery]")
{
    // The Repeater rebuilds every card when its model changes identity, so the
    // lists are properties that change only with what they are computed from.
    GalleryWindow g;
    REQUIRE(QMetaObject::invokeMethod(g.window, "hold"));
    g.view->setProperty("selectedId", QStringLiteral("a"));
    CHECK(g.call_bool("stillHeld"));

    REQUIRE(QMetaObject::invokeMethod(g.view, "toggleTag", Q_ARG(QVariant, QStringLiteral("live"))));
    CHECK(!g.call_bool("stillHeld"));
}

TEST_CASE("Theme gallery view centres its empty state in the well", "[ui][gallery]")
{
    using seventhslide::test::visible_text_under;
    GalleryWindow g;
    g.view->setProperty("searchText", QStringLiteral("no such theme"));
    auto* window = g.window;
    QTest::qWait(50);

    QQuickItem* grid = nullptr;
    for (QQuickItem* item : g.view->findChildren<QQuickItem*>()) {
        if (item->inherits("QQuickFlickable") && item->property("cardMin").isValid()) {
            grid = item;
        }
    }
    REQUIRE(grid != nullptr);
    QQuickItem* title = visible_text_under(window->contentItem(), QStringLiteral("No matches"));
    QQuickItem* caption = visible_text_under(window->contentItem(),
                                             QStringLiteral("Nothing matches the search or filter."));
    REQUIRE(title != nullptr);
    REQUIRE(caption != nullptr);

    // Centred in the cards' area, both lines inside it: not centred in what
    // the area scrolls, which with no cards is only their padding tall.
    QQuickItem* column = title->parentItem();
    const QPointF centre = column->mapToItem(grid, QPointF(column->width() / 2, column->height() / 2));
    CHECK(std::abs(centre.x() - grid->width() / 2) <= 1);
    CHECK(std::abs(centre.y() - grid->height() / 2) <= 1);
    const QRectF area(0, 0, grid->width(), grid->height());
    for (QQuickItem* line : {title, caption}) {
        CHECK(area.contains(line->mapRectToItem(grid, QRectF(0, 0, line->width(), line->height()))));
    }
}

TEST_CASE("Theme gallery view closes its tag menu when asked", "[ui][gallery]")
{
    GalleryWindow g;
    QObject* menu = g.view->findChild<QObject*>(QStringLiteral("themeTagMenu"));
    REQUIRE(menu != nullptr);
    const auto is_open = [&] { return g.view->property("menuOpen").toBool(); };
    REQUIRE(QMetaObject::invokeMethod(menu, "toggle"));
    REQUIRE(QTest::qWaitFor(is_open));
    REQUIRE(QMetaObject::invokeMethod(g.view, "closeMenus"));
    CHECK(QTest::qWaitFor([&] { return !is_open(); }));
}

TEST_CASE("Theme gallery view: a card's Default chip makes it the default", "[ui][gallery]")
{
    using seventhslide::test::centre_of;
    using seventhslide::test::visible_text_under;
    GalleryWindow g;
    g.view->setProperty("editable", true);
    auto* window = g.window;
    QTest::qWait(50);

    // The card named ``name``: up from its name to the item with its theme id.
    const auto card_of = [&](const QString& name) -> QQuickItem* {
        QQuickItem* item = visible_text_under(window->contentItem(), name);
        while (item && !item->property("themeId").isValid()) {
            item = item->parentItem();
        }
        REQUIRE(item != nullptr);
        return item;
    };
    QQuickItem* alpha = card_of(QStringLiteral("alpha"));
    QQuickItem* gamma = card_of(QStringLiteral("Gamma"));

    // Gamma holds the song default and shows it; alpha shows nothing until
    // the pointer is on it, then the chip it could take: a song theme is only
    // ever the songs' default.
    CHECK(visible_text_under(gamma, QStringLiteral("DEFAULT")) != nullptr);
    CHECK(visible_text_under(alpha, QStringLiteral("DEFAULT")) == nullptr);
    QTest::mouseMove(window, centre_of(alpha));
    // Shown once the hover has reached the card and it is laid out again: a
    // frame or two, longer on a slow or busy machine.
    QQuickItem* song = nullptr;
    REQUIRE(QTest::qWaitFor([&] { return (song = visible_text_under(alpha, QStringLiteral("DEFAULT"))) != nullptr; },
                            2000));
    REQUIRE(visible_text_under(alpha, QStringLiteral("BIBLE")) == nullptr);
    REQUIRE(visible_text_under(alpha, QStringLiteral("MEDIA")) == nullptr);
    // The pointer moved onto a chip: it stays, blue, so it can be clicked -
    // and stays from frame to frame, not hidden as the chip takes the hover.
    // Blue once the hover has reached the chip, and from then on in every
    // frame. A chip only just shown takes no hover from the move that lands
    // on it in its first frame, and a move to where the pointer already is
    // is no move, so the pointer stirs on the chip until it is blue, as a
    // hand's would; longer on a slow or busy machine.
    const auto blue = [&] {
        QQuickItem* chip = visible_text_under(alpha, QStringLiteral("DEFAULT"));
        return chip != nullptr && chip->parentItem()->property("tone").toString() == QStringLiteral("accent");
    };
    int stir = 0;
    REQUIRE(QTest::qWaitFor(
        [&] {
            QTest::mouseMove(window, centre_of(song) + QPoint(++stir % 2, 0));
            return blue();
        },
        2000));
    for (int i = 0; i < 10; ++i) {
        QTest::qWait(20);
        QQuickItem* still = visible_text_under(alpha, QStringLiteral("DEFAULT"));
        REQUIRE(still != nullptr);
        REQUIRE(still->parentItem()->property("tone").toString() == QStringLiteral("accent"));
    }
    // Found again where it is now, and the click's effect waited for: on a
    // slow or busy machine either can lag the pointer.
    REQUIRE((song = visible_text_under(alpha, QStringLiteral("DEFAULT"))) != nullptr);
    seventhslide::test::click(window, centre_of(song));
    CHECK(QTest::qWaitFor(
        [&] { return g.window->property("toggled").toString() == QStringLiteral("song:theme:b"); },
        2000));

    // A chip the card already holds does nothing.
    g.window->setProperty("toggled", QString());
    const QPoint held = centre_of(visible_text_under(gamma, QStringLiteral("DEFAULT")));
    QTest::mouseMove(window, held);
    QTest::qWait(20);
    seventhslide::test::click(window, held);
    CHECK(g.window->property("toggled").toString().isEmpty());

    // A background can be the songs' default or Bible's: each has its chip.
    const auto holds = [](const char* theme) {
        return QVariantMap{{QStringLiteral("bg"), QString::fromLatin1(theme)}};
    };
    g.view->setProperty("editable", false);
    g.view->setProperty("kind", QStringLiteral("bg"));
    g.view->setProperty("defaults", QVariantMap{{QStringLiteral("song"), holds("b")},
                                                {QStringLiteral("bible"), holds("c")}});
    CHECK(visible_text_under(alpha, QStringLiteral("SONG")) != nullptr);
    CHECK(visible_text_under(alpha, QStringLiteral("BIBLE")) == nullptr);
    CHECK(visible_text_under(gamma, QStringLiteral("SONG")) == nullptr);
    CHECK(visible_text_under(gamma, QStringLiteral("BIBLE")) != nullptr);
}

TEST_CASE("Theme gallery view asks only for the pictures near the view", "[ui][gallery]")
{
    GalleryWindow g;
    QVariantList many;
    for (int i = 0; i < 200; ++i) {
        const QString id = QStringLiteral("t%1").arg(i, 3, 10, QLatin1Char('0'));
        many.push_back(QVariantMap{{QStringLiteral("id"), id},
                                   {QStringLiteral("name"), id},
                                   {QStringLiteral("tags"), QStringList{}}});
    }
    seventhslide::app::add_image_providers(g.scene.engine(), g.facade);
    g.view->setProperty("outputName", QStringLiteral("Main"));
    g.view->setProperty("themes", many);
    auto* window = g.window;
    QTest::qWait(50);

    // Whether the card for ``id`` has asked for its picture.
    const auto asked = [&](const QString& id) {
        for (QQuickItem* item : seventhslide::test::visible_items_of(window->contentItem(), "QQuickItem")) {
            if (item->objectName() == QStringLiteral("themeThumb")
                && item->parentItem()->parentItem()->property("themeId").toString() == id) {
                return !item->property("source").toUrl().isEmpty();
            }
        }
        FAIL("no card for " << id.toStdString());
        return false;
    };

    CHECK(asked(QStringLiteral("t000")));
    CHECK_FALSE(asked(QStringLiteral("t199")));

    // Brought into view it asks; what it left behind keeps its picture.
    REQUIRE(QMetaObject::invokeMethod(g.view, "reveal", Q_ARG(QVariant, QStringLiteral("t199"))));
    QTest::qWait(50);
    CHECK(asked(QStringLiteral("t199")));
    CHECK(asked(QStringLiteral("t000")));
}

// Its pictures made ahead of it, a gallery is never seen filling in.
TEST_CASE("Theme gallery view shows pictures in memory from its first frame", "[ui][gallery]")
{
    const seventhslide::test::TempDir dir;
    GalleryWindow g;
    REQUIRE(g.facade.open_database(dir.path / "library.db"));
    auto& themes = *g.facade.library_show().themes();
    const auto main = QStringLiteral("Main");
    const auto listed = themes.list(main, QStringLiteral("song"));
    REQUIRE_FALSE(listed.isEmpty());
    g.facade.warm_galleries();
    REQUIRE(QTest::qWaitFor([&] { return !themes.warming(); }, 30000));

    seventhslide::app::add_image_providers(g.scene.engine(), g.facade);
    g.view->setProperty("themes", QVariantList{});
    g.view->setProperty("outputName", main);
    g.view->setProperty("themes", listed);
    // Looked at before the event loop runs, so before a frame could be drawn.
    const auto check_shown = [&](const QSize& size) {
        int shown = 0;
        for (QQuickItem* item :
             seventhslide::test::visible_items_of(g.window->contentItem(), "QQuickItem")) {
            if (item->objectName() == QStringLiteral("themeThumb")) {
                CHECK(item->property("status").toInt() == 1);  // Image.Ready
                CHECK(item->implicitWidth() / item->implicitHeight()
                      == Catch::Approx(double(size.width()) / size.height()).margin(0.02));
                ++shown;
            }
        }
        CHECK(shown > 0);
    };
    check_shown(QSize(1920, 1080));

    // The output is given another shape: its new pictures, made again meanwhile.
    REQUIRE_FALSE(g.facade.library_show()
                      .outputSettings()
                      ->updateOutputSettings(main, {{QStringLiteral("canvasWidth"), 1080},
                                                    {QStringLiteral("canvasHeight"), 1920}})
                      .contains(QStringLiteral("error")));
    REQUIRE(QTest::qWaitFor([&] { return !themes.warming(); }, 30000));
    g.view->setProperty("themes", QVariantList{});
    g.view->setProperty("themes", themes.list(main, QStringLiteral("song")));
    check_shown(QSize(1080, 1920));
}
