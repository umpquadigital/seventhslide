// Where chord labels go over their words (src/ui/js/ChordLabels.js), as the
// song verse editor, the slide stage and the sorter place them. Run through a
// real QML engine the way the views load it.

#include <catch2/catch_test_macros.hpp>

#include "js_probe.hpp"

using seventhslide::test::check_js;

TEST_CASE("ChordLabels.js: a label moves along only where it would run into the one before",
          "[ui][chords]")
{
    check_js(R"(
QtObject {
    function run() {
        const places = (marks, gap) => ChordLabels.place(marks, gap).join(",")
        return [
            ["none", ChordLabels.place([], 4).length, 0],
            // Far enough apart: each over its own character.
            ["apart", places([{ x: 0, y: 0, width: 10 }, { x: 30, y: 0, width: 10 }], 4), "0,30"],
            // A wide label pushes the next one a gap past its end, and that
            // one the next.
            ["crowded", places([{ x: 0, y: 0, width: 20 }, { x: 5, y: 0, width: 20 },
                                { x: 30, y: 0, width: 5 }], 4), "0,24,48"],
            // A label that starts a line is over its character, however far
            // the line above ran.
            ["newLine", places([{ x: 0, y: 0, width: 80 }, { x: 10, y: 20, width: 5 }], 4), "0,10"],
            // Within 1.5 is the same line.
            ["sameLine", places([{ x: 0, y: 10, width: 20 }, { x: 5, y: 11.4, width: 5 }], 5), "0,25"],
            ["nextLine", places([{ x: 0, y: 10, width: 20 }, { x: 5, y: 11.5, width: 5 }], 5), "0,5"]
        ]
    }
}
)");
}
