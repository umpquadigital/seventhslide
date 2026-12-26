import QtQuick
import QtQuick.Layouts
import SeventhSlide

// One item in an AppMenu: an icon (a glyph name from Icons, or an
// ``iconSource`` URL), the label, and optionally a shortcut on the right.
// ``checkable`` items keep a slot for a check before the icon. In a menu that
// picks one, the checked row is filled too; one of several that can each be on
// (``several``) has its check alone. ``danger`` is red. A ``detail`` goes on a
// second line (a disabled item may say why there); the check and icon stay
// level with the label, not the pair. A ``hint`` shows as a tip while the
// pointer rests on the row, even a disabled one (why it is off). A row with a
// ``flyout`` ends in an arrow, and opens it while the pointer rests on the row.
Rectangle {
    id: entry
    property string icon: ""
    property string iconSource: ""
    property string label: ""
    property string shortcut: ""
    property string detail: ""
    property string hint: ""
    property bool checkable: false
    property bool checked: false
    /// One of several that can each be checked, not the one picked.
    property bool several: false
    property bool danger: false
    /// Lit as under the pointer: the row the keys are on, in a list a search
    /// field steps through. (A menu's own keys give their row the focus.)
    property bool current: false
    /// A submenu that opens beside the row; rows may share one.
    property MenuFlyout flyout: null
    readonly property bool hovered: area.containsMouse
    readonly property bool _lit: area.containsMouse || entry.current || ring.shown
                                 || (!!entry.flyout && entry.flyout.visible && entry.flyout.row === entry)
    /// The one picked, filled to say so.
    readonly property bool _chosen: entry.checkable && entry.checked && !entry.several
    signal triggered()

    onHoveredChanged: {
        if (entry.flyout)
            entry.flyout.follow(entry, entry.hovered)
    }

    Accessible.role: Accessible.MenuItem
    Accessible.name: entry.label
    Accessible.description: [entry.shortcut, entry.detail.length ? entry.detail : entry.hint]
                            .filter(text => text.length).join(", ")
    Accessible.checkable: entry.checkable
    Accessible.checked: entry.checked
    Accessible.focusable: !Modals.keysLive
    Accessible.onPressAction: {
        if (entry.enabled)
            entry.triggered()
    }
    Keys.forwardTo: [ring]

    FocusRing {
        id: ring
        ink: "transparent"
        onPressed: entry.triggered()
    }

    // Not ``area``, which hears nothing while the row is off.
    HoverHandler {
        id: over
        enabled: entry.hint.length > 0
    }
    HintTip {
        text: entry.hint
        shown: over.hovered
    }

    readonly property color _ink: !entry.enabled ? Style.textFaint
                                : entry.danger ? Style.textDanger
                                : (entry._lit || entry._chosen ? Style.textStrong : Style.textHover)
    readonly property color _glyphInk: !entry.enabled ? Style.textFaint
                                     : entry.danger ? Style.textDanger
                                     : (entry._lit || entry._chosen ? Style.textBright : Style.iconIdle)

    width: parent ? parent.width : implicitWidth
    implicitWidth: layout.implicitWidth + 2 * Style.menuInset
    implicitHeight: entry.detail.length ? layout.implicitHeight + 2 * entry._padY : 28
    readonly property int _padY: 7
    /// Down from the top of the text to centre a ``size`` glyph on the label line.
    function _onLabel(size) {
        return Math.max(0, Math.round((labelText.implicitHeight - size) / 2))
    }
    radius: Style.radiusSmall
    color: {
        const lit = entry._lit && entry.enabled
        if (entry._chosen)
            return lit ? Style.menuChosenHover : Style.menuChosen
        return lit ? Style.menuHover : "transparent"
    }

    RowLayout {
        id: layout
        anchors.fill: parent
        anchors.leftMargin: Style.menuInset
        anchors.rightMargin: Style.menuInset
        anchors.topMargin: entry.detail.length ? entry._padY : 0
        anchors.bottomMargin: entry.detail.length ? entry._padY : 0
        spacing: Style.menuGap

        Item {
            visible: entry.checkable
            Layout.preferredWidth: 14
            Layout.preferredHeight: 14
            Layout.alignment: entry.detail.length ? Qt.AlignTop : Qt.AlignVCenter
            Layout.topMargin: entry.detail.length ? entry._onLabel(14) : 0
            Image {
                anchors.fill: parent
                visible: entry.checked
                source: Icons.url("check", Style.textBright, 2.5)
                sourceSize: Qt.size(14, 14)
            }
        }
        Image {
            visible: entry.icon.length > 0 || entry.iconSource.length > 0
            // One size in every row, so labels line up down a menu that mixes
            // rows with a second line and rows without.
            Layout.preferredWidth: 14
            Layout.preferredHeight: 14
            Layout.alignment: entry.detail.length ? Qt.AlignTop : Qt.AlignVCenter
            Layout.topMargin: entry.detail.length ? entry._onLabel(14) : 0
            source: entry.iconSource.length ? entry.iconSource
                                           : (entry.icon.length ? Icons.url(entry.icon, entry._glyphInk, 2) : "")
            sourceSize: Qt.size(14, 14)
        }
        ColumnLayout {
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignVCenter
            spacing: 2
            Text {
                id: labelText
                Layout.fillWidth: true
                text: entry.label
                textFormat: Text.PlainText
                color: entry._ink
                font.pixelSize: Style.fontBody
                elide: Text.ElideRight
            }
            Text {
                visible: entry.detail.length > 0
                text: entry.detail
                color: entry.enabled ? Style.textCaption : Style.textWarning
                font.pixelSize: Style.fontSmall
            }
        }
        Text {
            visible: entry.shortcut.length > 0
            Layout.leftMargin: 8
            Layout.alignment: entry.detail.length ? Qt.AlignTop : Qt.AlignVCenter
            Layout.topMargin: entry.detail.length
                              ? Math.max(0, Math.round((labelText.implicitHeight - implicitHeight) / 2)) : 0
            text: entry.shortcut
            textFormat: Text.PlainText
            color: entry.enabled ? Style.textCaption : Style.textFaint
            font.pixelSize: Style.fontSmall
        }
        Image {
            id: arrow
            visible: !!entry.flyout
            Layout.preferredWidth: 10
            Layout.preferredHeight: 10
            Layout.leftMargin: 8
            Layout.alignment: Qt.AlignVCenter
            source: visible ? Icons.url("chevronRight", entry._glyphInk, 2.5) : ""
            sourceSize: Qt.size(10, 10)
        }
    }
    MouseArea {
        id: area
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: entry.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
        onClicked: function (mouse) {
            if (!entry.enabled)
                return
            // A press meant for the arrow must not trigger the row.
            if (entry.flyout && mouse.x >= layout.x + arrow.x - 6)
                entry.flyout.openBeside(entry, mouse.source !== Qt.MouseEventNotSynthesized)
            else
                entry.triggered()
        }
    }
}
