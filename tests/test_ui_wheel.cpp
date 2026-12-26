// The wheel over a view that scrolls inside a page that scrolls: whichever the
// pointer is over moves, and only that one.

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "facade_helpers.hpp"
#include "operator_ui.hpp"
#include "test_qml.hpp"
#include "test_wait.hpp"
#include "ui_test_helpers.hpp"

#include <QCoreApplication>
#include <QCursor>
#include <QObject>
#include <QPoint>
#include <QQuickItem>
#include <QQuickWindow>
#include <QString>
#include <QTest>
#include <QWheelEvent>

using seventhslide::test::centre_of;
using seventhslide::test::DiskFacade;
using seventhslide::test::in_view;
using seventhslide::test::InOwnFolder;
using seventhslide::test::laid_out;
using seventhslide::test::need;
using seventhslide::test::need_qml_object;
using seventhslide::test::OperatorUi;
using seventhslide::test::QmlScene;
using seventhslide::test::wait_until;

namespace {

// A page longer than its window: a well with more rows than it shows, one that
// shows all of its rows, several lines typed, a button, and room below them.
constexpr const char* k_page_qml = R"QML(
import QtQuick
import SeventhSlide as Ui

Window {
    id: win
    width: 400; height: 500; visible: true
    property alias page: page
    property alias list: list
    property alias shortList: shortList
    property alias words: words
    property alias button: button
    property alias rest: rest

    component Rows: Ui.WellList {
        id: rows
        delegate: Item { width: 100; height: 30 }
    }

    Item {
        anchors.fill: parent
        anchors.margins: 40

        Ui.ScrollPage {
            id: page
            Ui.ListWell {
                width: page.columnWidth; height: 102
                Ui.WellPane { Rows { id: list; model: 10 } }
            }
            Ui.ListWell {
                width: page.columnWidth; height: 102
                Ui.WellPane { Rows { id: shortList; model: 2 } }
            }
            Ui.DialogTextArea {
                id: words
                width: page.columnWidth; height: 102
                text: "one\n".repeat(20)
            }
            Ui.AppButton { id: button; label: "Press" }
            Item { id: rest; width: page.columnWidth; height: 600 }
        }
    }
}
)QML";

/// A mouse's wheel and a touchpad over the middle of what they are aimed at,
/// each event 20 ms after the one before unless told otherwise.
class Wheel {
public:
    explicit Wheel(QQuickWindow* window) : window_(window) {}

    /// ``notches`` of a mouse's wheel, up when above 0.
    void roll(QQuickItem* over, int notches, quint64 later = 20)
    {
        send(over, {}, {0, 120 * notches}, Qt::NoScrollPhase, later);
    }

    /// One event of a touchpad's scroll, by ``by`` pixels; whether anything took it.
    bool swipe(QQuickItem* over, Qt::ScrollPhase phase, QPoint by = {}, quint64 later = 20)
    {
        return send(over, by, by * 2, phase, later);
    }

private:
    bool send(QQuickItem* over, QPoint pixels, QPoint angle, Qt::ScrollPhase phase, quint64 later)
    {
        now_ += later;
        const QPoint at = centre_of(over);
        REQUIRE(in_view(over, at));
        QWheelEvent event(QPointF(at), window_->mapToGlobal(QPointF(at)), pixels, angle,
                          Qt::NoButton, Qt::NoModifier, phase, false,
                          phase == Qt::NoScrollPhase ? Qt::MouseEventNotSynthesized
                                                     : Qt::MouseEventSynthesizedBySystem);
        event.setTimestamp(now_);
        QCoreApplication::sendEvent(window_, &event);
        return event.isAccepted();
    }

    QQuickWindow* window_;
    quint64 now_ = 1000;
};

qreal scrolled(const QQuickItem* view)
{
    return view->property("contentY").toReal();
}

qreal furthest(const QQuickItem* view)
{
    return view->property("contentHeight").toReal() + view->property("bottomMargin").toReal() - view->height();
}

/// Wait until ``view`` has come to rest.
void at_rest(const QQuickItem* view)
{
    REQUIRE(wait_until([view] { return !view->property("moving").toBool(); }));
}

struct Page {
    Page()
        : window(qobject_cast<QQuickWindow*>(scene.create(k_page_qml)))
        , wheel(need(window))
    {
        laid_out(window);
        REQUIRE(furthest(page()) > 100);
        REQUIRE(scrolled(page()) == 0);
    }

