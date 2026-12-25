pragma ComponentBehavior: Bound
import QtQuick
import SeventhSlide

// A ribbon button whose split caret opens a menu of the items declared in
// it. An item picked closes the menu. The icon's own press is ``clicked``:
// it may open the menu too (``toggleMenu()``) or do what the button names.
RibbonButton {
    id: button
    default property alias items: buttonMenu.items

    menu: true
    menuOpen: buttonMenu.visible

    function toggleMenu() {
        buttonMenu.toggle()
    }
    onMenuClicked: button.toggleMenu()

    AppMenu {
        id: buttonMenu
        anchorItem: button
    }

    Component.onCompleted: {
        for (const item of buttonMenu.items) {
            const row = item as MenuItemRow
            if (row)
                row.triggered.connect(buttonMenu.close)
        }
    }
}
