pragma ComponentBehavior: Bound
import QtQuick
import SeventhSlide
import "../../js/RowLabels.js" as RowLabels

// A choice on the ribbon: the app's dropdown field over its menu. ``options``
// are [{value, label}]; ``value`` is the current one; ``picked(value)`` asks
// for a change. ``label`` is the quiet caption before the field.
Row {
    id: drop
    property string label: ""
    property var options: []
    property var value
    property int fieldWidth: Style.fieldMediumW
    /// The caption's width: its own, or a wider one's on the group's other row,
    /// for the two fields to line up.
    property real captionWidth: drop.ownCaptionWidth
    readonly property alias ownCaptionWidth: caption.implicitWidth
    /// A glyph before the text; none when empty.
    property string icon: ""
    /// In the sidebar: the shorter control height.
    property bool compact: false
    /// On the tab row, not the ribbon: the app's control height.
    property bool bar: false
    /// What is chosen, to a screen reader: unless given, its caption or its
    /// sidebar row's label.
    property string accessibleName: drop.label.length ? drop.label : RowLabels.of(drop)
    signal picked(var value)

    readonly property string currentLabel: {
        for (const o of drop.options) {
            if (o.value === drop.value)
                return String(o.label)
        }
        return drop.value === undefined || drop.value === null ? "" : String(drop.value)
    }

    spacing: 6
    height: drop.compact ? Style.btnCompactH : drop.bar ? Style.controlH : Style.ribbonH
    opacity: enabled ? 1 : Style.offOpacity

    Text {
        id: caption
        width: drop.captionWidth
        visible: drop.label.length > 0
        anchors.verticalCenter: parent.verticalCenter
        text: drop.label
        color: Style.textCaption
        font.pixelSize: drop.compact ? Style.fontSmall : Style.ribbonCaption
    }
    DropdownField {
        id: fieldItem
        width: drop.fieldWidth
        height: drop.height
        text: drop.currentLabel
        icon: drop.icon
        fontSize: drop.compact || drop.bar ? Style.fontBody : Style.ribbonFont
        open: menu.visible
        accessibleName: drop.accessibleName
        enabled: drop.enabled
        onClicked: menu.toggle()
    }
    AppMenu {
        id: menu
        anchorItem: fieldItem
        minWidth: fieldItem.width
        Repeater {
            // Built when it opens: an editor has many of these.
            model: menu.visible ? drop.options : []
            delegate: MenuItemRow {
                required property var modelData
                label: String(modelData.label)
                checkable: true
                checked: modelData.value === drop.value
                onTriggered: {
                    menu.close()
                    drop.picked(modelData.value)
                }
            }
        }
    }
}
