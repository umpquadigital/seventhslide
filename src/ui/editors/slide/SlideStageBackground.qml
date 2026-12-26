import QtQuick
import SeventhSlide

// What is behind a Freeform slide's objects on the stage: its colour, its
// picture, or a still of its video. A theme's is in its draft.
Item {
    id: back
    required property SlideEditState dialog
    readonly property SessionFacade session: back.dialog.session
    readonly property var fill: back.dialog.isFreeform ? back.dialog.edit.slides.background : ({})
    readonly property size pixels: Qt.size(Math.max(1, Math.round(width * Screen.devicePixelRatio)),
                                           Math.max(1, Math.round(height * Screen.devicePixelRatio)))

    Rectangle {
        anchors.fill: parent
        visible: back.fill.kind === "color"
        color: visible ? String(back.fill.color) : "transparent"
    }
    // The slide's picture, read off the window's thread at the size it
    // shows. While the next one loads, the last stays if it is the
    // same picture (the stage resized), and none shows if it is
    // another, so a slide never shows the one before it.
    Image {
        id: picture
        objectName: "stageBackgroundImage"
        readonly property string name: back.fill.kind === "image" ? String(back.fill.image || "") : ""
        /// The picture shown when the image last loaded.
        property string shownName: ""
        function commit() {
            if (picture.status === Image.Ready)
                picture.shownName = picture.name
        }
        anchors.fill: parent
        visible: name.length > 0 && (status === Image.Ready || shownName === name)
        source: name.length > 0 && width > 0
                ? back.session.media.mediaFileUrl(MediaKind.Image, name, back.session.media.filesRevision) : ""
        sourceSize: back.pixels
        asynchronous: true
        retainWhileLoading: true
        fillMode: Image.PreserveAspectCrop
        mipmap: true
        onStatusChanged: commit()
        // A picture already in the cache is ready at once, with no
        // change of status to say so.
        onSourceChanged: Qt.callLater(picture.commit)
    }
    // A video background shows its still on the stage.
    Image {
        anchors.fill: parent
        visible: back.fill.kind === "video" && String(back.fill.video || "").length > 0
        source: visible ? back.session.media.mediaThumbUrl(MediaKind.Video, back.fill.video,
                                                           back.session.media.filesRevision) : ""
        sourceSize: back.pixels
        asynchronous: true
        fillMode: Image.PreserveAspectCrop
    }
    PicturePlaceholder {
        anchors.fill: parent
        session: back.session
        wanted: back.fill.kind === "image"
        filename: String(back.fill.image || "")
    }
}
