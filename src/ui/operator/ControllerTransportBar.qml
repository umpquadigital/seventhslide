pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SeventhSlide

// The controller's transport buttons: previous and next, and Blank and
// Freeze of the stack the well shows (a Preview's well: Blank and Clear of
// what is cued); play, pause and restart while media is there; the page
// before and reload while a web page is.
RowLayout {
    id: bar
    /// Untyped: see tools/panel_refs.py.
    required property var well // ControllerWell
    spacing: 8
    Layout.fillWidth: true

    /// One of its buttons is narrower than its face asks (the wells side by
    /// side): every one closes its arrow up to its word, so Previous and
    /// Next keep one gap.
    readonly property bool squeezed: {
        for (let i = 0; i < buttons.count; ++i) {
            const button = buttons.itemAt(i) as AppButton
            if (button && button.squeezed)
                return true
        }
        return false
    }

    readonly property bool playing: bar.well.view.mediaPlaying

    /// A Preview clears its cue where a Program freezes.
    readonly property string third: bar.well.cued ? "clear" : "freeze"

    /// What each button says and does, whether it is lit, and whether it
    /// works. Those with a glyph, as the web remote draws them, are primary.
    readonly property var actions: ({
        prev: { label: qsTr("Previous"), glyph: "chevronLeft", run: () => bar.well.navigatePrev() },
        next: { label: qsTr("Next"), glyph: "chevronRight", run: () => bar.well.navigateNext() },
        blank: { label: qsTr("Blank"), toggled: bar.well.blanked, enabled: bar.well.canBlank,
                 run: () => bar.well.toggleBlank() },
        freeze: { label: qsTr("Freeze"), toggled: !!bar.well.stackEntry?.frozen,
                  enabled: bar.well.canFreeze, run: () => bar.well.toggleStackFreeze() },
        clear: { label: qsTr("Clear"), enabled: bar.well.view.occupied,
                 run: () => bar.well.show.stacks.clearPreview(bar.well.show.stacks.focusedId) },
        mediaToggle: { label: bar.playing ? qsTr("Pause") : qsTr("Play"), glyph: bar.playing ? "pause" : "play",
                       run: () => bar.well.toggleMedia() },
        mediaRestart: { label: qsTr("Restart"), glyph: "reset", run: () => bar.well.view.mediaRestart() },
        webReload: { label: qsTr("Reload"), glyph: "reload", run: () => bar.well.view.reloadWeb() },
        webBack: { label: qsTr("Previous"), glyph: "chevronLeft", enabled: bar.well.view.webCanGoBack,
                   run: () => bar.well.view.webGoBack() }
    })

    Repeater {
        id: buttons
        // Reads only which kind the well shows: the buttons are made anew
        // when that changes, and not otherwise.
        model: bar.well.mediaControls ? ["mediaToggle", "blank", bar.third, "mediaRestart"]
             : bar.well.webControls ? ["webBack", "blank", bar.third, "webReload"]
             : ["prev", "blank", bar.third, "next"]
        delegate: AppButton {
            required property string modelData
            readonly property var act: bar.actions[modelData]

            Layout.fillWidth: true
            Layout.preferredWidth: 0
            Layout.minimumWidth: 0
            Layout.preferredHeight: 38
            size: "command"
            label: act.label
            icon: act.glyph ?? ""
            iconAfter: modelData === "next"
            closeUp: bar.squeezed
            primary: !!act.glyph
            toggled: act.toggled ?? false
            toggledKind: modelData
            enabled: act.enabled ?? true
            objectName: "transport_" + modelData
            onPressed: bar.well.interacted()
            onClicked: act.run()
        }
    }
}
