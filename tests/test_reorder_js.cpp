// Drag-to-reorder arithmetic (src/ui/js/Reorder.js): where a pointer drops a
// row, and where the row lands; and how far a drag scrolls its list
// (src/ui/js/MultiSelect.js). Run through a real QML engine the way the lists
// load it.

#include <catch2/catch_test_macros.hpp>

#include "test_qml.hpp"

#include <QMetaObject>
#include <QString>
#include <QUrl>
#include <QVariant>
#include <QVariantMap>

namespace {

QUrl probe_url()
{
    return QUrl::fromLocalFile(QStringLiteral(SEVENTHSLIDE_UI_QML_DIR)
                               + QStringLiteral("/js/ReorderProbe.qml"));
}

QVariantMap run(QObject* probe)
{
    QVariant out;
    REQUIRE(QMetaObject::invokeMethod(probe, "run", Q_RETURN_ARG(QVariant, out)));
    return out.toMap();
}

}  // namespace

TEST_CASE("Reorder.js: where a dropped row lands", "[ui][reorder]")
{
    seventhslide::test::QmlScene scene;
    QObject* probe = scene.create(R"(
import QtQuick
import "Reorder.js" as Reorder
QtObject {
    function run() {
        return {
            // 3 rows 20 tall, 4 apart: tops 0, 24, 48.
            pitchTop: Reorder.slotByPitch(3, 20, 4, 0),
            pitchUpperHalf: Reorder.slotByPitch(3, 20, 4, 9),
            pitchLowerHalf: Reorder.slotByPitch(3, 20, 4, 11),
            pitchPastEnd: Reorder.slotByPitch(3, 20, 4, 500),
            downOne: Reorder.landing(0, 2, 3),
            upOne: Reorder.landing(2, 1, 3),
            toEnd: Reorder.landing(0, 3, 3),
            ownSlot: Reorder.landing(1, 1, 3),
            slotBelowSelf: Reorder.landing(1, 2, 3),
            pastEnd: Reorder.landing(0, 4, 3),
            moved: Reorder.moved(["a", "b", "c"], 0, 2).join(","),
            // a b c d, b moved to 3: a c d b.
            followsRight: Reorder.indexAfterMove(1, 1, 3),
            betweenRight: Reorder.indexAfterMove(2, 1, 3),
            lastRight: Reorder.indexAfterMove(3, 1, 3),
            beforeRight: Reorder.indexAfterMove(0, 1, 3),
            // a b c d, d moved to 1: a d b c.
            followsLeft: Reorder.indexAfterMove(3, 3, 1),
            betweenLeft: Reorder.indexAfterMove(1, 3, 1),
            beforeLeft: Reorder.indexAfterMove(0, 3, 1),
            shownPicked: Reorder.shownIndex(["a", "b", "c"], "b"),
            shownNonePicked: Reorder.shownIndex(["a", "b", "c"], ""),
            shownGone: Reorder.shownIndex(["a", "b", "c"], "x"),
            shownEmpty: Reorder.shownIndex([], ""),
            stepUpFirst: Reorder.canStep(0, 3, -1),
            stepDownFirst: Reorder.canStep(0, 3, 1),
            stepDownLast: Reorder.canStep(2, 3, 1),
            stepNone: Reorder.canStep(-1, 0, 1)
        }
    }
}
)",
                                  probe_url());
    const QVariantMap r = run(probe);
    const auto num = [&r](const char* key) { return r.value(QLatin1String(key)).toInt(); };

    CHECK(num("pitchTop") == 0);
    CHECK(num("pitchUpperHalf") == 0);
    CHECK(num("pitchLowerHalf") == 1);
    CHECK(num("pitchPastEnd") == 3);
    CHECK(num("downOne") == 1);
    CHECK(num("upOne") == 1);
    CHECK(num("toEnd") == 2);
    CHECK(num("ownSlot") == -1);       // dropped where it is
    CHECK(num("slotBelowSelf") == -1); // just below itself is still where it is
    CHECK(num("pastEnd") == -1);
    CHECK(r.value(QStringLiteral("moved")).toString() == QStringLiteral("b,c,a"));
    CHECK(num("followsRight") == 3);
    CHECK(num("betweenRight") == 1);
    CHECK(num("lastRight") == 2);
    CHECK(num("beforeRight") == 0);
    CHECK(num("followsLeft") == 1);
    CHECK(num("betweenLeft") == 2);
    CHECK(num("beforeLeft") == 0);
    // The row the arrows act on: the picked one, else the first.
    CHECK(num("shownPicked") == 1);
    CHECK(num("shownNonePicked") == 0);
    CHECK(num("shownGone") == 0);
    CHECK(num("shownEmpty") == -1);
    CHECK_FALSE(r.value(QStringLiteral("stepUpFirst")).toBool());
    CHECK(r.value(QStringLiteral("stepDownFirst")).toBool());
    CHECK_FALSE(r.value(QStringLiteral("stepDownLast")).toBool());
    CHECK_FALSE(r.value(QStringLiteral("stepNone")).toBool());
}

