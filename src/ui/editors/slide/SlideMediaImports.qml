import QtQuick
import SeventhSlide

// The slide editor's files being brought in: what each import under way is
// for, and the files that have come while typing or a drag on the stage is
// under way, which wait for it to end. SlideEditState starts an import and
// uses the file; this keeps track of it in between.
//
// A file is used (``arrived``) only while the editor is still on the slide it
// was chosen for. A file for a use that changes the selection waits while
// ``held``.
QtObject {
    id: imports

    property SessionFacade session
    property SlideEditSession edit
    /// Whether the editor is open.
    property bool active: false
    /// Typing or a drag on the stage is under way: what changes the
    /// selection waits for it to end.
    property bool held: false

    /// The file ``filename`` that ``entry`` (as ``start`` kept it) was for
    /// is in, and may be used now.
    signal arrived(var entry, string filename)
    /// An import failed; ``message`` says why.
    signal failed(string message)

    /// The imports under way, by request id: {use, video, slideId, objectId}.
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
            video: imports.isVideo(use),
            slideId: imports.edit.slides.currentId,
            objectId: objectId
        }
    }

    /// Whether ``entry``'s file waits for ``held`` to end; it is kept then.
    function hold(entry, filename) {
        if (!imports.held)
            return false
        imports.waiting = imports.waiting.concat([{ entry: entry, filename: filename }])
        return true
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
        const names = (result && result.filenames) ? result.filenames : []
        if (names && names.length) {
            // The file is in either way; it is used only if the operator is
            // still on the slide it was chosen for. A Freeform item's own
            // file nothing names goes when the editor closes.
            if (imports.onSlideOf(entry))
                imports.arrived(entry, String(names[0]))
            return
        }
        const errs = (result && result.errors) ? result.errors : []
        imports.failed(errs && errs.length ? String(errs[0])
                       : entry.video ? qsTr("Could not import that video.")
                       : qsTr("Could not import that image."))
    }

    function onSlideOf(entry) {
        return imports.active && imports.edit.slides.currentId === entry.slideId
    }

    onHeldChanged: {
        if (imports.held || !imports.waiting.length)
            return
        const waited = imports.waiting
        imports.waiting = []
        for (let i = 0; i < waited.length; ++i) {
            if (imports.onSlideOf(waited[i].entry))
                imports.arrived(waited[i].entry, waited[i].filename)
        }
    }

    readonly property Connections mediaWatch: Connections {
        target: imports.session ? imports.session.media : null
        function onImportFinished(requestId, result) {
            imports.finish(requestId, result)
        }
    }
}
