pragma ComponentBehavior: Bound
import QtQuick
import SeventhSlide
import "../js/RowLabels.js" as RowLabels

// Two or three choices in one outlined strip (Guided / XML). ``options`` are
// the labels, ``current`` the chosen index; ``chosen(index)`` asks for a
// change. Off (``enabled`` false), it fades as a switched-off control does.
// It is one stop for Tab, and Left and Right choose.
Rectangle {
    id: seg
    property var options: []
    property int current: 0
    /// The options share the control's width, rather than each its label's.
    property bool stretch: false
    readonly property int share: Math.floor((seg.width - 2) / Math.max(1, seg.options.length))
    /// What is chosen, to a screen reader: unless given, its form row's label.
    property string accessibleName: RowLabels.of(seg)
    signal chosen(int index)

    function _step(event, by) {
        event.accepted = ring.shown
        const to = seg.current + by
        if (ring.shown && to >= 0 && to < seg.options.length)
            seg.chosen(to)
    }

    Accessible.role: Accessible.Grouping
    Accessible.name: seg.accessibleName
    Accessible.description: seg.options[seg.current] ?? ""
    Accessible.focusable: seg.activeFocusOnTab
    activeFocusOnTab: Modals.tabReaches(seg)
    Keys.onLeftPressed: function (event) { seg._step(event, -1) }
    Keys.onRightPressed: function (event) { seg._step(event, 1) }

    FocusRing {
        id: ring
    }

    implicitWidth: row.implicitWidth + 2
    implicitHeight: Style.btnCompactH + 2
    radius: Style.radiusSmall
    color: "transparent"
    border.color: Style.btnEdge
    // Faded while it alone is off; inside something off, fading is that one's.
    opacity: enabled || !parent || !parent.enabled ? 1 : Style.offOpacity
    clip: true

    Row {
        id: row
        x: 1
        y: 1
        Repeater {
            model: seg.options
            delegate: Rectangle {
                id: option
                required property string modelData
                required property int index
                readonly property bool on: option.index === seg.current
                Accessible.role: Accessible.RadioButton
                Accessible.name: option.modelData
                Accessible.checkable: true
                Accessible.checked: option.on
                Accessible.focusable: false
                Accessible.onPressAction: option.choose()
                Accessible.onToggleAction: option.choose()

                function choose() {
                    if (seg.enabled && !option.on)
                        seg.chosen(option.index)
                }

                // Stretched, whole pixels: the last takes what rounding leaves.
                width: !seg.stretch ? label.implicitWidth + 24
                     : option.index < seg.options.length - 1 ? seg.share
                     : seg.width - 2 - seg.share * (seg.options.length - 1)
                height: Style.btnCompactH
                gradient: Gradient {
                    GradientStop { position: 0.0; color: option.on ? Style.btnNeutralHoverTop : "transparent" }
                    GradientStop { position: 1.0; color: option.on ? Style.btnNeutralBot : "transparent" }
                }
                Rectangle {
                    visible: option.index > 0
                    width: 1
                    height: parent.height
                    color: Style.btnEdge
                }
                Text {
                    id: label
                    anchors.centerIn: parent
                    text: option.modelData
                    color: option.on ? Style.textStrong
                         : (hover.containsMouse ? Style.text : Style.textCaption)
                    font.pixelSize: Style.fontBody
                    font.weight: option.on ? Font.DemiBold : Font.Normal
                }
                MouseArea {
                    id: hover
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: option.choose()
                }
            }
        }
    }
}
