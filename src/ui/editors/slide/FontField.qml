import QtQuick
import SeventhSlide

// One of the library's font families, by name.
SearchOptionField {
    id: fontField
    required property SessionFacade session
    /// The first choice, whose value is "": no font of its own. None when empty.
    property string noneLabel: ""
    /// In the sidebar: the shorter control height.
    property bool compact: false

    implicitHeight: fontField.compact ? Style.btnCompactH : Style.ribbonH
    accessibleName: qsTr("Font")
    searchName: qsTr("Search fonts")
    noMatchText: qsTr("No fonts match")
    options: (fontField.noneLabel.length ? [{ value: "", label: fontField.noneLabel }] : []).concat(
                 (fontField.session ? fontField.session.fonts.families : []).map(name => ({ value: name, label: name })))
}
