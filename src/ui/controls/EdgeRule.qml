import QtQuick
import SeventhSlide

// A line one pixel high along its parent's foot, or its top with ``atTop``.
Rectangle {
    id: rule
    property bool atTop: false

    anchors.left: parent.left
    anchors.right: parent.right
    anchors.top: rule.atTop ? parent.top : undefined
    anchors.bottom: rule.atTop ? undefined : parent.bottom
    height: 1
    color: Style.groupRule
}
