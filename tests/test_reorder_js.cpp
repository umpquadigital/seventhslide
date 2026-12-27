// Drag-to-reorder arithmetic (src/ui/js/Reorder.js): where a pointer drops a
// row, and where the row lands; and how far a drag scrolls its list
// (src/ui/js/MultiSelect.js). Run through a real QML engine the way the lists
// load it.

#include <catch2/catch_test_macros.hpp>

#include "js_probe.hpp"

using seventhslide::test::check_js;

TEST_CASE("Reorder.js: where a dropped row lands", "[ui][reorder]")
{
    check_js(R"(
QtObject {
    function run() {
        return [
            // 3 rows 20 tall, 4 apart: tops 0, 24, 48.
            ["pitchTop", Reorder.slotByPitch(3, 20, 4, 0), 0],
            ["pitchUpperHalf", Reorder.slotByPitch(3, 20, 4, 9), 0],
            ["pitchLowerHalf", Reorder.slotByPitch(3, 20, 4, 11), 1],
            ["pitchPastEnd", Reorder.slotByPitch(3, 20, 4, 500), 3],
            ["downOne", Reorder.landing(0, 2, 3), 1],
            ["upOne", Reorder.landing(2, 1, 3), 1],
            ["toEnd", Reorder.landing(0, 3, 3), 2],
            // Dropped where it is, or just below itself: it does not move.
            ["ownSlot", Reorder.landing(1, 1, 3), -1],
            ["slotBelowSelf", Reorder.landing(1, 2, 3), -1],
            ["pastEnd", Reorder.landing(0, 4, 3), -1],
            ["moved", Reorder.moved(["a", "b", "c"], 0, 2).join(","), "b,c,a"],
            // a b c d, b moved to 3: a c d b.
            ["followsRight", Reorder.indexAfterMove(1, 1, 3), 3],
            ["betweenRight", Reorder.indexAfterMove(2, 1, 3), 1],
            ["lastRight", Reorder.indexAfterMove(3, 1, 3), 2],
            ["beforeRight", Reorder.indexAfterMove(0, 1, 3), 0],
            // a b c d, d moved to 1: a d b c.
            ["followsLeft", Reorder.indexAfterMove(3, 3, 1), 1],
            ["betweenLeft", Reorder.indexAfterMove(1, 3, 1), 2],
            ["beforeLeft", Reorder.indexAfterMove(0, 3, 1), 0],
            // The row the arrows act on: the picked one, else the first.
            ["shownPicked", Reorder.shownIndex(["a", "b", "c"], "b"), 1],
            ["shownNonePicked", Reorder.shownIndex(["a", "b", "c"], ""), 0],
            ["shownGone", Reorder.shownIndex(["a", "b", "c"], "x"), 0],
            ["shownEmpty", Reorder.shownIndex([], ""), -1],
            ["stepUpFirst", Reorder.canStep(0, 3, -1), false],
            ["stepDownFirst", Reorder.canStep(0, 3, 1), true],
            ["stepDownLast", Reorder.canStep(2, 3, 1), false],
            ["stepNone", Reorder.canStep(-1, 0, 1), false]
        ]
    }
}
)");
}

TEST_CASE("Reorder.js: where a row is once a run of rows moved", "[ui][reorder]")
{
    check_js(R"(
QtObject {
    function run() {
        const places = (first, last, slot) => [0, 1, 2, 3, 4, 5].map(
            i => Reorder.indexAfterRowsMoved(i, first, last, slot)).join(",")
        return [
            // a b c d e f; b c to slot 5 (before f): a d e b c f.
            ["down", places(1, 2, 5), "0,3,4,1,2,5"],
            // a b c d e f; d e to slot 1 (before b): a d e b c f.
            ["up", places(3, 4, 1), "0,3,4,1,2,5"],
            ["none", Reorder.indexAfterRowsMoved(-1, 1, 2, 5), -1]
        ]
    }
}
)");
}

TEST_CASE("Reorder.js: rows moved together land as one block", "[ui][reorder]")
{
    check_js(R"(
QtObject {
    function run() {
        const moved = (moving, slot) => {
            const list = Reorder.movedBlock([1, 2, 3, 4, 5, 6], moving, slot)
            return list === null ? "null" : list.join(",")
        }
        return [
            // 2 and 4 to slot 5 (before 6): they keep their order.
            ["down", moved([4, 2], 5), "1,3,5,2,4,6"],
            // 3 and 5 to slot 1 (before 2).
            ["up", moved([3, 5], 1), "1,3,5,2,4,6"],
            // A slot inside the block leaves it where it was.
            ["insideBlock", moved([2, 3, 4], 3), "1,2,3,4,5,6"],
            // Slots past either end are held to the list.
            ["pastEnd", moved([1], 99), "2,3,4,5,6,1"],
            ["beforeStart", moved([6], -3), "6,1,2,3,4,5"],
            // Ids compare as numbers.
            ["asText", moved(["5"], 0), "5,1,2,3,4,6"],
            ["noneThere", moved([7, 8], 2), "null"]
        ]
    }
}
)");
}

