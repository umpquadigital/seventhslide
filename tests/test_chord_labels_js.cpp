// Where chord labels go over their words (src/ui/js/ChordLabels.js), as the
// song verse editor, the slide stage and the sorter place them. Run through a
// real QML engine the way the views load it.

#include <catch2/catch_test_macros.hpp>

#include "js_probe.hpp"

#include <QString>
#include <QVariant>
#include <QVariantMap>

using seventhslide::test::run_js;

TEST_CASE("ChordLabels.js: a label moves along only where it would run into the one before",
          "[ui][chords]")
{
    const QVariantMap r = run_js(R"(
QtObject {
    function run() {
        return {
            none: ChordLabels.place([], 4).join(","),
            // Far enough apart: each over its own character.
            apart: ChordLabels.place([{ x: 0, y: 0, width: 10 }, { x: 30, y: 0, width: 10 }], 4)
                .join(","),
            // A wide label pushes the next one a gap past its end, and that
            // one the next.
            crowded: ChordLabels.place([{ x: 0, y: 0, width: 20 }, { x: 5, y: 0, width: 20 },
                                        { x: 30, y: 0, width: 5 }], 4).join(","),
            // A label that starts a line is over its character, however far
            // the line above ran.
            newLine: ChordLabels.place([{ x: 0, y: 0, width: 80 }, { x: 10, y: 20, width: 5 }], 4)
                .join(","),
            // Within 1.5 is the same line.
            sameLine: ChordLabels.place([{ x: 0, y: 10, width: 20 }, { x: 5, y: 11.4, width: 5 }], 5)
                .join(","),
            nextLine: ChordLabels.place([{ x: 0, y: 10, width: 20 }, { x: 5, y: 11.5, width: 5 }], 5)
                .join(",")
        }
    }
}
)");
    const auto text = [&r](const char* key) { return r.value(QLatin1String(key)).toString(); };

    CHECK(text("none").isEmpty());
    CHECK(text("apart") == QStringLiteral("0,30"));
    CHECK(text("crowded") == QStringLiteral("0,24,48"));
    CHECK(text("newLine") == QStringLiteral("0,10"));
    CHECK(text("sameLine") == QStringLiteral("0,25"));
    CHECK(text("nextLine") == QStringLiteral("0,5"));
}
