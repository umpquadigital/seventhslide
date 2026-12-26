import QtQuick
import SeventhSlide
import "../js/InSight.js" as InSight
import "../js/RowLabels.js" as RowLabels

// Single-line text field in a dialog. Callers bind ``text`` to their value and
// write it back from ``edited``, which fires on every keystroke.
//
// The field shows the caller's value, with one exception: a change that the
// caller makes while handling ``edited`` (trimming a name, clamping a port) is
// not pushed back into the text being typed, which would move the caret and
// eat keystrokes. The field shows that value once editing ends. A change from
// anywhere else (a chip, a reload) shows at once, even mid-edit.
//
// ``committed`` fires when editing ends (Enter, or leaving the field) with the
// text as it stands, for callers that save a name once rather than per key.
//
// ``password`` shows dots, even while it is typed.
// ``escapeClearsFocus`` (the song editor, a search) makes Escape leave the
// field so the dialog shell receives the next key, where otherwise Escape goes
// straight to the dialog. ``stepsKeys`` hands Up and Down to ``stepped``
// (-1, 1), for a field that steps through a list under it.
// ``nextKeys`` names characters that emit ``nextTyped`` rather than being
// typed, for one of a row of fields (a date's "/" moves on to the next part).
//
// A text field outside the control kit is one of these, so they have one
// height, one face and one focus edge. The few with a part of their own are
// listed, with why, in tools/text_fields.py.
Rectangle {
    id: field
    property string text: ""
    property string placeholder: ""
    /// The placeholder shows until something is typed, even with the caret in
    /// the field: for one focused as it opens.
    property bool placeholderStays: false
    /// Characters the field takes; the default is TextInput's (no real limit).
    property alias maximumLength: input.maximumLength
    /// A secret: shown as dots, even while it is typed.
    property bool password: false
    /// What a screen reader calls the field: its row's label, or else its
    /// placeholder.
    property string accessibleName: RowLabels.of(field) || field.placeholder
    /// Fixed words at the field's end, not typed (a file's extension).
    property string suffix: ""
    /// Where the words start: past what a field draws before them (SearchField).
    property int leftInset: 9
    /// The room after them: before what a field draws at its end
    /// (SearchFilterField).
    property real rightInset: field.suffix.length ? suffixText.width + 15 : 9
    property int echoMode: field.password ? TextInput.Password : TextInput.Normal
    property bool escapeClearsFocus: false
    /// Up and Down emit ``stepped`` rather than move the caret.
    property bool stepsKeys: false
    /// Characters that emit ``nextTyped`` rather than being typed.
    property string nextKeys: ""
    /// What the field takes (a number's range), as TextInput's.
    property alias validator: input.validator
    property alias inputMethodHints: input.inputMethodHints
    property alias horizontalAlignment: input.horizontalAlignment
    /// Whether the caret is in the field.
    readonly property alias inputFocused: input.activeFocus
    /// What the field holds as it is typed, which may not be the caller's yet.
    readonly property alias typedText: input.text
    signal edited(string value)
    signal committed(string value)
    /// Enter was pressed in the field (and not focus moved away): for a field
    /// whose Enter does something, as a link's looks it up.
    signal submitted(string value)
    /// Escape left the field (``escapeClearsFocus`` only).
    signal escaped()
    /// Up (-1) or Down (1) was pressed (``stepsKeys`` only).
    signal stepped(int by)
    /// Backspace was pressed with nothing typed (not held down from typing).
    signal erasedPast()
    /// One of ``nextKeys`` was typed.
    signal nextTyped()

    // True while ``edited`` runs: a ``text`` change then is the caller's
    // answer to the keystroke, not news.
    property bool _emitting: false

    implicitHeight: Style.controlH
    radius: Style.radiusSmall
    color: input.activeFocus ? Style.fieldFaceFocus : Style.fieldFace
    border.color: input.activeFocus ? Style.focusEdge
                : (fieldHover.hovered ? Style.controlEdgeHover : Style.controlEdge)

    onTextChanged: {
        if (!field._emitting && input.text !== field.text)
            input.text = field.text
    }

    TextInput {
        id: input
        anchors.fill: parent
        anchors.leftMargin: field.leftInset
        anchors.rightMargin: field.rightInset
        verticalAlignment: TextInput.AlignVCenter
        color: Style.text
        font.pixelSize: Style.fontBody
        echoMode: field.echoMode
        selectByMouse: true
        clip: true
        // Tab moves on to the next control, in the modal on top.
        activeFocusOnTab: !Modals.open || Modals.tabReaches(input)
        Accessible.name: field.accessibleName
        Component.onCompleted: text = field.text
        onTextChanged: {
            if (text === field.text)
                return
            field._emitting = true
            try {
                field.edited(text)
            } finally {
                field._emitting = false
            }
        }
        onEditingFinished: field.committed(text)
        onAccepted: field.submitted(text)
        onActiveFocusChanged: {
            if (!activeFocus && text !== field.text)
                text = field.text
            // Brought into view for Tab; a click is already over it.
            if (activeFocus && !fieldHover.hovered)
                InSight.bring(field)
        }
        Keys.onPressed: function (event) {
            if (field.nextKeys.length && event.text.length === 1
                    && field.nextKeys.indexOf(event.text) >= 0) {
                event.accepted = true
                field.nextTyped()
            } else if (event.key === Qt.Key_Backspace && !input.text.length && !event.isAutoRepeat) {
                field.erasedPast()
            }
        }
        Keys.onEscapePressed: function (event) {
            if (!field.escapeClearsFocus) {
                event.accepted = false
                return
            }
            field.clearFocus()
            field.escaped()
        }
        Keys.onUpPressed: function (event) {
            event.accepted = field.stepsKeys
            if (field.stepsKeys)
                field.stepped(-1)
        }
        Keys.onDownPressed: function (event) {
            event.accepted = field.stepsKeys
            if (field.stepsKeys)
                field.stepped(1)
        }
    }
    Text {
        id: suffixText
        anchors.right: parent.right
        anchors.rightMargin: 9
        anchors.verticalCenter: parent.verticalCenter
        text: field.suffix
        color: Style.textCaption
        font.pixelSize: Style.fontBody
        TapHandler {
            onTapped: {
                input.forceActiveFocus()
                input.cursorPosition = input.length
            }
        }
    }
    Text {
        anchors.fill: input
        verticalAlignment: Text.AlignVCenter
        text: field.placeholder
        color: Style.fieldPlaceholder
        font.pixelSize: Style.fontBody
        visible: !input.text.length && (field.placeholderStays || !input.activeFocus)
    }
    // The whole field's, a button fused to its end with it.
    HoverHandler {
        id: fieldHover
    }
    // TextInput sets no cursor of its own.
    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.NoButton
        cursorShape: Qt.IBeamCursor
    }

    /// The caret into the field, without a click.
    function focusInput() { input.forceActiveFocus() }
    function selectAll() { input.selectAll() }
    function clearFocus() {
        input.deselect()
        input.focus = false
    }
}
