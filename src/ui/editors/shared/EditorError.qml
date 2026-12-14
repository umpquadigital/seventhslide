import QtQuick

// Why an editor's last edit was refused, as every editor shows it: in its
// footer (WindowShell's; the slide editor's own bar; the Fields card's foot),
// until the next edit that goes through. No timer clears it.
//
// An edit that answers (a session's command, "" or why it refused) goes
// through ``report``. An editor whose edits are its own until Save (the song
// editor, the output's General page) gives ``form``, what Save would write:
// an edit changes it, and that clears the error. What counts is the form once
// the edit is done: one that passes through other values on the way (a verse
// picked, its words moving to the editor) and comes back is no edit.
//
//   readonly property EditorError error: EditorError { form: state.savedForm() }
//   function addVerse() { ... if (n < 0) { state.error.report(why); return } ... }
QtObject {
    id: error

    /// The refusal shown; "" while there is none.
    readonly property string text: error._text
    /// What the editor would save, as text; its change clears the error.
    property string form

    property string _text: ""
    /// ``form`` as the refusal was reported.
    property string _formAtReport: ""

    /// An edit's answer: a refusal shows, and "" clears what showed. True
    /// when the edit went through.
    function report(err) {
        error._text = String(err || "")
        error._formAtReport = error.form
        return !error._text.length
    }

    function clear() {
        error._text = ""
    }

    function _formSettled() {
        if (error.form !== error._formAtReport)
            error.clear()
    }

    onFormChanged: {
        if (error._text.length)
            Qt.callLater(error._formSettled)
    }
}