    [[nodiscard]] QQuickItem* named(const char* name) const
    {
        return need(window->property(name).value<QQuickItem*>());
    }
    [[nodiscard]] QQuickItem* page() const { return named("page"); }

    QmlScene scene;
    QQuickWindow* window;
    Wheel wheel;
};

}  // namespace

TEST_CASE("The wheel over a well with more than it shows moves the well, never the page", "[ui][wheel]")
{
    Page p;
    const bool typed = GENERATE(false, true);
    INFO((typed ? "lines typed" : "a list"));
    QQuickItem* view = typed ? need(qobject_cast<QQuickItem*>(need_qml_object(p.named("words"), "ScrollArea")))
                             : p.named("list");
    const qreal least = -view->property("topMargin").toReal();
    const qreal most = furthest(view);
    REQUIRE(most > 100);
    const auto stands_at = [&](qreal y) { REQUIRE(view->setProperty("contentY", y)); };
    // Not at its top, so it would show a roll up as well.
    REQUIRE(p.page()->setProperty("contentY", 20));

    SECTION("a notch that reaches past its end")
    {
        stands_at(most - 10);
        p.wheel.roll(view, -1);
        CHECK(wait_until([&] { return scrolled(view) == most; }));
    }
    SECTION("a notch at its end")
    {
        stands_at(most);
        p.wheel.roll(view, -1);
        CHECK(scrolled(view) == most);
    }
    SECTION("a notch up at its top")
    {
        stands_at(least);
        p.wheel.roll(view, 1);
        CHECK(scrolled(view) == least);
    }
    SECTION("two notches in one millisecond")
    {
        stands_at(20);
        p.wheel.roll(view, -1);
        p.wheel.roll(view, -1, 0);
        at_rest(view);
        CHECK(scrolled(view) > 20);
    }
    SECTION("a touchpad's scroll, its events two in one millisecond")
    {
        stands_at(20);
        p.wheel.swipe(view, Qt::ScrollBegin);
        for (int i = 0; i < 4; ++i) {
            p.wheel.swipe(view, Qt::ScrollUpdate, {0, -5});
            p.wheel.swipe(view, Qt::ScrollUpdate, {0, -5}, 0);
        }
        p.wheel.swipe(view, Qt::ScrollEnd);
        at_rest(view);
        CHECK(scrolled(view) > 20);
        CHECK(scrolled(view) < most);
    }
    SECTION("a touchpad's scroll on past its end")
    {
        // A start with a way to go already, as a Magic Mouse sends, the view
        // keeps while it is at neither end.
        const int at_once = GENERATE(0, -5);
        stands_at(most - 10);
        CHECK(p.wheel.swipe(view, Qt::ScrollBegin, {0, at_once}) == (at_once != 0));
        for (int i = 0; i < 5; ++i) {
            p.wheel.swipe(view, Qt::ScrollUpdate, {0, -10});
        }
        // A little back, and on again.
        p.wheel.swipe(view, Qt::ScrollUpdate, {0, 5});
        p.wheel.swipe(view, Qt::ScrollUpdate, {0, 5});
        // The speed it was let go at, as macOS sends it on.
        for (int i = 0; i < 5; ++i) {
            p.wheel.swipe(view, Qt::ScrollMomentum, {0, -10});
        }
        p.wheel.swipe(view, Qt::ScrollEnd);
        at_rest(view);
        CHECK(scrolled(view) == most);
    }
    at_rest(p.page());
    CHECK(scrolled(p.page()) == 20);
}

TEST_CASE("The wheel anywhere else on a page moves the page", "[ui][wheel]")
{
    Page p;
    QQuickItem* list = p.named("list");
    const auto page_moved = [&] {
        at_rest(p.page());
        return scrolled(p.page()) > 0;
    };

    SECTION("beside its wells")
    {
        // (Its middle in sight.)
        p.named("rest")->setHeight(160);
        p.wheel.roll(p.named("rest"), -1);
        CHECK(page_moved());
    }
    SECTION("over a well that shows all it has")
    {
        p.wheel.roll(p.named("shortList"), -1);
        CHECK(page_moved());
        CHECK(scrolled(p.named("shortList")) <= 0);
    }
    SECTION("over a well held still, as while a row is dragged")
    {
        list->setProperty("interactive", false);
        p.wheel.roll(list, -1);
        CHECK(page_moved());
    }
    CHECK(scrolled(list) == -list->property("topMargin").toReal());
}

