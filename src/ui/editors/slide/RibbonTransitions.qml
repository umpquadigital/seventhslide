pragma ComponentBehavior: Bound
import QtQuick
import SeventhSlide

// The Transitions tab: how the selection comes and goes, and the slide's
// background (Freeform); a text theme's context's own slide change (which
// is also how one of its items comes in), or a background theme's fade.
Row {
    id: tab
    required property SlideEditState dialog
    readonly property var bg: tab.dialog.edit ? tab.dialog.edit.slides.background : ({})
    /// What fades in place: an object, a background.
    readonly property var kinds: [
        { value: "cut", label: qsTr("Cut") },
        { value: "fade", label: qsTr("Fade") },
        { value: "fade_through_black", label: qsTr("Fade through black") }
    ]
    /// What a slide, or an item of a theme's content type, comes in by: the
    /// gallery.
    readonly property var gallery: [
        { value: "cut", label: qsTr("None") },
        { value: "fade", label: qsTr("Fade") },
        { value: "fade_through_black", label: qsTr("Black") },
        { value: "push", label: qsTr("Push") },
        { value: "wipe", label: qsTr("Wipe") },
        { value: "split", label: qsTr("Split") },
        { value: "zoom", label: qsTr("Zoom") },
        { value: "cover", label: qsTr("Cover") },
        { value: "reveal", label: qsTr("Reveal") }
    ]
    /// Set the slide's transition to what it is with ``changes`` ({type, ms, all, direction}).
    function setSlide(changes) {
        const t = Object.assign({ type: String(tab.bg.slide_transition_type),
                                  ms: Number(tab.bg.slide_transition_ms), all: false,
                                  direction: String(tab.bg.slide_transition_direction) }, changes)
        tab.dialog.report(tab.dialog.edit.slides.setSlideTransition(t.type, t.ms, t.all, t.direction))
    }
    /// Set the context's transition to what it is with ``changes`` ({type, ms, direction}).
    function setContext(changes) {
        const t = Object.assign({}, tab.dialog.contextTransition, changes)
        tab.dialog.setContextTransition(String(t.type), Number(t.ms), String(t.direction))
    }
    spacing: 0
    height: parent ? parent.height : implicitHeight

    // ---- a Freeform slide: how it comes in (the first slide's is the
    // item's entrance), for this slide or every slide
    RibbonGroup {
        first: true
        visible: tab.dialog.isFreeform
        height: parent.height
        tall: [
            RibbonGallery {
                objectName: "ribbonSlideTransition"
                options: tab.gallery
                value: String(tab.bg.slide_transition_type)
                onPicked: v => tab.setSlide({ type: v })
            }
        ]
    }
    RibbonGroup {
        visible: tab.dialog.isFreeform
        height: parent.height
        row1: [
            DurationField {
                objectName: "ribbonSlideTransitionMs"
                enabled: String(tab.bg.slide_transition_type) !== "cut"
                value: Number(tab.bg.slide_transition_ms)
                onCommit: n => tab.setSlide({ ms: n })
            }
        ]
        row2: [
            RibbonDropdown {
                objectName: "ribbonSlideDirection"
                label: qsTr("Direction")
                enabled: TransitionKinds.moves(tab.bg.slide_transition_type)
                fieldWidth: 114
                options: TransitionKinds.directions
                value: String(tab.bg.slide_transition_direction)
                onPicked: v => tab.setSlide({ direction: v })
            }
        ]
    }
    RibbonGroup {
        visible: tab.dialog.isFreeform
        height: parent.height
        row1: [
            RibbonDropdown {
                objectName: "ribbonBackgroundTransition"
                label: qsTr("Background")
                fieldWidth: 120
                options: tab.kinds
                value: String(tab.bg.transition_type)
                onPicked: function (v) {
                    tab.dialog.report(tab.dialog.edit.slides.setBackgroundTransition(v, Number(tab.bg.transition_ms)))
                }
            }
        ]
        row2: [
            DurationField {
                objectName: "ribbonBackgroundTransitionMs"
                enabled: String(tab.bg.transition_type) !== "cut"
                value: Number(tab.bg.transition_ms)
                onCommit: function (n) {
                    tab.dialog.report(tab.dialog.edit.slides.setBackgroundTransition(String(tab.bg.transition_type), n))
                }
            }
        ]
    }
    RibbonGroup {
        visible: tab.dialog.isFreeform
        grow: true
        height: parent.height
        row1: [
            RibbonButton {
                objectName: "ribbonSlideTransitionAll"
                label: qsTr("Apply to all")
                onClicked: tab.setSlide({ all: true })
            }
        ]
    }
    RibbonGroup {
        visible: tab.dialog.isTextTheme
        first: true
        height: parent.height
        // A title slide is a song slide: it changes as the Song's.
        enabled: tab.dialog.themeContext !== "titles"
        tall: [
            RibbonGallery {
                objectName: "ribbonSlideChange"
                options: tab.gallery
                value: String(tab.dialog.contextTransition.type)
                onPicked: v => tab.setContext({ type: v })
            }
        ]
    }
    RibbonGroup {
        visible: tab.dialog.isTextTheme
        height: parent.height
        enabled: tab.dialog.themeContext !== "titles"
        row1: [
            DurationField {
                objectName: "ribbonSlideChangeMs"
                enabled: tab.dialog.contextTransition.type !== "cut"
                value: Number(tab.dialog.contextTransition.ms)
                onCommit: n => tab.setContext({ ms: n })
            }
        ]
        row2: [
            RibbonDropdown {
                objectName: "ribbonSlideChangeDirection"
                label: qsTr("Direction")
                enabled: TransitionKinds.moves(tab.dialog.contextTransition.type)
                fieldWidth: 120
                options: TransitionKinds.directions
                value: String(tab.dialog.contextTransition.direction)
                onPicked: v => tab.setContext({ direction: v })
            }
        ]
    }
    // ---- an object's own fade in and out
    RibbonGroup {
        height: parent.height
        enabled: tab.dialog.hasSel
        row1: [
            RibbonDropdown {
                objectName: "ribbonObjectTransition"
                label: qsTr("Object")
                fieldWidth: 100
                options: tab.kinds
                value: String(tab.dialog.sel.transition_type)
                onPicked: function (v) {
                    tab.dialog.report(tab.dialog.edit.objects.setTransition(v, Number(tab.dialog.sel.transition_ms)))
                }
            }
        ]
        row2: [
            DurationField {
                objectName: "ribbonObjectTransitionMs"
                enabled: String(tab.dialog.sel.transition_type) !== "cut"
                value: Number(tab.dialog.sel.transition_ms)
                onCommit: function (n) {
                    tab.dialog.report(tab.dialog.edit.objects.setTransition(String(tab.dialog.sel.transition_type), n))
                }
            }
        ]
    }
    // A background theme's one fade; a text theme has no background of its own.
    RibbonGroup {
        visible: tab.dialog.isTheme && !tab.dialog.isTextTheme
        grow: true
        height: parent.height
        row1: [
            RibbonDropdown {
                objectName: "ribbonBgFade"
                label: qsTr("Background")
                fieldWidth: 100
                // A background theme's fade is stored as on / off.
                options: [tab.kinds[0], tab.kinds[1]]
                value: tab.dialog.setting("bg_enable_fade") ? "fade" : "cut"
                onPicked: function (v) { tab.dialog.setSetting("bg_enable_fade", v !== "cut") }
            }
        ]
        row2: [
            DurationField {
                objectName: "ribbonBgFadeMs"
                enabled: !!tab.dialog.setting("bg_enable_fade")
                value: Number(tab.dialog.setting("bg_fade_duration"))
                onCommit: function (n) { tab.dialog.setSetting("bg_fade_duration", n) }
            }
        ]
    }
}
