import QtQuick
import QtQuick.Layouts
import SeventhSlide

// A table cell of words, padded (``leftInset`` at its start), or while
// ``open`` a field over them with its text where theirs was: Enter or
// clicking away keeps it (``committed``), Escape drops it (``canceled``). The
// table opens it, on a double click; one born open (a row for a new author,
// whose name is wanted first) takes the keyboard at once. ``escapeKeeps``
// makes Escape keep the text as Enter does, the song editor's rule for every
// field. ``dim`` fades the words (a Bible that is off); ``centered`` sets
// them in the middle of the cell (a row's place in an Order column). In a row
// of several cells that open, ``tabMoves`` makes Tab and Shift+Tab hand the
// text over with ``tabbed`` instead, for the table to open the next cell.
// In a selected TableRow its words are a step brighter (Style.selectedInk).
Item {
    id: cell
    property string text: ""
    property bool open: false
    property bool escapeKeeps: false
    property bool dim: false
    property bool bold: false
    property bool centered: false
    property bool tabMoves: false
    property color ink: Style.text
    property int leftInset: 10
    property int maxLength: 32767
    /// The TableRow it sits in is selected (and not live, whose blue has its
    /// own inks): the words take Style.selectedInk.
    readonly property bool rowSelected: {
        for (let p = cell.parent; p; p = p.parent) {
            if (p instanceof TableRow)
                return p.selected && !p.live
        }
        return false
    }
    signal committed(string text)
    signal canceled()
    /// Tab (``backward`` for Shift+Tab) in a ``tabMoves`` cell, with its text.
    signal tabbed(string text, bool backward)

    Layout.fillHeight: true

    // Fires for a cell born open too: its binding is written at creation.
    onOpenChanged: {
        if (!cell.open)
            return
        input.text = cell.text
        input.selectAll()
        input.forceActiveFocus()
    }

    Text {
        visible: !cell.open
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.leftMargin: cell.leftInset
        anchors.rightMargin: 10
        anchors.verticalCenter: parent.verticalCenter
        horizontalAlignment: cell.centered ? Text.AlignHCenter : Text.AlignLeft
        text: cell.text
        // A name may come from anywhere, a machine on the network included.
        textFormat: Text.PlainText
        color: cell.rowSelected ? Style.selectedInk(cell.ink) : cell.ink
        opacity: cell.dim ? Style.offOpacity : 1
        font.pixelSize: Style.fontBody
        font.weight: cell.bold ? Font.DemiBold : Font.Normal
        elide: Text.ElideRight
    }
    Rectangle {
        visible: cell.open
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.leftMargin: cell.leftInset - 6
        anchors.rightMargin: 4
        anchors.verticalCenter: parent.verticalCenter
        height: 24
        radius: Style.radiusSmall
        color: Style.fieldFaceFocus
        border.color: Style.focusEdge

        TextInput {
            id: input
            anchors.fill: parent
            anchors.leftMargin: 6
            anchors.rightMargin: 6
            verticalAlignment: TextInput.AlignVCenter
            clip: true
            color: Style.text
            font.pixelSize: Style.fontBody
            selectByMouse: true
            selectionColor: Style.accent
            maximumLength: cell.maxLength
            Keys.onReturnPressed: function (event) {
                event.accepted = true
                cell.committed(input.text)
            }
            Keys.onEnterPressed: function (event) {
                event.accepted = true
                cell.committed(input.text)
            }
            Keys.onTabPressed: function (event) {
                event.accepted = cell.tabMoves
                if (cell.tabMoves)
                    cell.tabbed(input.text, false)
            }
            Keys.onBacktabPressed: function (event) {
                event.accepted = cell.tabMoves
                if (cell.tabMoves)
                    cell.tabbed(input.text, true)
            }
            Keys.onEscapePressed: function (event) {
                event.accepted = true
                if (cell.escapeKeeps)
                    cell.committed(input.text)
                else
                    cell.canceled()
            }
            onActiveFocusChanged: {
                if (!input.activeFocus && cell.open)
                    cell.committed(input.text)
            }
        }
        // TextInput sets no cursor of its own. Over the input alone: a click
        // in the box's margins falls through to the row and closes the cell.
        MouseArea {
            anchors.fill: input
            acceptedButtons: Qt.NoButton
            cursorShape: Qt.IBeamCursor
        }
    }
}
