import QtQuick
import SeventhSlide

// One of an output's theme choices in a theme map: a tile with the theme's
// thumbnail (an empty frame for Inherit, or faded, the theme it inherits when
// the map knows it), what it is (Text, Background, Theme) and its name;
// clicking opens the picker. Shared by the song editor's and the service
// settings' theme maps, which each hand it their ThemeMapEditor and one of
// its slots. Two sit side by side.
PickTile {
    id: slot
    required property ThemeMapEditor map
    /// One of ``map.slotGroups``' slots: {category, field, kind, label}.
    required property var pick
    property string outputId: ""
    property string outputName: ""
    readonly property string kind: String(slot.pick.kind || "")
    readonly property string selectedId: slot.map.themeId(slot.outputId, slot.pick.category,
                                                          slot.pick.field)
    /// The map's inherit choice the slot holds, or null for a theme of its own.
    readonly property var inheritChoice: slot.map.inheritChoice(slot.selectedId)
    readonly property bool isInherit: slot.inheritChoice !== null
    /// The theme the slot shows: its own, or the one it inherits ("" for none known).
    readonly property string shownId: slot.isInherit
                                      ? slot.map.inheritedId(slot.outputId, slot.outputName,
                                                             slot.pick.category, slot.pick.field,
                                                             slot.selectedId)
                                      : slot.selectedId
    /// Its row in the library, by its id: a theme named "Unknown" is known.
    /// Null for one deleted since, or none.
    readonly property var theme: slot.map.themeRow(slot.outputName, slot.kind, slot.shownId)
    readonly property bool isUnknown: slot.shownId.length > 0 && !slot.theme
    readonly property string displayName: slot.theme ? String(slot.theme.name || slot.shownId)
                                                     : qsTr("Unknown")
    readonly property string thumbUrl: slot.map.thumbUrl(slot.outputName, slot.kind,
                                                         slot.shownId)
    /// The inherit choice's name ("Previous"), or "" for a theme of its own.
    readonly property string choiceName: slot.isInherit
                                         ? String(slot.inheritChoice.slotName || "") : ""
    /// Whether it takes the output's own theme: the thumbnail shows it, and
    /// the words stay the choice's ("Output Default").
    readonly property bool isOutputDefault: slot.isInherit && !!slot.inheritChoice.outputDefault
    /// The first line: what the slot is, and for an inherited theme named
    /// below, where it comes from ("Text · Previous"), so the name has the
    /// line to itself.
    readonly property string labelText: {
        const label = String(slot.pick.label || "")
        if (!slot.isInherit || slot.isOutputDefault || !slot.shownId.length)
            return label
        return label.length ? qsTr("%1 · %2").arg(label).arg(slot.choiceName) : slot.choiceName
    }
    /// The second line: the theme's name, or the inherit choice's when the
    /// theme is not known or is the output's own.
    readonly property string nameText: slot.isInherit && (slot.isOutputDefault || !slot.shownId.length)
                                       ? slot.choiceName : slot.displayName

    implicitWidth: 200
    label: slot.labelText
    name: slot.nameText
    nameInk: slot.isInherit ? Style.textSoft : Style.textBright
    onClicked: slot.map.openPicker(slot.outputId, slot.outputName, slot.pick)

    Image {
        anchors.fill: parent
        anchors.margins: 1
        visible: slot.shownId.length > 0 && !slot.isUnknown
        // An inherited theme is not the slot's own.
        opacity: slot.isInherit ? Style.inheritedOpacity : 1
        fillMode: Image.PreserveAspectCrop
        asynchronous: true
        sourceSize: Qt.size(slot.thumbW * 2, slot.thumbH * 2)
        source: slot.thumbUrl
    }
    Text {
        anchors.centerIn: parent
        visible: slot.isUnknown
        text: "?"
        color: Style.textCaption
        font.pixelSize: Style.fontBody
    }
}
