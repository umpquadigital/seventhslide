pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide

// Short GroupRows (a name and its switch) two across, in two GroupLists with a
// gap between them. ``model`` is read across, then down; one row alone has the
// whole width.
//
//   GroupPairs { width: ...; model: items; delegate: IconToggleRow { ... } }
Row {
    id: pairs

    property var model: []
    property Component delegate
    readonly property int columns: Math.min(pairs.model.length, 2)
    readonly property int firstWidth: pairs.columns < 2 ? pairs.width
                                    : Math.floor((pairs.width - pairs.spacing) / 2)

    spacing: Style.groupPairGap

    Repeater {
        model: pairs.columns
        delegate: GroupList {
            id: list
            required property int index
            width: list.index === 0 ? pairs.firstWidth
                                    : pairs.width - pairs.firstWidth - pairs.spacing
            Repeater {
                model: pairs.model.filter((_, i) => i % 2 === list.index)
                delegate: pairs.delegate
            }
        }
    }
}
