import QtQuick
import QtQuick.Layouts
import SeventhSlide

// A dark well: one outline and one dark face around its columns - the
// WellPanes declared inside, laid out left to right. One pane is a plain
// well; two or more split it, the way Libraries & Profiles and the song
// editor's Verses and verse editor share one well. The panes share its
// width; one with a width of its own has ``Layout.fillWidth: false`` beside
// it. Give ``ruleLeft`` to every pane after the first. A well fills the
// layout it stands in; in a Column give it a width and a height.
Rectangle {
    id: well
    default property alias panes: row.data
    /// The edge around the panes, each side.
    readonly property int edge: 1

    Layout.fillWidth: true
    Layout.fillHeight: true
    radius: Style.radiusLarge
    color: Style.wellBg
    border.color: Style.wellEdge
    clip: true

    RowLayout {
        id: row
        anchors.fill: parent
        anchors.margins: well.edge
        spacing: 0
    }
}