TEST_CASE("Reorder.js: the slot under the pointer in a spaced list", "[ui][reorder]")
{
    check_js(R"(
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
        return [
            ["count", view.count, 4],
            ["upperHalf", Reorder.slotInView(view, 5), 0],
            ["lowerHalf", Reorder.slotInView(view, 15), 1],
            // The spacing between two rows drops between them, not after the last row.
            ["firstGap", Reorder.slotInView(view, 22), 1],
            ["secondGap", Reorder.slotInView(view, 46), 2],
            ["lastRow", Reorder.slotInView(view, 85), 4],
            ["justBelowLast", Reorder.slotInView(view, 94), 4],
            ["farBelow", Reorder.slotInView(view, 300), 4]
        ]
    }
}
)");
}

TEST_CASE("Reorder.js: the slot under the pointer in a horizontal list", "[ui][reorder]")
{
    check_js(R"(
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
        return [
            ["count", view.count, 3],
            ["before", Reorder.slotInView(view, -5), 0],
            ["firstHalf", Reorder.slotInView(view, 5), 0],
            ["secondHalf", Reorder.slotInView(view, 15), 1],
            ["firstGap", Reorder.slotInView(view, 22), 1],
            ["shortFirstHalf", Reorder.slotInView(view, 50), 1],
            ["shortSecondHalf", Reorder.slotInView(view, 60), 2],
            ["lastCard", Reorder.slotInView(view, 105), 3],
            ["farAfter", Reorder.slotInView(view, 300), 3]
        ]
    }
}
)");
}

TEST_CASE("Reorder.js: the slot of a pointer past the end of a list is at a row it shows", "[ui][reorder]")
{
    check_js(R"(
ListView {
    id: view
    width: 100
    height: 60
    // 30 rows 20 tall, 4 apart; ``last`` rows at the end take back the gap
    // after them, as those of a section folded away.
    spacing: 4
    property int last: 0
    model: 30
    delegate: Rectangle {
        required property int index
        width: ListView.view.width
        height: index >= 30 - view.last ? -view.spacing : 20
    }
    function run() {
        view.forceLayout()
        view.contentY = 96
        view.forceLayout()
        // Row 4 to the greater part of row 6 show.
        const checks = [
            ["top", Reorder.slotInView(view, 97), 4],
            ["above", Reorder.slotInView(view, 45), 4],
            ["foot", Reorder.slotInView(view, 155), 7],
            ["below", Reorder.slotInView(view, 215), 7]
        ]
        view.positionViewAtBeginning()
        checks.push(["beforeAll", Reorder.slotInView(view, -40), 0])
        view.last = 3
        view.positionViewAtEnd()
        view.forceLayout()
        checks.push(["pastAll", Reorder.slotInView(view, view.contentY + view.height + 50), 30])
        return checks
    }
}
)");
}

// A list scrolled far places its rows by their sizes as it learns them, so
// back at its start its first row may stand past 0 (the rundown's stood at
// 13). Above that row drops before it, whether the row is made or only the
// content's start (its origin) is known. A stand-in list puts the rows there:
// Qt's estimates do not on every platform.
TEST_CASE("Reorder.js: the slot above a first row that starts past 0", "[ui][reorder]")
{
    check_js(R"(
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
        return [
            ["above", Reorder.slotInView(made, 12), 0],
            ["lowerHalf", Reorder.slotInView(made, 28), 1],
            ["aboveUnmade", Reorder.slotInView(unmade, 12), 0],
            ["secondUnmade", Reorder.slotInView(unmade, 40), 1],
            // A header 30 tall above the rows: its foot still drops before
            // the first row.
            ["aboveHeader", Reorder.slotInView(list(true, -17), 12), 0]
        ]
    }
}
)");
}

// A drag's scroll stops at the ends of the list's content, which need not
// start at 0 (its origin): here a header above the rows starts it at -100.
TEST_CASE("MultiSelect.js: a drag's scroll stops at the ends of the content", "[ui][reorder]")
{
    check_js(R"(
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
        // A header 100 tall and 30 rows 20 tall, seen 200 at a time.
        return [
            ["start", start, -100],
            ["end", end, 400],
            ["top", top, start],
            ["bottom", view.contentY, end]
        ]
    }
}
)");
}
