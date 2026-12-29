pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide

// The color picker's card, opened by a RibbonSwatch (``openDialog``): an
// in-window overlay, not QtQuick.Dialogs.ColorDialog. Its window, native or Qt
// Quick's, can fail to map on Wayland and GTK while it holds the grab, and the
// operator UI looks frozen.
Item {
    // A bar's handle (hue, opacity) and the press that drags it: it stands at
    // ``value`` (0 to 1 across the bar), and a press or drag says where in
    // ``picked``.
    component BarGrip: Item {
        id: grip
        property real value: 0
        signal picked(real value)
        anchors.fill: parent

        Rectangle {
            width: 8
            height: parent.height + 4
            radius: 2
            x: grip.value * grip.width - width / 2
            y: -2
            color: "transparent"
            border.color: Style.pickerRing
            border.width: 2
        }

        MouseArea {
            anchors.fill: parent
            preventStealing: true
            cursorShape: Qt.PointingHandCursor
            function apply(mx) {
                grip.picked(Math.max(0, Math.min(1, mx / Math.max(1, grip.width))))
            }
            onPressed: function (mouse) { apply(mouse.x) }
            onPositionChanged: function (mouse) {
                if (pressed)
                    apply(mouse.x)
            }
        }
    }

    id: root

    property string value: "#ffffff"
    property string dialogTitle: qsTr("Select color")
    /// What the card opens under; the picker itself when unset.
    property Item anchorItem: null
    /// Offer opacity. A translucent pick is written ``#aarrggbb``;
    /// without it the pick is opaque.
    property bool alpha: false

    signal edited(string value)

    // Through Qt.color: compiled ahead of time, a bare "transparent" here is
    // read wrongly and can show black.
    readonly property color previewColor: Qt.color(CssColor.canonical(root.value) || "transparent")

    function openDialog() {
        if (!root.enabled)
            return
        sheet.loadColor(CssColor.canonical(root.value) || "#ffffff")
        sheet.focusBefore = root.Window.activeFocusItem
        sheet.open = true
        Qt.callLater(sheet.positionCard)
        // Again once the window is laid out: a swatch that has only just
        // appeared has not been placed yet.
        placeAgain.restart()
    }

    /// ``c`` as CSS: ``#rrggbb``, or ``#aarrggbb`` when it is translucent.
    /// (QML color channels are 0-1.)
    function toHtmlHex(c) {
        const hex = n => Math.round(n * 255).toString(16).padStart(2, "0")
        const alpha = hex(c.a)
        return (alpha === "ff" ? "#" : "#" + alpha) + hex(c.r) + hex(c.g) + hex(c.b)
    }

    /// A checkerboard of ``cell``-pixel squares: what shows through a
    /// translucent colour.
    component Checkerboard: Item {
        id: board
        property int cell: 6
        readonly property int columns: Math.max(1, Math.ceil(board.width / board.cell))
        readonly property int rows: Math.max(1, Math.ceil(board.height / board.cell))
        clip: true
        Repeater {
            // None while it is not shown.
            model: board.visible ? board.columns * board.rows : 0
            Rectangle {
                id: square
                required property int index
                readonly property int column: square.index % board.columns
                readonly property int row: Math.floor(square.index / board.columns)
                x: square.column * board.cell
                y: square.row * board.cell
                width: board.cell
                height: board.cell
                color: (square.column + square.row) % 2 === 0 ? Style.checkerLight : Style.checkerDark
            }
        }
    }

    Item {
        id: sheet
        property bool open: false
        /// What had the keys before the picker took them: they go back to it,
        /// so typing carries on in the text whose colour was picked.
        property Item focusBefore: null
        onOpenChanged: {
            if (sheet.open || !sheet.focusBefore)
                return
            const back = sheet.focusBefore
            sheet.focusBefore = null
            if (back.visible)
                back.forceActiveFocus()
        }
        property real hue: 0
        property real sat: 1
        property real val: 1
        /// The pick's alpha (0-1); 1 unless the picker offers opacity.
        property real pickOpacity: 1
        readonly property color opaqueColor: Qt.hsva(sheet.hue, sheet.sat, sheet.val, 1)
        readonly property color liveColor: Qt.hsva(sheet.hue, sheet.sat, sheet.val,
                                                   root.alpha ? sheet.pickOpacity : 1)

        // Typed, so a CSS string arrives as a color. A gray's hue is -1.
        function loadColor(c: color) {
            sheet.hue = Math.max(0, c.hsvHue)
            sheet.sat = c.hsvSaturation
            sheet.val = c.hsvValue
            sheet.pickOpacity = c.a
        }

        function positionCard() {
            const win = root.Window.window
            if (!win)
                return
            const ci = win.contentItem
            const under = root.anchorItem || root
            const p = under.mapToItem(ci, 0, 0)
            const below = p.y + under.height + 6
            card.x = Math.max(8, Math.min(p.x, ci.width - card.width - 8))
            card.y = Math.max(8, below + card.height > ci.height - 8 ? p.y - card.height - 6 : below)
        }

        Timer {
            id: placeAgain
            interval: 30
            onTriggered: if (sheet.open) sheet.positionCard()
        }

        visible: sheet.open
        z: Style.modalZ
        parent: Window.window ? Window.window.contentItem : parent
        width: visible && parent ? parent.width : 0
        height: visible && parent ? parent.height : 0
        focus: sheet.open

        Keys.onEscapePressed: sheet.open = false

        ModalScrim {
            anchors.fill: parent
            onClicked: sheet.open = false
        }

        // The card, made while it is open: there is one picker behind every
        // swatch, and most are never opened.
        Loader {
            id: card
            active: sheet.open
            sourceComponent: Component {
                Rectangle {
                    width: 272
                    height: cardCol.implicitHeight + 20
                    radius: Style.radiusLarge
                    color: Style.dialogBg
                    border.color: Style.dialogEdge

                    ModalShadow {}

                    MouseArea { anchors.fill: parent }

                    Column {
                        id: cardCol
                        /// Enter in a field: Select, when it is on.
                        function submit() {
                            if (footer.acceptEnabled)
                                footer.accepted()
                        }
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 10
                        spacing: 10

                        Text {
                            text: root.dialogTitle
                            color: Style.dialogTitle
                            font.pixelSize: Style.fontUi
                            font.bold: true
                        }

                        Item {
                            id: svBox
                            objectName: "shadeSquare"
                            width: parent.width
                            height: 140
                            clip: true

                            Rectangle {
                                anchors.fill: parent
                                gradient: Gradient {
                                    orientation: Gradient.Horizontal
                                    GradientStop { position: 0; color: "#ffffff" }
                                    GradientStop {
                                        position: 1
                                        color: Qt.hsva(sheet.hue, 1, 1, 1)
                                    }
                                }
                            }
                            Rectangle {
                                anchors.fill: parent
                                gradient: Gradient {
                                    GradientStop { position: 0; color: "#00000000" }
                                    GradientStop { position: 1; color: "#ff000000" }
                                }
                            }

                            Rectangle {
                                width: 12
                                height: 12
                                radius: height / 2
                                x: sheet.sat * svBox.width - width / 2
                                y: (1 - sheet.val) * svBox.height - height / 2
                                color: "transparent"
                                border.color: Style.pickerRing
                                border.width: 2
                                Rectangle {
                                    anchors.fill: parent
                                    anchors.margins: -1
                                    radius: width / 2
                                    color: "transparent"
                                    border.color: Style.pickerRingOuter
                                }
                            }

                            MouseArea {
                                anchors.fill: parent
                                preventStealing: true
                                cursorShape: Qt.CrossCursor
                                function apply(mx, my) {
                                    sheet.sat = Math.max(0, Math.min(1, mx / Math.max(1, svBox.width)))
                                    sheet.val = Math.max(0, Math.min(1, 1 - my / Math.max(1, svBox.height)))
                                }
                                onPressed: function (mouse) {
                                    sheet.forceActiveFocus()
                                    apply(mouse.x, mouse.y)
                                }
                                onPositionChanged: function (mouse) {
                                    if (pressed)
                                        apply(mouse.x, mouse.y)
                                }
                            }
                        }

                        Item {
                            width: parent.width
                            height: 14

                            Rectangle {
                                anchors.fill: parent
                                radius: Style.radiusSmall
                                gradient: Gradient {
                                    orientation: Gradient.Horizontal
                                    GradientStop { position: 0.00; color: "#ff0000" }
                                    GradientStop { position: 0.17; color: "#ffff00" }
                                    GradientStop { position: 0.33; color: "#00ff00" }
                                    GradientStop { position: 0.50; color: "#00ffff" }
                                    GradientStop { position: 0.67; color: "#0000ff" }
                                    GradientStop { position: 0.83; color: "#ff00ff" }
                                    GradientStop { position: 1.00; color: "#ff0000" }
                                }
                            }

                            BarGrip {
                                objectName: "hueBar"
                                value: sheet.hue
                                onPicked: function (v) {
                                    sheet.forceActiveFocus()
                                    sheet.hue = v
                                }
                            }
                        }

                        Item {
                            visible: root.alpha
                            width: parent.width
                            height: 14

                            Checkerboard {
                                anchors.fill: parent
                                cell: 7

                                Rectangle {
                                    anchors.fill: parent
                                    gradient: Gradient {
                                        orientation: Gradient.Horizontal
                                        GradientStop {
                                            position: 0
                                            color: Qt.hsva(sheet.hue, sheet.sat, sheet.val, 0)
                                        }
                                        GradientStop { position: 1; color: sheet.opaqueColor }
                                    }
                                }
                            }

                            BarGrip {
                                objectName: "opacityBar"
                                value: sheet.pickOpacity
                                onPicked: function (v) {
                                    sheet.forceActiveFocus()
                                    sheet.pickOpacity = v
                                }
                            }
                        }

                        Item {
                            width: parent.width
                            height: 26

                            Item {
                                id: preview
                                width: 26
                                height: 26

                                Checkerboard {
                                    visible: root.alpha
                                    anchors.fill: parent
                                    anchors.margins: 1
                                    cell: 12
                                }
                                Rectangle {
                                    anchors.fill: parent
                                    radius: Style.radiusSmall
                                    color: sheet.liveColor
                                    border.color: Style.dialogControlBorder
                                }
                            }
                            // The color without its opacity: eight digits are
                            // #aarrggbb here and #rrggbbaa in CSS.
                            DialogField {
                                id: hexField
                                readonly property bool holdsColor: hexField.hexColor(hexField.typed).length > 0
                                /// The color shown while what is typed is none.
                                property string before: ""
                                /// ``typed`` with its #; empty when it is no color.
                                function hexColor(typed) {
                                    const digits = typed.trim().replace(/^#/, "")
                                    return /^([0-9a-f]{3}|[0-9a-f]{6})$/i.test(digits) ? "#" + digits : ""
                                }
                                anchors.left: preview.right
                                anchors.leftMargin: 8
                                width: Style.fieldShortW
                                accessibleName: qsTr("Hex color")
                                text: root.toHtmlHex(sheet.opaqueColor)
                                onEdited: function (v) {
                                    sheet.loadColor(Qt.alpha(hexField.hexColor(v) || hexField.before,
                                                             sheet.pickOpacity))
                                }
                                onInputFocusedChanged: {
                                    if (hexField.inputFocused) {
                                        hexField.before = hexField.text
                                        hexField.selectAll()
                                    }
                                }
                                onSubmitted: cardCol.submit()
                                Component.onCompleted: Qt.callLater(hexField.focusInput)
                            }
                            NumberField {
                                objectName: "opacityField"
                                visible: root.alpha
                                anchors.right: parent.right
                                height: Style.controlH
                                label: qsTr("Opacity")
                                unit: "%"
                                minValue: 0
                                maxValue: 100
                                live: true
                                tabFocus: true
                                value: sheet.pickOpacity * 100
                                onCommit: function (n) { sheet.pickOpacity = n / 100 }
                                onSubmitted: cardCol.submit()
                            }
                        }

                        FooterButtons {
                            id: footer
                            anchors.right: parent.right
                            acceptLabel: qsTr("Select")
                            acceptEnabled: hexField.holdsColor
                            onAccepted: {
                                root.edited(root.toHtmlHex(sheet.liveColor))
                                sheet.open = false
                            }
                            onCanceled: sheet.open = false
                        }
                    }
                }
            }
        }
    }
}
