import QtQuick
import SeventhSlide

// Shared operator button. Variants: Neutral (default), Ghost, Primary, Danger.
// Sizes: compact (24, bars), control (26, the default: beside a field or over
// a table), standard (28, window footers: a neutral one is a lighter gray),
// command (36, the transport). Toggled on, it looks primary, unless
// ``toggledKind`` says blank or freeze.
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
    property string toggledKind: "" // "" | blank | freeze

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

    readonly property var _metrics: {
        switch (root.size) {
        case "command":
            // A command button's caret is a target of its own size beside a big face.
            return { h: Style.btnCommandH, font: Style.fontUi, icon: Style.btnCommandIcon,
                     split: 28, pad: 16 }
        case "compact":
            return { h: Style.btnCompactH, font: Style.fontSmall, icon: Style.btnCompactIcon,
                     split: 15, pad: 10 }
        case "control":
            return { h: Style.controlH, font: Style.fontBody, icon: Style.btnStandardIcon,
                     split: 17, pad: 10 }
        case "ribbon":
            return { h: Style.ribbonH, font: Style.ribbonFont, icon: Style.ribbonIcon,
                     split: Style.ribbonSplitW, pad: Style.ribbonPad }
        default:
            return { h: Style.btnStandardH, font: Style.fontBody, icon: Style.btnStandardIcon,
                     split: 17, pad: 12 }
        }
    }
    readonly property int _splitW: root.splitMenu ? root._metrics.split : 0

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

    /// Filled with a color: its label and its focus ring are white.
    readonly property bool _emphasis: _role === "primary" || _role === "danger"
                                      || _role === "blank" || _role === "freeze"

    readonly property color ink: root._face.ink

    readonly property var _face: {
        const hov = root.hovered
        const press = root.down
        const pick = (idle, over, pressed) => press ? pressed : hov ? over : idle
        const edge = (idle, over) => hov && !press ? over : idle
        const flat = (fill, edgeInk, ink) => ({ top: fill, bot: fill, edge: edgeInk, sheen: 0, ink: ink })
        switch (root._role) {
        case "ghost":
            return flat(pick(Style.btnGhost, Style.btnGhostHover, Style.btnGhostPress),
                        edge(Style.btnEdge, Style.btnEdgeHover), hov ? Style.text : Style.textMuted)
        case "bare":
            return flat("transparent", "transparent", edge(Style.btnBareInk, Style.textStrong))
        case "danger":
            return { top: pick(Style.btnDangerTop, Style.btnDangerHoverTop, Style.btnDangerPressTop),
                     bot: pick(Style.btnDangerBot, Style.btnDangerHoverBot, Style.btnDangerPressBot),
                     edge: Style.btnDangerEdge,
                     sheen: pick(0.06, 0.08, 0.03), ink: Style.textOnAccent }
        case "primary":
            return { top: pick(Style.btnPrimaryTop, Style.btnPrimaryHoverTop, Style.btnPrimaryPressTop),
                     bot: pick(Style.btnPrimaryBot, Style.btnPrimaryHoverBot, Style.btnPrimaryPressBot),
                     edge: hov ? Style.btnPrimaryEdgeHover : Style.btnPrimaryEdge,
                     sheen: pick(0.06, 0.08, 0.03), ink: Style.textOnAccent }
        case "blank":
            return { top: hov ? Style.btnBlankOnHoverTop : Style.btnBlankOnTop,
                     bot: hov ? Style.btnBlankOnHoverBot : Style.btnBlankOnBot,
                     edge: Style.btnBlankOnEdge, sheen: 0.06, ink: Style.textOnAccent }
        case "freeze":
            return { top: hov ? Style.btnFreezeOnHoverTop : Style.btnFreezeOnTop,
                     bot: hov ? Style.btnFreezeOnHoverBot : Style.btnFreezeOnBot,
                     edge: Style.btnFreezeOnEdge, sheen: 0.06, ink: Style.textOnAccent }
        default: {
            const top = pick(Style.btnNeutralTop, Style.btnNeutralHoverTop, Style.btnNeutralPressTop)
            const bot = pick(Style.btnNeutralBot, Style.btnNeutralHoverBot, Style.btnNeutralPressBot)
            const line = edge(Style.btnEdge, Style.btnEdgeHover)
            const footer = root.size === "standard"
            return { top: footer ? Qt.lighter(top, Style.btnFooterLift) : top,
                     bot: footer ? Qt.lighter(bot, Style.btnFooterLift) : bot,
                     // Solid: over the window behind, the clear one is no
                     // lighter than a footer button's fill.
                     edge: footer ? Qt.tint(top, line) : line,
                     sheen: pick(0.03, 0.05, 0.02),
                     ink: hov ? Style.btnInkHover : Style.text }
        }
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
    readonly property bool squeezed: root.width > 0 && root.width - root._splitW < root.contentWidth
    /// Close the icon up to the label whether or not this one is squeezed:
    /// a row of buttons sets it on all of them when one is, so their icons
    /// keep one gap.
    property bool closeUp: false

    implicitWidth: Math.max(root._metrics.h, root.minWidth, root.iconOnly ? 0 : root.contentWidth)
                   + root._splitW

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
            spacing: root.closeUp || root.squeezed ? 0 : 6
            layoutDirection: root.iconAfter ? Qt.RightToLeft : Qt.LeftToRight
            Glyph {
                visible: root.hasIcon
                side: root._metrics.icon
                anchors.verticalCenter: parent.verticalCenter
                source: root.iconSource
            }
            Text {
                id: labelText
                visible: root.label.length > 0
                anchors.verticalCenter: parent.verticalCenter
                text: root.label
                color: root.ink
                font.pixelSize: root._metrics.font
                // Not on the ribbon: a bold label is wider, and would move
                // the buttons after one that is switched on.
                font.bold: (root._emphasis && root.size !== "ribbon") || root.size === "command"
            }
        }

        ClickArea {
            id: pressArea
            enabled: root.enabled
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
        width: root._splitW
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

        Glyph {
            anchors.centerIn: parent
            side: 10
            source: Icons.url("caret", root.ink)
        }

        ClickArea {
            id: splitArea
            enabled: root.enabled
            onClicked: root.menuClicked()
        }
    }
}
