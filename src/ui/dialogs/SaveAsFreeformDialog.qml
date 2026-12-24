import SeventhSlide

// Save as Freeform: snapshot a library song, a Bible passage or images.
AppPromptDialog {
    id: root

    required property SessionFacade session
    /// Library song to snapshot; negative unless a song conversion is armed.
    property int songId: -1
    /// Browse-selection verse range; both zero unless a Bible conversion is armed.
    property int bibleVerseStart: 0
    property int bibleVerseEnd: 0
    /// Images and image folders; both empty unless an image conversion is armed.
    property var imageFiles: []
    property var imageFolders: []

    /// The save failed; ``message`` says why. This prompt has closed by then,
    /// so the owner shows it.
    signal failed(string message)

    title: qsTr("Save as Freeform")
    label: qsTr("Name")
    acceptLabel: qsTr("Create")

    function prepareSong(id) {
        root.prepare(id, 0, 0, [], [])
    }

    function prepareBible(verseStart, verseEnd) {
        root.prepare(-1, verseStart, verseEnd, [], [])
    }

    function prepareImages(files, folders) {
        root.prepare(-1, 0, 0, files, folders)
    }

    /// Arm one conversion, and no other.
    function prepare(song, verseStart, verseEnd, files, folders) {
        root.songId = song
        root.bibleVerseStart = verseStart
        root.bibleVerseEnd = verseEnd
        root.imageFiles = files
        root.imageFolders = folders
    }

    onAccepted: {
        if (!root.session)
            return
        let result
        if (root.songId >= 0)
            result = root.session.saveSongAsFreeform(root.songId, root.value)
        else if (root.bibleVerseStart > 0)
            result = root.session.saveBibleAsFreeform(root.bibleVerseStart,
                                                      root.bibleVerseEnd, root.value)
        else if (root.imageFiles.length || root.imageFolders.length)
            result = root.session.saveImagesAsFreeform(root.imageFiles, root.imageFolders, root.value)
        else
            return
        if (result && result.error && result.error.length)
            root.failed(result.error)
    }
}
