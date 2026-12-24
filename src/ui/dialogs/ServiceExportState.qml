import QtQuick
import SeventhSlide

// Service Settings' Export page as it stands: what the service is exported
// as. An export runs at once, not on Save, under the themes the window holds
// (saved or not), and goes on in the background if the window closes; the
// bottom bar shows how far it is. How it ends is told even then: a failure
// always, a success only when something went otherwise than asked.
QtObject {
    id: state

    required property SessionFacade session
    /// The library show: services open in it, and are themed for its outputs.
    readonly property ShowConsole libraryShow: state.session ? state.session.libraryShow : null
    /// The service exported, by its uid, and the per-output themes it is
    /// exported with.
    property string serviceUid: ""
    property var themeMap: ({})
    /// The service's title: what the ZIP file is named for.
    property string serviceName: ""

    /// What the service is exported as: "package" (the whole service, for
    /// another library) or "images" (its slides as PNG files). Both are one
    /// ZIP file. It and ``outputId`` stay as picked from one service to the
    /// next.
    property string kind: "package"
    /// For "images": the output whose slides are exported; "" for every
    /// output, each in a folder of its own.
    property string outputId: ""

    /// The exports started here that have not reported: request id to the
    /// kind each was started as (``kind`` may have changed since).
    property var _requests: ({})

    /// An export failed: ``text`` says why.
    signal failureAsked(string text)
    /// An export finished, but not all as asked: ``text`` says what (a
    /// picture not on this computer, a row a package could not carry, items
    /// with no slides left out of images).
    signal notesAsked(string text)

    /// Where the save dialog starts: a ZIP file named for the service, in
    /// the folder the last export went to.
    function suggestedFile() {
        return state.session ? state.session.exporter.suggestedFile(state.serviceName) : ""
    }

    /// Export the service as ``kind`` into ``file`` (a ZIP): its slides as
    /// images, as ``outputId`` shows them; or the whole service as a package
    /// (its rundown, its songs, Bible passages and Freeform items as a
    /// Freeform file, and its pictures, videos and audio).
    function exportTo(file) {
        if (!state.session || !state.serviceUid.length)
            return
        const exporter = state.session.exporter
        const serviceId = state.session.library.serviceIdFor(state.serviceUid)
        const requestId = state.kind === "images"
            ? exporter.exportServiceImages(serviceId, state.themeMap, state.outputId, file)
            : exporter.exportServicePackage(serviceId, state.themeMap, file)
        const requests = Object.assign({}, state._requests)
        requests[requestId] = state.kind
        state._requests = requests
    }

    /// What a finished export of ``kind`` has to say beyond that it is done,
    /// a line each; "" when nothing. A package names each row it left out in
    /// its notes; images leave out what has no slides, counted here.
    function notesOf(kind, result) {
        const notes = result.notes ? result.notes.slice() : []
        if (kind === "images" && result.skipped > 0)
            notes.push(qsTr("%n item(s) with no slides (video, audio, web pages, live sources) "
                            + "left out.", "", result.skipped))
        return notes.join("\n")
    }

    readonly property Connections _finished: Connections {
        target: state.session ? state.session.exporter : null
        function onExportFinished(requestId, result) {
            if (!(requestId in state._requests))
                return
            const kind = state._requests[requestId]
            const requests = Object.assign({}, state._requests)
            delete requests[requestId]
            state._requests = requests
            if (!result.ok) {
                state.failureAsked(result.errors.join("\n"))
                return
            }
            const notes = state.notesOf(kind, result)
            if (notes.length > 0)
                state.notesAsked(notes)
        }
    }
}
