import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SeventhSlide

// A list that fills a dark well (a WellPane, a ListWell's pane): its rows
// inset 6 and 3 apart, as the Libraries & Profiles wells' are, and its bar a
// gap in from the well's edge, as the Library's is. Give it a model and a
// delegate; a row is the list's width less its margins.
//
//   WellPane { WellList { id: list; model: rows; delegate: PickRow { width: list.width - list.leftMargin - list.rightMargin } } }
ListView {
    id: list

    Layout.fillWidth: true
    Layout.fillHeight: true
    Layout.rightMargin: Style.scrollGap
    topMargin: Style.wellPad
    bottomMargin: Style.wellPad
    leftMargin: Style.wellPad
    rightMargin: Style.scrollGutter(list)
    spacing: Style.listGap
    clip: true
    boundsBehavior: Flickable.StopAtBounds
    ScrollBar.vertical: AppScrollBar {}
}
