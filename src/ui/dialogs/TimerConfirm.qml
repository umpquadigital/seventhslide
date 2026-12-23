import QtQuick
import SeventhSlide

// The question a TimerTable asks before a timer is renamed or deleted. It is
// the window's, as its other confirms are, and does what it is handed once it
// is accepted.
AppDialog {
    id: confirm
    objectName: "timerConfirm"

    /// It asks about a delete, not a rename.
    property bool deleting: false
    property var _act: null

    /// Ask ``question``, and run ``act`` on a yes.
    function askThen(deleting, question, act) {
        confirm.deleting = deleting
        confirm._act = act
        confirm.ask(question)
    }

    title: confirm.deleting ? qsTr("Delete timer") : qsTr("Rename timer")
    acceptLabel: confirm.deleting ? qsTr("Delete") : qsTr("Rename")
    danger: confirm.deleting
    onAccepted: {
        const act = confirm._act
        act()
    }
}
