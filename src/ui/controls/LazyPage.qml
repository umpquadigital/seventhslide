import QtQuick

// One page of a settings window, over the others: made the first time it
// shows, then kept. ``shown`` says it is the page showing.
LazyLoader {
    id: page

    property bool shown: false

    anchors.fill: parent
    visible: page.shown
    onShownChanged: {
        if (page.shown)
            page.load()
    }
    Component.onCompleted: {
        if (page.shown)
            page.load()
    }
}
