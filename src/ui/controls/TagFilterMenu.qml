pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import SeventhSlide

// The tag menu a SearchFilterField's tag button opens, the same on every
// page that narrows by tag: a search over the tags; the tags picked as
// chips, each with an × to drop it; and the rest the search leaves, each with its count, in a list that scrolls past
// ``rowsShown``. A tag picked leaves the list for the chips, the menu staying
// open to pick another; the keys step through the list from the search, and
// Enter picks the one they are on; Backspace in the empty search drops the
// last one picked.
//
// The page owns what is picked: ``tags`` is every tag in use ({name, count}),
// ``picked`` the names narrowed to; ``toggled(name)`` asks it to change. Rows declared inside a TagFilterMenu follow the tags.
AppMenu {
    id: menu

    /// Every tag in use, each with how many carry it ({name, count}).
    property var tags: []
    /// The names of the tags narrowed to.
    property var picked: []
    /// Under "No tags yet": where a tag is given.
    property string emptyDetail: ""
    /// Tag ``name`` is asked to be narrowed to too, or no longer.
    signal toggled(string name)

    /// What the tag button shows: the tag picked, "N tags" for several, or
    /// nothing for none (SearchFilterField's ``filterLabel``).
    readonly property string summary: menu.picked.length === 1
                                      ? String(menu.picked[0])
                                      : (menu.picked.length > 1
                                         ? qsTr("%n tag(s)", "", menu.picked.length) : "")

    /// The search: the tags listed are those with these words.
    property string search: ""
    /// The tag the keys are on in the list (Up, Down; Enter picks it), or
    /// -1. A search puts it on the first match.
    property int cursor: -1
    /// The list shows this many tags, and scrolls through the rest.
    readonly property int rowsShown: 6
    /// The chips of the tags picked take up to this, then scroll.
    readonly property int chipsH: 44
    /// The caret is in the menu's search.
    readonly property bool searchFocused: searchField.inputFocused

    /// The list: the tags in use not picked (those are the chips) that the
    /// search leaves ({name, count}).
    readonly property var listed: menu.tags.filter(function (t) {
        return !menu.isPicked(t.name) && SearchText.matches(String(t.name), menu.search)
    })

    keepAnchorClear: true
    minWidth: 240
    onSearchChanged: menu.cursor = menu.search.trim().length ? 0 : -1
    // A pick shortens the list: the keys stay on the row in its place.
    onListedChanged: {
        if (menu.cursor >= menu.listed.length)
            menu.cursor = menu.listed.length - 1
    }
    onClosed: {
        menu.search = ""
        menu.cursor = -1
    }

    /// Tag ``name`` is picked (any case).
    function isPicked(name) {
        const lower = String(name).toLowerCase()
        return menu.picked.some(function (t) { return String(t).toLowerCase() === lower })
    }

    /// Open, the caret in the search; or closed, when open.
    function toggle() {
        if (menu.visible) {
            menu.close()
            return
        }
        menu.cursor = -1
        menu.openAt()
        searchField.focusInput()
    }

    /// The keys move ``by`` down the list (up, negative).
    function step(by) {
        const n = menu.listed.length
        if (n === 0)
            return
        menu.cursor = menu.cursor < 0 ? (by > 0 ? 0 : n - 1)
                                      : Math.max(0, Math.min(n - 1, menu.cursor + by))
        list.positionViewAtIndex(menu.cursor, ListView.Contain)
    }

    /// Enter in the search: the tag the keys are on is picked, and the
    /// search cleared for the next.
    function pickAtCursor() {
        const tag = menu.listed[menu.cursor]
        if (!tag)
            return
        menu.toggled(String(tag.name))
        menu.search = ""
    }

    // As wide as the longest tag asks (to a limit): the list's rows are
    // made only as they scroll into sight, so cannot say.
    FontMetrics {
        id: tagFont
        font.pixelSize: Style.fontBody
    }
    readonly property real _tagsWidth: {
        let w = 0
        for (const t of menu.tags)
            w = Math.max(w, tagFont.advanceWidth(String(t.name)))
        // Check, icon and count around the name, and the bar's gutter.
        return Math.min(420, w + 110)
    }

    Item {
        visible: menu.tags.length > 0
        width: parent ? parent.width : 0
        height: 34
        SearchField {
            id: searchField
            objectName: "tagMenuSearch"
            anchors.fill: parent
            anchors.margins: 4
            placeholder: qsTr("Search tags")
            placeholderStays: true
            // Escape closes the menu.
            escapeClearsFocus: false
            text: menu.search
            stepsKeys: true
            onEdited: function (value) { menu.search = value }
            onStepped: function (by) { menu.step(by) }
            onSubmitted: menu.pickAtCursor()
            // As in a TagField: the last tag picked is let go.
            onErasedPast: {
                if (menu.picked.length > 0)
                    menu.toggled(menu.picked[menu.picked.length - 1])
            }
        }
    }
    // The tags picked, under the search. They wrap onto a second line as
    // more are picked, and past ``chipsH`` scroll.
    Item {
        visible: menu.picked.length > 0
        width: parent ? parent.width : 0
        height: Math.min(chips.implicitHeight, menu.chipsH) + 4

        Flickable {
            id: chipsView
            anchors.fill: parent
            anchors.bottomMargin: 4
            anchors.leftMargin: 4
            anchors.rightMargin: 4
            contentWidth: width
            contentHeight: chips.implicitHeight
            clip: true
            interactive: contentHeight > height
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: AppScrollBar {}

            Flow {
                id: chips
                objectName: "tagMenuChips"
                width: chipsView.width - Style.scrollGutter(chipsView)
                spacing: 4

                Repeater {
                    model: menu.picked
                    delegate: TagChip {
                        required property string modelData
                        text: modelData
                        onRemoveClicked: menu.toggled(modelData)
                    }
                }
            }
        }
    }
    MenuRule { visible: menu.picked.length > 0 && menu.listed.length > 0 }
    Item {
        visible: menu.listed.length > 0
        width: parent ? parent.width : 0
        implicitWidth: menu._tagsWidth
        height: Math.min(menu.listed.length, menu.rowsShown) * 28

        ListView {
            id: list
            objectName: "tagMenuList"
            anchors.fill: parent
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            model: menu.listed
            ScrollBar.vertical: AppScrollBar {}

            delegate: MenuItemRow {
                required property var modelData
                required property int index
                width: list.width - Style.scrollGutter(list)
                current: index === menu.cursor
                icon: "tag"
                label: modelData.name
                shortcut: String(modelData.count)
                onTriggered: menu.toggled(String(modelData.name))
            }
        }
    }
    MenuItemRow {
        visible: menu.tags.length > 0 && menu.listed.length === 0
        enabled: false
        label: menu.search.trim().length ? qsTr("No tags match")
                                         : qsTr("Every tag is picked")
    }
    MenuItemRow {
        visible: menu.tags.length === 0
        enabled: false
        label: qsTr("No tags yet")
        detail: menu.emptyDetail
    }
}
