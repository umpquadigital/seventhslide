pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide

// A picture in a well of the Controller (an image, a video, a web page or a
// live source: the one item declared in it), fitted by its shape and rimmed.
Item {
    id: frame
    /// The picture. Its implicit size is its natural one, and it fills its
    /// parent, which is the fitted rect.
    default property alias content: fitBox.data
    readonly property Item picture: fitBox.children[0] ?? null
    /// The picture when it is a web page; null for the others.
    readonly property LiveWebItem web: frame.picture as LiveWebItem
    /// Accent rim thickness; the ring is drawn just *outside* the pixels so
    /// it encompasses the frame without covering its edge rows.
    readonly property int rimWidth: 2
    property color rimColor: Style.accent
    /// The web page has been clicked into: it has the pointer and keys
    /// until Shift+Escape.
    readonly property bool webInteracting: frame.web !== null && frame.web.interacting

    // Natural size of the picture shown. Independent of our own
    // geometry, so the fit box below cannot feed back into it.
    readonly property real naturalW: frame.picture ? frame.picture.implicitWidth : 0
    readonly property real naturalH: frame.picture ? frame.picture.implicitHeight : 0
    readonly property real fitScale: (naturalW > 0 && naturalH > 0
                                      && width > 0 && height > 0)
                                     ? Math.min(width / naturalW, height / naturalH)
                                     : 0
    readonly property int fitW: Math.max(0, Math.round(naturalW * fitScale))
    readonly property int fitH: Math.max(0, Math.round(naturalH * fitScale))

    // The fit box is snapped to whole pixels here instead of read from
    // Image.paintedWidth, whose integer centring drifts the accent rim a pixel
    // off the picture.
    Item {
        id: fitBox
        x: Math.round((frame.width - frame.fitW) / 2)
        y: Math.round((frame.height - frame.fitH) / 2)
        width: frame.fitW
        height: frame.fitH

        HoverHandler {
            id: webHover
            // Off while hidden: a page that comes back has no hover left
            // from before.
            enabled: frame.visible && frame.web !== null
        }
    }

    Rectangle {
        anchors.fill: fitBox
        anchors.margins: -frame.rimWidth
        visible: frame.fitW > 1 && frame.fitH > 1
        color: "transparent"
        border.width: frame.rimWidth
        border.color: frame.webInteracting ? Style.focusEdge : frame.rimColor
        radius: Style.radiusSmall
        z: 2
    }

    // A key named in the web page's tab.
    component KeyCap: Rectangle {
        property alias label: keyText.text
        implicitWidth: keyText.implicitWidth + 8
        implicitHeight: keyText.implicitHeight + 3
        radius: Style.radiusSmall
        color: Style.keyCap
        border.color: Style.keyCapEdge
        Text {
            id: keyText
            anchors.centerIn: parent
            color: Style.textBright
            font.pixelSize: Style.fontCaption
        }
    }

    // A tab hung from the rim's top edge: how to take the live web page while
    // the pointer is over it, and, in the rim's blue while it is taken, how to
    // give it back. It takes no input of its own.
    Rectangle {
        objectName: "webPageTab"
        anchors.horizontalCenter: fitBox.horizontalCenter
        anchors.top: fitBox.top
        width: webTabRow.implicitWidth + 2 * Style.pad
        height: 22
        radius: Style.radius
        color: frame.webInteracting ? Style.focusEdge : Style.edgeIdle
        visible: frame.web !== null && fitBox.width > width + 16
                 && (frame.webInteracting || webHover.hovered)
        z: 3

        // Square where it meets the rim; only its foot is rounded.
        Rectangle {
            anchors.top: parent.top
            width: parent.width
            height: parent.radius
            color: parent.color
        }
        Row {
            id: webTabRow
            anchors.centerIn: parent
            spacing: 4
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: frame.webInteracting ? qsTr("Using the page ·") : qsTr("Click to use the page")
                color: Style.textStrong
                font.pixelSize: Style.fontSmall
            }
            KeyCap {
                anchors.verticalCenter: parent.verticalCenter
                visible: frame.webInteracting
                label: qsTr("Shift")
            }
            KeyCap {
                anchors.verticalCenter: parent.verticalCenter
                visible: frame.webInteracting
                label: qsTr("Esc")
            }
        }
    }
}
