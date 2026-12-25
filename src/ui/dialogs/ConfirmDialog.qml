import QtQuick
import SeventhSlide

// A window's plain yes-or-no questions, asked with one card: each brings its
// title, its button and what a yes does.
AppDialog {
    id: confirm

    property var _act: null

    /// Ask ``question`` under ``title``, and run ``act`` on a yes, the button
    /// that says ``acceptLabel``. ``danger``: a yes destroys something.
    function askThen(title, acceptLabel, danger, question, act) {
        confirm.title = title
        confirm.acceptLabel = acceptLabel
        confirm.danger = danger
        confirm._act = act
        confirm.ask(question)
    }

    onAccepted: {
        const act = confirm._act
        act()
    }
}
