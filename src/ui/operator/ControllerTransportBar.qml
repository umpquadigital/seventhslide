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
    /// Untyped, since ControllerWell makes this type and Qt refuses the cycle;
    /// tools/panel_refs.py checks the names used on it.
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

    readonly property bool playing: bar.well.ready && bar.well.view.mediaPlaying

    /// What each button says and does, and the glyph beside its word: the
    /// steps' and the player's own, as the web remote draws them.
    readonly property var actions: ({
        prev: { label: qsTr("Previous"), glyph: "chevronLeft", run: () => bar.well.navigatePrev() },
        next: { label: qsTr("Next"), glyph: "chevronRight", run: () => bar.well.navigateNext() },
        blank: { label: qsTr("Blank"), glyph: "", run: () => bar.well.toggleBlank() },
        freeze: { label: qsTr("Freeze"), glyph: "", run: () => bar.well.toggleStackFreeze() },
        clear: { label: qsTr("Clear"), glyph: "", run: () => bar.well.clearCue() },
        mediaToggle: { label: bar.playing ? qsTr("Pause") : qsTr("Play"), glyph: bar.playing ? "pause" : "play",
                       run: () => bar.well.view.mediaPlaying ? bar.well.view.mediaPause()
                                                             : bar.well.view.mediaPlay() },
        mediaRestart: { label: qsTr("Restart"), glyph: "reset", run: () => bar.well.view.mediaRestart() },
        webReload: { label: qsTr("Reload"), glyph: "reload", run: () => bar.well.view.reloadWeb() },
        webBack: { label: qsTr("Previous"), glyph: "chevronLeft", run: () => bar.well.view.webGoBack() }
    })

    Repeater {
        id: buttons
        model: bar.well.mediaControls ? bar.well.mediaTransport
             : bar.well.webControls ? bar.well.webTransport
             : bar.well.slideTransport
        delegate: AppButton {
            id: transportBtn
            required property string modelData
            readonly property string action: modelData
            readonly property var act: bar.actions[action]

            Layout.fillWidth: true
            Layout.preferredWidth: 0
            Layout.minimumWidth: 0
            Layout.preferredHeight: 38
            size: "command"
            label: act.label
            iconSource: act.glyph.length ? Icons.url(act.glyph, ink) : ""
            iconAfter: transportBtn.action === "next"
            closeUp: bar.squeezed
            readonly property bool stackToggle: transportBtn.action === "blank"
                                                || transportBtn.action === "freeze"
            primary: !transportBtn.stackToggle && transportBtn.action !== "clear"
            toggled: {
                if (transportBtn.action === "blank")
                    return bar.well.blanked
                const stack = bar.well.stackEntry
                return transportBtn.action === "freeze" && !!(stack && stack.frozen)
            }
            toggledKind: transportBtn.stackToggle ? transportBtn.action : ""
            // Previous goes back a page: there is one only after a link.
            // Blank needs something on the well's side, Freeze a live stack
            // (or a frozen one, taken off the air, to let go), and Clear
            // something cued.
            enabled: bar.well.ready
                     && (transportBtn.action !== "webBack" || bar.well.view.webCanGoBack)
                     && (transportBtn.action !== "blank" || bar.well.canBlank)
                     && (transportBtn.action !== "freeze"
                         || !!(bar.well.stackEntry
                               && (bar.well.stackEntry.live || bar.well.stackEntry.frozen)))
                     && (transportBtn.action !== "clear" || bar.well.view.occupied)
            objectName: "transport_" + transportBtn.action
            onPressed: bar.well.interacted()
            onClicked: act.run()
        }
    }
}
