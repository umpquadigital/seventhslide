import QtQuick
import SeventhSlide

// The slide editor's files being brought in, from when SlideEditState starts an
// import until it uses the file.
//
// A file is used (``arrived``) only while the editor is still on the slide it
// was chosen for. A file for a use that changes the selection waits while
// ``held``.
QtObject {
    id: imports

    required property SessionFacade session
    required property SlideEditSession edit
    /// Whether the editor is open.
    property bool active: false
    /// Typing or a drag on the stage is under way: what changes the
    /// selection waits for it to end.
    property bool held: false

    signal arrived(var entry, string filename)
    /// An import failed; ``message`` says why.
    signal failed(string message)

    /// The imports under way, by request id: {use, slideId, objectId}.
    property var pending: ({})
    /// Files in, waiting for ``held`` to end: [{entry, filename}].
    property var waiting: []

    /// Whether a file for ``use`` (as SlideEditState.mediaFileAsked's) is a
    /// video.
    function isVideo(use) {
        return use === "video" || use === "video_file" || use === "background_video"
    }
    /// The property of the selection a file for ``use`` sets; "" when it
    /// makes something new instead.
    function propertyFor(use) {
        switch (use) {
        case "element":
        case "video_file":
            return "filename"
        case "fill":
            return "fill_picture_file"
        case "poster":
            return "video_poster"
        default:
            return ""
        }
    }

    /// Import ``requestId`` is under way, for ``use`` on the current slide
    /// (and object ``objectId``, for a use that sets a property).
    function start(requestId, use, objectId) {
        imports.pending[String(requestId)] = {
            use: String(use),
            slideId: imports.edit.slides.currentId,
            objectId: objectId
        }
    }

    /// ``entry``'s file is in: used now, held, or dropped. A Freeform item's
    /// own file not used goes when the editor closes.
    function deliver(entry, filename) {
        if (!imports.active || imports.edit.slides.currentId !== entry.slideId)
            return
        if (imports.held && !entry.use.startsWith("background_"))
            imports.waiting = imports.waiting.concat([{ entry: entry, filename: filename }])
        else
            imports.arrived(entry, filename)
    }

    /// Nothing under way and nothing waiting: an import that lands later is
    /// not used.
    function clear() {
        imports.pending = {}
        imports.waiting = []
    }

    function finish(requestId, result) {
        const key = String(requestId)
        const entry = imports.pending[key]
        if (!entry)
            return
        delete imports.pending[key]
        if (result.filenames.length)
            imports.deliver(entry, result.filenames[0])
        else
            imports.failed(result.errors.length ? result.errors[0]
                           : imports.isVideo(entry.use) ? qsTr("Could not import that video.")
                           : qsTr("Could not import that image."))
    }

    onHeldChanged: {
        if (imports.held || !imports.waiting.length)
            return
        const waited = imports.waiting
        imports.waiting = []
        for (const file of waited)
            imports.deliver(file.entry, file.filename)
    }

    readonly property Connections mediaWatch: Connections {
        target: imports.session.media
        function onImportFinished(requestId, result) {
            imports.finish(requestId, result)
        }
    }
}
