import QtQuick
import SeventhSlide
import "../../js/RowLabels.js" as RowLabels

// A choice in the slide editor: an OptionField, with ``label`` the quiet caption
// before it.
Row {
    id: drop
    property string label: ""
    property alias options: field.options
    property alias value: field.value
    property alias emptyText: field.emptyText
    property int fieldWidth: Style.fieldMediumW
    /// The caption's width: its own, or a wider one's on the group's other row,
    /// for the two fields to line up.
    property real captionWidth: drop.ownCaptionWidth
    readonly property alias ownCaptionWidth: caption.implicitWidth
    property alias icon: field.icon
    /// In the sidebar: the shorter control height.
    property bool compact: false
    /// On the tab row, not the ribbon: the app's control height.
    property bool bar: false
    /// What is chosen, to a screen reader: unless given, its caption or its
    /// sidebar row's label.
    property string accessibleName: drop.label.length ? drop.label : RowLabels.of(drop)
    signal picked(var value)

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
    OptionField {
        id: field
        width: drop.fieldWidth
        height: drop.height
        fontSize: drop.compact || drop.bar ? Style.fontBody : Style.ribbonFont
        // A value that is none of the options is shown as it is.
        emptyText: String(field.value ?? "")
        placeholder: false
        accessibleName: drop.accessibleName
        onPicked: value => drop.picked(value)
    }
}
