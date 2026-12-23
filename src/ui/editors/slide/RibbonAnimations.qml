pragma ComponentBehavior: Bound
import QtQuick
import SeventhSlide

// The Animations tab: an effect for the selected object - a new
// one, or the one picked in the Build pane - and when and how long it plays.
// The slide's animations are listed, ordered, removed and played in the
// sidebar's Build tab.
Row {
    id: tab
    required property SlideEditState dialog
    readonly property var current: tab.dialog.currentAnimation
    readonly property SlideAnimationsSession animations: tab.dialog.edit ? tab.dialog.edit.animations : null
    readonly property var effects: tab.animations ? tab.animations.effects : []
    readonly property var ranges: tab.animations ? tab.animations.ranges : ({})
    readonly property var kinds: [
        { value: "entrance", label: qsTr("In") },
        { value: "emphasis", label: qsTr("Show") },
        { value: "exit", label: qsTr("Out") }
    ]
    // The kind of effect the gallery shows: the current animation's, until
    // another is switched to. All fourteen at once do not fit the ribbon.
    property string kindShown: ""
    readonly property string kind: tab.kindShown.length ? tab.kindShown
                                   : tab.current ? String(tab.current.kind) : "entrance"
    readonly property string currentKey: tab.current ? tab.current.objectId + "#" + tab.current.order : ""
    onCurrentKeyChanged: tab.kindShown = ""
    readonly property var triggers: [
        { value: "on_click", label: qsTr("On click") },
        { value: "with_previous", label: qsTr("With previous") },
        { value: "after_previous", label: qsTr("After previous") }
    ]
    readonly property var directions: [
        { value: "left", label: qsTr("Left") },
        { value: "right", label: qsTr("Right") },
        { value: "up", label: qsTr("Top") },
        { value: "down", label: qsTr("Bottom") }
    ]
    readonly property bool sided: !!tab.current && !!tab.current.sided
    height: parent ? parent.height : implicitHeight

    RibbonGroup {
        first: true
        height: parent.height
        enabled: tab.dialog.hasSel
        tall: [
            SegmentedControl {
                objectName: "ribbonAnimationKind"
                accessibleName: qsTr("Effects")
                vertical: true
                width: 52
                height: Style.ribbonTallH
                opacity: enabled ? 1 : Style.offOpacity
                options: tab.kinds.map(k => k.label)
                current: tab.kinds.findIndex(k => k.value === tab.kind)
                onChosen: function (index) { tab.kindShown = tab.kinds[index].value }
            },
            RibbonGallery {
                objectName: "ribbonAnimationEffect"
                sketch: "effect"
                options: tab.effects.filter(e => e.kind === tab.kind)
                value: tab.current ? String(tab.current.effect) : ""
                onPicked: function (v) { tab.dialog.pickEffect(v) }
            }
        ]
    }
    RibbonGroup {
        grow: true
        height: parent.height
        enabled: tab.dialog.hasSel
        row1: [
            RibbonDropdown {
                objectName: "ribbonAnimationStart"
                label: qsTr("Start")
                fieldWidth: 120
                enabled: !!tab.current
                options: tab.triggers
                value: tab.current ? String(tab.current.trigger) : "on_click"
                onPicked: function (v) { tab.dialog.setAnimationField("trigger", v) }
            },
            RibbonDropdown {
                objectName: "ribbonAnimationDirection"
                label: qsTr("From")
                fieldWidth: 100
                enabled: tab.sided
                options: tab.directions
                value: tab.current ? String(tab.current.direction) : "left"
                onPicked: function (v) { tab.dialog.setAnimationField("direction", v) }
            }
        ]
        row2: [
            DurationField {
                objectName: "ribbonAnimationMs"
                minValue: tab.ranges.duration_ms ? tab.ranges.duration_ms.min : null
                maxValue: tab.ranges.duration_ms ? tab.ranges.duration_ms.max : null
                enabled: !!tab.current
                value: tab.current ? Number(tab.current.durationMs) : 500
                onCommit: function (n) { tab.dialog.setAnimationField("duration_ms", n) }
            },
            DurationField {
                objectName: "ribbonAnimationDelay"
                label: qsTr("Delay")
                minValue: tab.ranges.delay_ms ? tab.ranges.delay_ms.min : null
                maxValue: tab.ranges.delay_ms ? tab.ranges.delay_ms.max : null
                enabled: !!tab.current
                value: tab.current ? Number(tab.current.delayMs) : 0
                onCommit: function (n) { tab.dialog.setAnimationField("delay_ms", n) }
            }
        ]
    }
}