TEST_CASE("Reorder.js: where a row is once a run of rows moved", "[ui][reorder]")
{
    seventhslide::test::QmlScene scene;
    QObject* probe = scene.create(R"(
import QtQuick
import "Reorder.js" as Reorder
QtObject {
    function run() {
        // a b c d e f; b c to slot 5 (before f): a d e b c f.
        const down = [0, 1, 2, 3, 4, 5].map(i => Reorder.indexAfterRowsMoved(i, 1, 2, 5))
        // a b c d e f; d e to slot 1 (before b): a d e b c f.
        const up = [0, 1, 2, 3, 4, 5].map(i => Reorder.indexAfterRowsMoved(i, 3, 4, 1))
        return {
            down: down.join(","),
            up: up.join(","),
            none: Reorder.indexAfterRowsMoved(-1, 1, 2, 5)
        }
    }
}
)",
                                  probe_url());
    const QVariantMap r = run(probe);
    CHECK(r.value(QStringLiteral("down")).toString() == QStringLiteral("0,3,4,1,2,5"));
    CHECK(r.value(QStringLiteral("up")).toString() == QStringLiteral("0,3,4,1,2,5"));
    CHECK(r.value(QStringLiteral("none")).toInt() == -1);
}

TEST_CASE("Reorder.js: rows moved together land as one block", "[ui][reorder]")
{
    seventhslide::test::QmlScene scene;
    QObject* probe = scene.create(R"(
import QtQuick
import "Reorder.js" as Reorder
QtObject {
    function run() {
        const ids = [1, 2, 3, 4, 5, 6]
        const show = list => list === null ? "null" : list.join(",")
        return {
            // 2 and 4 to slot 5 (before 6): they keep their order.
            down: show(Reorder.movedBlock(ids, [4, 2], 5)),
            // 3 and 5 to slot 1 (before 2).
            up: show(Reorder.movedBlock(ids, [3, 5], 1)),
            toStart: show(Reorder.movedBlock(ids, [6], 0)),
            toEnd: show(Reorder.movedBlock(ids, [1, 2], 6)),
            // A slot inside the block leaves it where it was.
            insideBlock: show(Reorder.movedBlock(ids, [2, 3, 4], 3)),
            // Slots past either end are held to the list.
            pastEnd: show(Reorder.movedBlock(ids, [1], 99)),
            beforeStart: show(Reorder.movedBlock(ids, [6], -3)),
            // Ids compare as numbers.
            asText: show(Reorder.movedBlock(ids, ["5"], 0)),
            noneThere: show(Reorder.movedBlock(ids, [7, 8], 2)),
            nothingMoved: show(Reorder.movedBlock(ids, [], 2))
        }
    }
}
)",
                                  probe_url());
    const QVariantMap r = run(probe);
    const auto text = [&](const char* key) { return r.value(QString::fromLatin1(key)).toString(); };
    CHECK(text("down") == QStringLiteral("1,3,5,2,4,6"));
    CHECK(text("up") == QStringLiteral("1,3,5,2,4,6"));
    CHECK(text("toStart") == QStringLiteral("6,1,2,3,4,5"));
    CHECK(text("toEnd") == QStringLiteral("3,4,5,6,1,2"));
    CHECK(text("insideBlock") == QStringLiteral("1,2,3,4,5,6"));
    CHECK(text("pastEnd") == QStringLiteral("2,3,4,5,6,1"));
    CHECK(text("beforeStart") == QStringLiteral("6,1,2,3,4,5"));
    CHECK(text("asText") == QStringLiteral("5,1,2,3,4,6"));
    CHECK(text("noneThere") == QStringLiteral("null"));
    CHECK(text("nothingMoved") == QStringLiteral("null"));
}

