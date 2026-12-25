pragma Singleton

import QtQuick

// The kinds of content: what a stack receives, what an output shows, what a
// Library tab holds, what a rundown row is. Every view names and draws a kind
// from this one table. The keys are core's k_stack_type_keys, in that order;
// ``tab`` is the Library tab that holds the kind (LibraryTabs.js's id);
// ``label`` names the kind as a tab or a list does, ``singular`` one of it.
// A kind a media tab browses (MediaBrowser) has ``browser``: its tiles' glyph
// (tile/<glyph>), the words the tab shows, and ``serviceItem`` /
// ``serviceFolder``, the payload kinds a selected entry / folder adds to a
// service.
QtObject {
    id: types

    /// [{key, tab, label, singular, icon, browser}], in the order they are
    /// listed.
    readonly property var items: [
        { key: "song", tab: "songs", label: qsTr("Songs"), singular: qsTr("Song"), icon: "tile/song" },
        { key: "bible", tab: "bibles", label: qsTr("Bibles"), singular: qsTr("Bible"), icon: "bible" },
        {
            key: "freeform", tab: "freeform", label: qsTr("Freeform"), singular: qsTr("Freeform"), icon: "freeform",
            browser: {
                glyph: "freeform",
                searchPlaceholder: qsTr("Search Freeform…"),
                emptyRoot: qsTr("No Freeform items"),
                emptyFolder: qsTr("No Freeform items in this folder"),
                deleteOne: qsTr("Permanently delete this Freeform item from the library?"),
                deleteFolder: qsTr("Delete this folder and all Freeform items inside it?"),
                serviceFolder: "freeform_folder"
            }
        },
        {
            key: "image", tab: "images", label: qsTr("Images"), singular: qsTr("Image"), icon: "image",
            browser: {
                glyph: "image",
                searchPlaceholder: qsTr("Search images…"),
                emptyRoot: qsTr("No images"),
                emptyFolder: qsTr("No images in this folder"),
                deleteOne: qsTr("Permanently delete this image from the library?"),
                deleteFolder: qsTr("Permanently delete this folder and all images inside it from the library?"),
                renameTitle: qsTr("Rename image"),
                importTitle: qsTr("Import images"),
                filterLabel: qsTr("Images"),
                serviceItem: "image",
                serviceFolder: "image_folder"
            }
        },
        {
            key: "video", tab: "videos", label: qsTr("Videos"), singular: qsTr("Video"), icon: "video",
            browser: {
                glyph: "video",
                searchPlaceholder: qsTr("Search videos…"),
                emptyRoot: qsTr("No videos"),
                emptyFolder: qsTr("No videos in this folder"),
                deleteOne: qsTr("Permanently delete this video from the library?"),
                deleteFolder: qsTr("Permanently delete this folder and all videos inside it from the library?"),
                renameTitle: qsTr("Rename video"),
                importTitle: qsTr("Import videos"),
                filterLabel: qsTr("Videos"),
                serviceItem: "video",
                serviceFolder: "video_folder"
            }
        },
        {
            key: "audio", tab: "audio", label: qsTr("Audio"), singular: qsTr("Audio"), icon: "audio",
            browser: {
                glyph: "audio",
                searchPlaceholder: qsTr("Search audio…"),
                emptyRoot: qsTr("No audio"),
                emptyFolder: qsTr("No audio in this folder"),
                deleteOne: qsTr("Permanently delete this audio file from the library?"),
                deleteFolder: qsTr("Permanently delete this folder and all audio inside it from the library?"),
                renameTitle: qsTr("Rename audio file"),
                importTitle: qsTr("Import audio"),
                filterLabel: qsTr("Audio"),
                serviceItem: "audio",
                serviceFolder: "audio_folder"
            }
        },
        {
            key: "web", tab: "browser", label: qsTr("Browser"), singular: qsTr("Web page"), icon: "globe",
            browser: {
                glyph: "web",
                searchPlaceholder: qsTr("Search browser…"),
                emptyRoot: qsTr("No web pages"),
                emptyFolder: qsTr("No web pages in this folder"),
                deleteOne: qsTr("Delete this web page from the library?"),
                deleteFolder: qsTr("Delete this folder and all web pages inside it?"),
                serviceItem: "web",
                serviceFolder: "web_folder"
            }
        },
        { key: "live", tab: "live", label: qsTr("Live"), singular: qsTr("Live source"), icon: "cast" }
    ]

    /// The kind ``key``, or null when it is not one.
    function of(key) {
        return types.items.find(item => item.key === key) ?? null
    }

    /// The kind Library tab ``tab`` holds, or null.
    function ofTab(tab) {
        return types.items.find(item => item.tab === tab) ?? null
    }
}
