pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import SeventhSlide

// A time zone, picked from ``zones`` (IANA names: "Europe/London"): a
// dropdown whose menu has a search over them and a list of those it leaves,
// which scrolls. The keys step through the list from the search, and Enter
// picks the one they are on. ``picked`` asks for another; the caller sets
// ``value``.
DropdownField {
    id: field

    property var zones: []
    property string value: ""
    signal picked(string value)

    /// The menu's search, and the zones it leaves.
    property string search: ""
    property int cursor: -1
    readonly property var matches: field.zones.filter(function (z) {
        return SearchText.matches(String(z).replace(/_/g, " "), field.search)
    })
    /// The list shows this many, and scrolls through the rest.
    readonly property int rowsShown: 10

    implicitWidth: Style.fieldLongW
    text: field.value.replace(/_/g, " ")
    placeholder: field.value.length === 0
    open: menu.visible
    onClicked: {
        if (menu.visible) {
            menu.close()
            return
        }
        field.search = ""
        field.cursor = Math.max(0, field.zones.indexOf(field.value))
        menu.openAt()
        searchField.focusInput()
        Qt.callLater(list.positionViewAtIndex, field.cursor, ListView.Center)
    }
    // A search starts the list from its top, the keys on its first zone.
    onSearchChanged: {
        field.cursor = field.search.trim().length ? 0 : -1
        if (menu.visible)
            Qt.callLater(list.positionViewAtBeginning)
    }

    function step(by) {
        const n = field.matches.length
        if (n === 0)
            return
        field.cursor = field.cursor < 0 ? (by > 0 ? 0 : n - 1)
                                        : Math.max(0, Math.min(n - 1, field.cursor + by))
        list.positionViewAtIndex(field.cursor, ListView.Contain)
    }
    function pick(zone) {
        if (!zone)
            return
        menu.close()
        field.picked(zone)
    }

    AppMenu {
        id: menu
        objectName: "timeZoneMenu"
        anchorItem: field
        minWidth: Math.max(field.width, 280)
        onClosed: field.search = ""

        Item {
            width: parent ? parent.width : 0
            height: 34
            DialogField {
                id: searchField
                objectName: "timeZoneSearch"
                anchors.fill: parent
                anchors.margins: 4
                anchors.leftMargin: 6
                anchors.rightMargin: 6
                placeholder: qsTr("Search time zones")
                text: field.search
                stepsKeys: true
                onEdited: function (v) { field.search = v }
                onStepped: function (by) { field.step(by) }
                onSubmitted: field.pick(field.matches[field.cursor])
            }
        }
        Item {
            visible: field.matches.length > 0
            width: parent ? parent.width : 0
            height: Math.min(field.matches.length, field.rowsShown) * 28

            ListView {
                id: list
                objectName: "timeZoneList"
                anchors.fill: parent
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                model: field.matches
                ScrollBar.vertical: AppScrollBar {}

                delegate: MenuItemRow {
                    required property string modelData
                    required property int index
                    width: list.width - Style.scrollGutter(list)
                    current: index === field.cursor
                    checkable: true
                    checked: modelData === field.value
                    label: modelData.replace(/_/g, " ")
                    onTriggered: field.pick(modelData)
                }
            }
        }
        MenuItemRow {
            visible: field.matches.length === 0
            enabled: false
            label: qsTr("No time zones match")
        }
    }
}