TEST_CASE("Reorder.js: the slot under the pointer in a spaced list", "[ui][reorder]")
{
    seventhslide::test::QmlScene scene;
    QObject* probe = scene.create(R"(
import QtQuick
import "Reorder.js" as Reorder
ListView {
    id: view
    width: 100
    height: 400
    // 4 rows 20 tall, 4 apart: tops 0, 24, 48, 72; the last ends at 92.
    model: 4
    spacing: 4
    delegate: Rectangle {
        required property int index
        width: ListView.view.width
        height: 20
    }
    function run() {
        view.forceLayout()
        return {
            count: view.count,
            upperHalf: Reorder.slotInView(view, 5),
            lowerHalf: Reorder.slotInView(view, 15),
            firstGap: Reorder.slotInView(view, 22),
            secondGap: Reorder.slotInView(view, 46),
            lastRow: Reorder.slotInView(view, 85),
            justBelowLast: Reorder.slotInView(view, 94),
            farBelow: Reorder.slotInView(view, 300)
        }
    }
}
)",
                                  probe_url());
    const QVariantMap r = run(probe);
    const auto num = [&r](const char* key) { return r.value(QLatin1String(key)).toInt(); };

    REQUIRE(num("count") == 4);
    CHECK(num("upperHalf") == 0);
    CHECK(num("lowerHalf") == 1);
    // The spacing between two rows drops between them, not after the last row.
    CHECK(num("firstGap") == 1);
    CHECK(num("secondGap") == 2);
    CHECK(num("lastRow") == 4);
    CHECK(num("justBelowLast") == 4);
    CHECK(num("farBelow") == 4);
}

TEST_CASE("Reorder.js: the slot under the pointer in a horizontal list", "[ui][reorder]")
{
    seventhslide::test::QmlScene scene;
    QObject* probe = scene.create(R"(
import QtQuick
import "Reorder.js" as Reorder
ListView {
    id: view
    width: 400
    height: 100
    orientation: ListView.Horizontal
    // 3 cards 20, 60 and 20 wide, 4 apart: at 0, 24 and 88; the last ends at
    // 108. The second is shorter than the list.
    model: [20, 60, 20]
    spacing: 4
    delegate: Rectangle {
        required property int modelData
        required property int index
        width: modelData
        height: index === 1 ? 30 : 100
    }
    function run() {
        view.forceLayout()
        return {
            count: view.count,
            before: Reorder.slotInView(view, -5),
            firstHalf: Reorder.slotInView(view, 5),
            secondHalf: Reorder.slotInView(view, 15),
            firstGap: Reorder.slotInView(view, 22),
            shortFirstHalf: Reorder.slotInView(view, 50),
            shortSecondHalf: Reorder.slotInView(view, 60),
            lastCard: Reorder.slotInView(view, 105),
            farAfter: Reorder.slotInView(view, 300)
        }
    }
}
)",
                                  probe_url());
    const QVariantMap r = run(probe);
    const auto num = [&r](const char* key) { return r.value(QLatin1String(key)).toInt(); };

    REQUIRE(num("count") == 3);
    CHECK(num("before") == 0);
    CHECK(num("firstHalf") == 0);
    CHECK(num("secondHalf") == 1);
    CHECK(num("firstGap") == 1);
    CHECK(num("shortFirstHalf") == 1);
    CHECK(num("shortSecondHalf") == 2);
    CHECK(num("lastCard") == 3);
    CHECK(num("farAfter") == 3);
}

