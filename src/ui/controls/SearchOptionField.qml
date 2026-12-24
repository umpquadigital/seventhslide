pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import SeventhSlide

// An OptionField for a long list (fonts, time zones): while its menu is open
// the field is typed in, and the menu lists the ``options``
// (``[{value, label}]``) that match. It opens with the choice's name selected,
// so typing replaces it, and closed it shows the choice again. The keys move
// through the list as it is typed in, and Return picks the one they are on.
// ``picked`` asks for another; the caller sets ``value``. A value that is none
// of the options shows as it is.
DropdownField {
    id: field

    property var options: []
    property var value
    /// What is typed here ("Search fonts"): shown while nothing is, and said to
    /// a screen reader.
    property string searchName: ""
    /// In the list's place when nothing matches.
    property string noMatchText: ""
    signal picked(var value)

    /// What was typed since the menu opened, and the options it leaves: none
    /// while it is closed, so a window's several fields make no rows until one
    /// opens.
    property string search: ""
    readonly property var matches: !menu.visible ? [] : field.options.filter(
                                       option => SearchText.matches(option.label, field.search))
    /// Where in ``matches`` the keys are; -1 for nowhere.
    property int cursor: -1
    /// The list shows up to this many, and scrolls through the rest. Odd, so the
    /// choice in the middle has whole rows round it.
    readonly property int _rowsShown: 11
    readonly property int _rowH: 28

    text: field.options.find(option => option.value === field.value)?.label ?? String(field.value ?? "")
    open: menu.visible
    typed: menu.visible
    color: field.typed ? Style.fieldFaceFocus : Style.fieldFace
    onClicked: {
        if (menu.visible) {
            menu.close()
            return
        }
        input.text = field.text
        menu.openAt()
        input.forceActiveFocus()
        // From its end, so a name longer than the field shows its start.
        input.select(input.length, 0)
    }
    // The keys start on a search's first match; without one, on the choice.
    onMatchesChanged: {
        field.cursor = field._searching() ? 0 : field.matches.findIndex(option => option.value === field.value)
        Qt.callLater(list.positionViewAtIndex, Math.max(0, field.cursor), ListView.Center)
    }
    function _searching() { return field.search.trim().length > 0 }
    function _go(to) {
        field.cursor = Math.max(0, Math.min(to, field.matches.length - 1))
        list.positionViewAtIndex(field.cursor, ListView.Contain)
    }
    function _pick(option) {
        menu.close()
        field.picked(option.value)
    }
    /// Return: with nothing searched for or moved to, it only closes the menu.
    function _submit() {
        const option = field.matches[field.cursor]
        if (!field._searching() && (!option || option.value === field.value))
            menu.close()
        else if (option)
            field._pick(option)
    }

    Item {
        id: typing
        visible: field.typed
        anchors.fill: parent
        anchors.leftMargin: 9
        anchors.rightMargin: 27
        /// Return went down here. It picks as it is let go (FocusRing): held,
        /// it would go on into the text that gets the keys back.
        property bool held: false
        // What the input does not take. Home and End are the caret's where
        // the platform says so. The rest stops here, as in any menu: Tab, and
        // the window's own keys.
        Keys.onPressed: function (event) {
            event.accepted = true
            switch (event.key) {
            case Qt.Key_Up: field._go(field.cursor - 1); break
            case Qt.Key_Down: field._go(field.cursor + 1); break
            case Qt.Key_PageUp: field._go(field.cursor - field._rowsShown); break
            case Qt.Key_PageDown: field._go(field.cursor + field._rowsShown); break
            case Qt.Key_Home: field._go(0); break
            case Qt.Key_End: field._go(field.matches.length - 1); break
            case Qt.Key_Return:
            case Qt.Key_Enter: typing.held = typing.held || !event.isAutoRepeat; break
            case Qt.Key_Escape: menu.close(); break
            }
        }
        Keys.onReleased: function (event) {
            if (!typing.held || event.isAutoRepeat
                    || (event.key !== Qt.Key_Return && event.key !== Qt.Key_Enter))
                return
            event.accepted = true
            typing.held = false
            field._submit()
        }
        TextInput {
            id: input
            anchors.fill: parent
            verticalAlignment: TextInput.AlignVCenter
            color: Style.text
            font.pixelSize: field.fontSize
            selectionColor: Style.accent
            selectByMouse: true
            clip: true
            Accessible.name: field.searchName
            onTextEdited: field.search = input.text
        }
        Text {
            anchors.fill: parent
            verticalAlignment: Text.AlignVCenter
            visible: !input.length && !input.preeditText.length
            text: field.searchName
            color: Style.fieldPlaceholder
            font.pixelSize: field.fontSize
            elide: Text.ElideRight
        }
        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.NoButton
            cursorShape: Qt.IBeamCursor
        }
    }
    Image {
        visible: field.typed
        anchors.right: parent.right
        anchors.rightMargin: 9
        anchors.verticalCenter: parent.verticalCenter
        width: 12
        height: 12
        source: Icons.url("search", Style.fieldPlaceholder, 2)
        sourceSize: Qt.size(12, 12)
    }

    AppMenu {
        id: menu
        anchorItem: field
        typedIn: typing
        minWidth: Math.max(field.width, 200)
        keepAnchorClear: true
        itemsTallest: Math.max(1, Math.min(field.options.length, field._rowsShown)) * field._rowH
        onClosed: {
            field.search = ""
            typing.held = false
            // A dialog gives its focus back to what had it last in it: not this.
            input.focus = false
        }

        // As tall as what the search leaves.
        ListView {
            id: list
            // Room for the longest name, searched or not, so it keeps its width.
            implicitWidth: longest.implicitWidth + Style.scrollSize + Style.scrollGap
            width: parent ? parent.width : 0
            height: field._rowH * Math.max(1, Math.min(field.matches.length, field._rowsShown,
                                                       Math.floor(menu.itemsRoom / field._rowH)))
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            model: field.matches
            ScrollBar.vertical: AppScrollBar { stickyGutter: false }

            delegate: MenuItemRow {
                required property var modelData
                required property int index
                width: list.width - Style.scrollGutter(list)
                current: index === field.cursor
                checkable: true
                checked: modelData.value === field.value
                label: modelData.label
                onTriggered: field._pick(modelData)
            }

            MenuItemRow {
                id: longest
                visible: false
                checkable: true
                label: field.options.reduce((most, option) => option.label.length > most.length ? option.label : most, "")
            }
            MenuItemRow {
                visible: field.matches.length === 0
                enabled: false
                label: field.noMatchText
            }
        }
    }
}
