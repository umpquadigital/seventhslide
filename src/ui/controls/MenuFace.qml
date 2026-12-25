import QtQuick
import SeventhSlide

// The face of a menu and of its submenus (AppMenu, MenuFlyout): dark, outlined
// and rounded, over a shadow that sets it apart from the panels it opens on.
Rectangle {
    id: face
    radius: Style.radiusLarge
    color: Style.menuBg
    border.color: Style.menuEdge

    SoftShadow {
        anchors.fill: parent
        z: -1
        radius: face.radius
    }
}