// A list scrolled far places its rows by their sizes as it learns them, so
// back at its start its first row may stand past 0 (the rundown's stood at
// 13). Above that row drops before it, whether the row is made or only the
// content's start (its origin) is known. A stand-in list puts the rows there:
// Qt's estimates do not on every platform.
TEST_CASE("Reorder.js: the slot above a first row that starts past 0", "[ui][reorder]")
{
    seventhslide::test::QmlScene scene;
    QObject* probe = scene.create(R"(
import QtQuick
import "Reorder.js" as Reorder
QtObject {
    // 3 rows 20 tall, 4 apart, the first at 13: tops 13, 37, 61. Without
    // ``firstMade``, the first row is not made (only the origin says where
    // it starts). The content starts at ``origin``: before 13 when a header
    // stands above the rows.
    function list(firstMade, origin) {
        const rows = [0, 1, 2].map(i => ({ y: 13 + 24 * i, height: 20 }))
        const at = function (y) {
            const i = rows.findIndex(r => y >= r.y && y < r.y + r.height)
            return i === 0 && !firstMade ? -1 : i
        }
        return {
            count: rows.length,
            width: 100,
            spacing: 4,
            originY: origin,
            itemAtIndex: i => (i === 0 && !firstMade) ? null : rows[i],
            indexAt: (x, y) => at(y)
        }
    }
    function run() {
        const made = list(true, 13)
        const unmade = list(false, 13)
        return {
            above: Reorder.slotInView(made, 12),
            atTop: Reorder.slotInView(made, 13),
            upperHalf: Reorder.slotInView(made, 18),
            lowerHalf: Reorder.slotInView(made, 28),
            firstGap: Reorder.slotInView(made, 35),
            lastRow: Reorder.slotInView(made, 75),
            below: Reorder.slotInView(made, 300),
            aboveUnmade: Reorder.slotInView(unmade, 12),
            secondUnmade: Reorder.slotInView(unmade, 40),
            // A header 30 tall above the rows: its foot still drops before
            // the first row.
            aboveHeader: Reorder.slotInView(list(true, -17), 12)
        }
    }
}
)",
                                  probe_url());
    const QVariantMap r = run(probe);
    const auto num = [&r](const char* key) { return r.value(QLatin1String(key)).toInt(); };

    CHECK(num("above") == 0);
    CHECK(num("atTop") == 0);
    CHECK(num("upperHalf") == 0);
    CHECK(num("lowerHalf") == 1);
    CHECK(num("firstGap") == 1);
    CHECK(num("lastRow") == 3);
    CHECK(num("below") == 3);
    CHECK(num("aboveUnmade") == 0);
    CHECK(num("secondUnmade") == 1);
    CHECK(num("aboveHeader") == 0);
}

// A drag's scroll stops at the ends of the list's content, which need not
// start at 0 (its origin): here a header above the rows starts it at -100.
TEST_CASE("MultiSelect.js: a drag's scroll stops at the ends of the content", "[ui][reorder]")
{
    seventhslide::test::QmlScene scene;
    QObject* probe = scene.create(R"(
import QtQuick
import "MultiSelect.js" as MultiSelect
ListView {
    id: view
    width: 100
    height: 200
    header: Item {
        width: 100
        height: 100
    }
    model: 30
    delegate: Rectangle {
        required property int index
        width: ListView.view.width
        height: 20
    }
    function run() {
        view.forceLayout()
        const start = view.originY
        const end = view.originY + view.contentHeight - view.height
        view.contentY = start + 40
        for (let i = 0; i < 10; ++i)
            MultiSelect.autoScrollView(view, 0, 28, 12)
        const top = view.contentY
        view.contentY = end - 40
        for (let i = 0; i < 10; ++i)
            MultiSelect.autoScrollView(view, view.height, 28, 12)
        return { start: start, end: end, top: top, bottom: view.contentY }
    }
}
)",
                                  probe_url());
    const QVariantMap r = run(probe);
    const auto real = [&r](const char* key) { return r.value(QLatin1String(key)).toReal(); };

    INFO("content from " << real("start") << " to " << real("end"));
    // A header 100 tall and 30 rows 20 tall, seen 200 at a time.
    REQUIRE(real("start") == -100);
    REQUIRE(real("end") == 400);
    CHECK(real("top") == real("start"));
    CHECK(real("bottom") == real("end"));
}
