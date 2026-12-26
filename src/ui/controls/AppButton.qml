import QtQuick
import SeventhSlide

// Shared operator button. Variants: Neutral (default), Ghost, Primary, Danger.
// Sizes: compact (24, bars), control (26, the default: beside a field or over
// a table), standard (28, window footers), command (36, the transport).
// Toggled-on reuses Primary chrome unless toggledKind is blank / freeze, or
// "on": the redesign's one tint for anything switched on (B / I / U, a
// filter, Edit Mode).
//
// Tab reaches it (Modals.tabReaches), and Space, Return or Enter presses it;
// Down opens a split one's menu. A click does not give it the focus.
Rectangle {
    id: root

    property string label: ""
    /// A glyph name from Icons, drawn in the button's own ink: ``strokeWidth``
    /// is the outline weight of a stroke glyph.
    property string icon: ""
    property real strokeWidth: 2.5
    /// The picture drawn, an Icons URL: the glyph's, or one given.
    property string iconSource: root.icon.length ? Icons.url(root.icon, root.ink, root.strokeWidth) : ""
    /// What the button does, in words: shown in a tip while the pointer rests
    /// on it. For accessibility tools it is the button's name when there is
    /// no label, and describes it when there is. An icon-only button needs one
    /// (tools/button_hints.py).
    property string hint: ""
    /// The icon after the label rather than before it ("Next ▶").
    property bool iconAfter: false

    property bool primary: false
    property bool ghost: false
    /// No face, just its glyph: on a band of its own, as a divider's.
    property bool bare: false
    property bool danger: false

    property string size: "control" // compact | control | ribbon | standard | command
    property bool toggled: false
    property string toggledKind: "" // "" | on | blank | freeze

    property int minWidth: 0

    // Split variant: divider + caret zone on the trailing edge that opens a menu.
    property bool splitMenu: false
    /// Pressing it takes the keyboard, out of any field being edited, so the
    /// field keeps what it holds before the button acts on it. The keys go to
    /// its face inside, not to the button as Tab's do (FocusRing).
    property bool takesFocus: false
    property bool menuOpen: false

    readonly property bool hovered: (pressArea.containsMouse || splitArea.containsMouse
                                     || root.menuOpen) && root.enabled
    readonly property bool down: (pressArea.containsPress || splitArea.containsPress)
                                 && root.enabled
    readonly property bool hasIcon: root.iconSource.length > 0
    readonly property bool iconOnly: root.hasIcon && root.label.length === 0

    /// What each size measures: its height, its text, its icon, a split one's
    /// caret, and the padding at its ends.
    readonly property var _metrics: {
        switch (root.size) {
        case "command":
            // A command button's caret is a target of its own size beside a big face.
            return { h: Style.btnCommandH, font: Style.btnCommandFont, icon: Style.btnCommandIcon,
                     split: 28, pad: 16 }
        case "compact":
            return { h: Style.btnCompactH, font: Style.btnCompactFont, icon: Style.btnCompactIcon,
                     split: 15, pad: 10 }
        case "control":
            return { h: Style.controlH, font: Style.btnStandardFont, icon: Style.btnStandardIcon,
                     split: 17, pad: 10 }
        case "ribbon":
            return { h: Style.ribbonH, font: Style.ribbonFont, icon: Style.ribbonIcon,
                     split: Style.ribbonSplitW, pad: Style.ribbonPad }
        default:
            return { h: Style.btnStandardH, font: Style.btnStandardFont, icon: Style.btnStandardIcon,
                     split: 17, pad: 12 }
        }
    }
    readonly property int _splitW: root._metrics.split

    readonly property string _role: {
        if (root.toggled && root.toggledKind.length)
            return root.toggledKind
        if (root.primary || root.toggled)
            return "primary"
        if (root.danger)
            return "danger"
        if (root.ghost)
            return "ghost"
        if (root.bare)
            return "bare"
        return "neutral"
    }

    readonly property bool _emphasis: _role === "primary" || _role === "blank"
                                      || _role === "freeze"

    readonly property color ink: {
        if (_role === "danger")
            return root.hovered ? Style.btnDangerInkHover : Style.btnDangerInk
        if (_role === "ghost")
            return root.hovered ? Style.text : Style.textMuted
        if (_role === "on")
            return Style.onInk
        if (_role === "bare")
            return root.hovered && !root.down ? Style.textStrong : Style.btnBareInk
        if (_emphasis)
            return Style.textOnAccent
        return root.hovered ? Style.btnInkHover : Style.text
    }

    readonly property var _face: {
        const hov = root.hovered
        const press = root.down
        const pick = (idle, over, pressed) => press ? pressed : hov ? over : idle
        const edge = (idle, over) => hov && !press ? over : idle
        const flat = (fill, edgeInk) => ({ top: fill, bot: fill, edge: edgeInk, sheen: 0 })
        switch (root._role) {
        case "ghost":
            return flat(pick(Style.btnGhost, Style.btnGhostHover, Style.btnGhostPress),
                        edge(Style.btnEdge, Style.btnEdgeHover))
        case "bare":
            return flat("transparent", "transparent")
        case "on":
            return flat(Style.onTint, Style.onEdge)
        case "danger":
            return flat(pick(Style.btnDangerFill, Style.btnDangerHover, Style.btnDangerPress),
                        edge(Style.btnDangerEdge, Style.btnDangerEdgeHover))
        case "primary":
            return { top: pick(Style.btnPrimaryTop, Style.btnPrimaryHoverTop, Style.btnPrimaryPressTop),
                     bot: pick(Style.btnPrimaryBot, Style.btnPrimaryHoverBot, Style.btnPrimaryPressBot),
                     edge: hov ? Style.btnPrimaryEdgeHover : Style.btnPrimaryEdge,
                     sheen: pick(0.06, 0.08, 0.03) }
        case "blank":
            return { top: hov ? Style.btnBlankOnHoverTop : Style.btnBlankOnTop,
                     bot: hov ? Style.btnBlankOnHoverBot : Style.btnBlankOnBot,
                     edge: Style.btnBlankOnEdge, sheen: 0.06 }
        case "freeze":
            return { top: hov ? Style.btnFreezeOnHoverTop : Style.btnFreezeOnTop,
                     bot: hov ? Style.btnFreezeOnHoverBot : Style.btnFreezeOnBot,
                     edge: Style.btnFreezeOnEdge, sheen: 0.06 }
        default:
            return { top: pick(Style.btnNeutralTop, Style.btnNeutralHoverTop, Style.btnNeutralPressTop),
                     bot: pick(Style.btnNeutralBot, Style.btnNeutralHoverBot, Style.btnNeutralPressBot),
                     edge: edge(Style.btnEdge, Style.btnEdgeHover),
                     sheen: pick(0.03, 0.05, 0.02) }
        }
    }

    signal clicked()
    signal pressed()
    signal menuClicked()

    implicitHeight: root._metrics.h
    /// What its face asks for with its padding: the icon, the gap and the
    /// label (whole pixels: a fractional text width would leave an edge
    /// between pixels, half drawn, when the button is anchored by that edge).
    readonly property int contentWidth: Math.ceil(
        root._metrics.pad * 2 + (root.hasIcon ? root._metrics.icon + (root.label.length ? 6 : 0) : 0)
        + labelText.implicitWidth)
    /// Laid out narrower than that (a transport beside a Preview): it closes
    /// its icon up to its label, rather than keep the gap while the label
    /// runs to the edges.
    readonly property bool squeezed: root.width > 0
                                     && root.width - (root.splitMenu ? root._splitW : 0)
                                        < root.contentWidth
    /// Close the icon up to the label whether or not this one is squeezed:
    /// a row of buttons sets it on all of them when one is, so their icons
    /// keep one gap.
    property bool closeUp: false

    implicitWidth: {
        const split = root.splitMenu ? root._splitW : 0
        if (root.iconOnly)
            return Math.max(root._metrics.h, root.minWidth) + split
        return Math.max(root._metrics.h, root.minWidth, root.contentWidth) + split
    }

    Accessible.role: Accessible.Button
    Accessible.name: root.label.length ? root.label : root.hint
    Accessible.description: root.label.length ? root.hint : ""
    Accessible.onPressAction: {
        if (root.enabled)
            root.clicked()
    }
    Accessible.focusable: root.activeFocusOnTab

    activeFocusOnTab: Modals.tabReaches(root)
    Keys.forwardTo: [ring]
    Keys.onDownPressed: function (event) {
        event.accepted = ring.shown && root.splitMenu
        if (event.accepted)
            root.menuClicked()
    }

    radius: Style.btnRadius
    border.color: root._face.edge
    opacity: enabled ? 1 : 0.4
    clip: true
    gradient: Gradient {
        GradientStop { position: 0.0; color: root._face.top }
        GradientStop { position: 1.0; color: root._face.bot }
    }

    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.leftMargin: 1
        anchors.rightMargin: 1
        height: 1
        visible: root._face.sheen > 0
        color: Style.sheen
        opacity: root._face.sheen
    }

    FocusRing {
        id: ring
        ink: root._emphasis ? Style.textOnAccent : Style.focusEdge
        onPressed: root.clicked()
    }

    HintTip {
        text: root.hint
        shown: pressArea.containsMouse || splitArea.containsMouse
        down: root.down || root.menuOpen
    }

    Item {
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.right: root.splitMenu ? splitZone.left : parent.right

        Row {
            anchors.centerIn: parent
            // A glyph leaves room inside its square: closed up, that is gap
            // enough.
            spacing: root.closeUp || (root.squeezed && root.hasIcon && !root.iconOnly) ? 0 : 6
            layoutDirection: root.iconAfter ? Qt.RightToLeft : Qt.LeftToRight
            Image {
                visible: root.hasIcon
                width: root._metrics.icon
                height: root._metrics.icon
                anchors.verticalCenter: parent.verticalCenter
                source: root.iconSource
                sourceSize: Qt.size(root._metrics.icon, root._metrics.icon)
            }
            Text {
                id: labelText
                visible: root.label.length > 0
                anchors.verticalCenter: parent.verticalCenter
                text: root.label
                color: root.ink
                font.pixelSize: root._metrics.font
                font.bold: root._emphasis || root.size === "command"
            }
        }

        MouseArea {
            id: pressArea
            anchors.fill: parent
            enabled: root.enabled
            hoverEnabled: true
            cursorShape: root.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
            onPressed: {
                if (root.takesFocus)
                    pressArea.forceActiveFocus()
                root.pressed()
            }
            onClicked: root.clicked()
        }
    }

    Item {
        id: splitZone
        visible: root.splitMenu
        width: root.splitMenu ? root._splitW : 0
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom

        Rectangle {
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.topMargin: 1
            anchors.bottomMargin: 1
            width: 1
            color: root.hovered ? Style.btnEdgeHover : Style.btnEdge
        }

        Image {
            anchors.centerIn: parent
            width: 10
            height: 10
            source: Icons.url("caret", root.ink)
            sourceSize: Qt.size(10, 10)
        }

        MouseArea {
            id: splitArea
            anchors.fill: parent
            enabled: root.enabled && root.splitMenu
            hoverEnabled: true
            cursorShape: root.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
            onClicked: root.menuClicked()
        }
    }
}
