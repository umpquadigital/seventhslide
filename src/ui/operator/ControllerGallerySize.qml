pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import SeventhSlide

// The size of a gallery's slides or images, set by how many stand side by
// side: - and + step it, and the slider between them runs from many small
// ones to one across the well. Kept on this computer (ControllerLayout). A
// double-click on the slider goes back to as many as fit at their usual size.
Row {
    id: size
    required property SessionFacade session
    /// The gallery it sizes.
    required property ControllerGallery gallery
    /// Only the - and +, where there is no room for the slider.
    property bool compact: false
    signal interacted()

    readonly property int columns: size.gallery.columnCount
    /// The slider's left end.
    readonly property int most: size.gallery.mostColumns

    function ask(columns) {
        size.session.controllerLayout.galleryColumns = Math.max(1, Math.min(size.most, columns))
    }

    component StepEnd: Item {
        id: end
        property string sign: ""
        property string name: ""
        signal stepped()
        width: 22
        height: Style.btnCompactH
        opacity: end.enabled ? 1 : Style.offOpacity

        Accessible.role: Accessible.Button
        Accessible.name: end.name
        Accessible.onPressAction: if (end.enabled) end.stepped()

        BadgeText {
            anchors.centerIn: parent
            text: end.sign
            color: endArea.containsMouse ? Style.textBright : Style.textCaption
            font.pixelSize: Style.fontTitle
        }
        MouseArea {
            id: endArea
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onPressed: size.interacted()
            onClicked: end.stepped()
        }
    }

    StepEnd {
        objectName: "gallerySmaller"
        sign: "\u2212"
        name: qsTr("Smaller")
        enabled: size.columns < size.most
        onStepped: size.ask(size.columns + 1)
    }

    AppSlider {
        objectName: "gallerySizeSlider"
        visible: !size.compact
        width: 92
        height: Style.btnCompactH
        padding: 0
        // Fewer, so larger, to the right.
        from: size.most
        to: 1
        shown: size.columns
        stepSize: 1
        snapMode: Slider.SnapAlways
        // The arrow keys stay the slides'.
        focusPolicy: Qt.NoFocus
        Accessible.name: qsTr("Gallery size")

        onMoved: size.ask(Math.round(value))
        onPressedChanged: if (pressed) size.interacted()

        TapHandler {
            onDoubleTapped: size.session.controllerLayout.galleryColumns = 0
        }
    }

    StepEnd {
        objectName: "galleryLarger"
        sign: "+"
        name: qsTr("Larger")
        enabled: size.columns > 1
        onStepped: size.ask(size.columns - 1)
    }
}
