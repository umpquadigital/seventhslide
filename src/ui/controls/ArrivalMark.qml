import QtQuick
import SeventhSlide

// What sync knows of a library file that is not here yet
// (``MediaController::arrival``): a ring that fills as it downloads, empty
// while it waits, red when no computer connected has it, and the words beside
// it. Nothing while the file is here.
Row {
    id: mark

    /// ``session.media.arrival(...)``: ``{state, progress, text}``, or empty.
    property var arrival: ({})
    /// Widest the mark may be: the words are cut short to fit.
    property real maxWidth: 1e6

    readonly property bool missing: mark.arrival.state === "missing"

    visible: !!mark.arrival.state
    spacing: 4

    ProgressRing {
        id: ring
        anchors.verticalCenter: parent.verticalCenter
        value: mark.arrival.progress ?? 0
        track: mark.missing ? Style.textDanger : Style.controlEdge
    }
    Text {
        anchors.verticalCenter: parent.verticalCenter
        width: Math.min(implicitWidth, Math.max(0, mark.maxWidth - ring.width - mark.spacing))
        text: mark.arrival.text ?? ""
        // It may hold another computer's name.
        textFormat: Text.PlainText
        color: mark.missing ? Style.textDanger : Style.textMuted
        font.pixelSize: Style.fontCaption
        elide: Text.ElideRight
    }
}