TEST_CASE("The sideways wheel over a well goes on to what is beneath it", "[ui][wheel]")
{
    Page p;
    // (Nothing here takes it.)
    CHECK_FALSE(p.wheel.swipe(p.named("list"), Qt::ScrollUpdate, {-10, 0}));
}

TEST_CASE("A touchpad's scroll that passes between a page and its well leaves both right", "[ui][wheel]")
{
    Page p;
    QQuickItem* list = p.named("list");
    QQuickItem* beside = p.named("shortList");
    const auto swipe_on = [&](QQuickItem* over, int by = -5) {
        for (int i = 0; i < 4; ++i) {
            p.wheel.swipe(over, Qt::ScrollUpdate, {0, by});
        }
    };

    // Begun on the page, which brings a well under the pointer: the page goes on.
    QQuickItem* words = p.named("words");
    p.wheel.swipe(beside, Qt::ScrollBegin);
    swipe_on(beside);
    const qreal reached = scrolled(p.page());
    swipe_on(words);
    CHECK(scrolled(p.page()) > reached);
    p.wheel.swipe(words, Qt::ScrollEnd);
    at_rest(p.page());

    // Up the page too, a well at its top under the pointer.
    REQUIRE(p.page()->setProperty("contentY", 60));
    p.wheel.swipe(beside, Qt::ScrollBegin);
    // (In the first few the page only takes hold of the scroll.)
    swipe_on(list, 5);
    const qreal back_at = scrolled(p.page());
    swipe_on(list, 5);
    CHECK(scrolled(p.page()) < back_at);
    p.wheel.swipe(list, Qt::ScrollEnd);
    at_rest(p.page());

    // Let go over the well: the page comes to rest.
    REQUIRE(p.page()->setProperty("contentY", 0));
    p.wheel.swipe(beside, Qt::ScrollBegin);
    swipe_on(beside);
    CHECK(scrolled(p.page()) > 0);
    CHECK(p.page()->property("moving").toBool());
    p.wheel.swipe(list, Qt::ScrollEnd);
    at_rest(p.page());

    // Begun over the well, gone on with on the page: the page goes from where
    // it stands, not from where it stood at the scroll before.
    REQUIRE(p.page()->setProperty("contentY", 60));
    p.wheel.swipe(list, Qt::ScrollBegin, {0, -5});
    swipe_on(beside);
    CHECK(scrolled(p.page()) > 60);
    p.wheel.swipe(beside, Qt::ScrollEnd);
    at_rest(p.page());
}

TEST_CASE("The pointer over what a page and its wells hold has the shape that sets", "[ui][wheel]")
{
    Page p;
    const auto shape_over = [&](const char* name) {
        QTest::mouseMove(p.window, centre_of(p.named(name)));
        return p.window->cursor().shape();
    };
    CHECK(shape_over("words") == Qt::IBeamCursor);
    CHECK(shape_over("button") == Qt::PointingHandCursor);
    CHECK(shape_over("list") == Qt::ArrowCursor);
}

TEST_CASE("Settings > Stacks: the wheel moves the pile or the page, whichever it is over",
          "[ui][settings][wheel]")
{
    InOwnFolder<DiskFacade> facade;
    for (int i = 0; i < 12; ++i) {
        REQUIRE(facade.library_show().stacks()->addStack(QStringLiteral("Stack %1").arg(i)).isEmpty());
    }
    OperatorUi ui(facade);
    ui.window()->resize(1200, 560);
    QQuickItem* dialog = ui.open_settings("stacks");
    auto* page = need(qobject_cast<QQuickItem*>(need_qml_object(dialog, "SettingsStacksPanel")));
    auto* pile = need(qobject_cast<QQuickItem*>(need_qml_object(dialog, "SettingsStackStage")));
    REQUIRE(wait_until([&] { return furthest(pile) > 50 && furthest(page) > 50; }));
    laid_out(ui.window());

    Wheel wheel(ui.window());
    for (int i = 0; i < 8; ++i) {
        wheel.roll(pile, -1);
        at_rest(pile);
    }
    at_rest(page);
    CHECK(pile->property("atYEnd").toBool());
    CHECK(scrolled(page) == 0);

    const qreal pile_at = scrolled(pile);
    wheel.roll(need(seventhslide::test::visible_named(dialog, QStringLiteral("stackNew"))), -1);
    at_rest(page);
    CHECK(scrolled(page) > 0);
    CHECK(scrolled(pile) == pile_at);
}
