import QtQuick
import SeventhSlide
import "../js/InSight.js" as InSight
import "../js/RowLabels.js" as RowLabels

// A number with a + and - at its right (``stepper``), and a quiet label
// before it: the slide editor's ribbon and sidebar, and a form's (an audio
// fade's length, FadeRows). Enter or leaving the field commits; the
// value is clamped to ``minValue`` / ``maxValue``. ``unit`` follows the number
// ("px", "%"). With ``displayScale`` the field shows ``value * displayScale``
// to ``decimals`` places (milliseconds as seconds) and commits in the value's
// own unit; ``trimZeros`` drops the zeros that end it ("1.5 s", not "1.50 s").
//
// In a dialog's form: ``live`` commits each number as it is typed, so a Save
// clicked straight after typing has it; ``allowEmpty`` lets the field stand
// empty (``empty``, showing ``placeholder``), and emptying it emits
// ``cleared``. A step from empty starts at ``value``. Enter emits
// ``submitted``; ``tabFocus`` puts the field in the form's Tab order.
Row {
    id: field
    property string label: ""
    property real value: 0
    property real step: 1
    property bool isFloat: false
    property var minValue: null
    property var maxValue: null
    property int fieldWidth: 64
    property string unit: ""
    /// What the field shows of the value, and to how many places.
    property real displayScale: 1
    property int decimals: 0
    /// The + and - beside the number; off, just the number.
    property bool stepper: true
    /// In the sidebar: the shorter control height.
    property bool compact: false
    property bool trimZeros: false
    property bool live: false
    property bool allowEmpty: false
    /// Nothing of its own: the field shows ``placeholder`` (``allowEmpty``).
    property bool empty: false
    property string placeholder: ""
    property bool tabFocus: false
    /// What a screen reader calls the field: its row's label, then its own.
    property string accessibleName: [RowLabels.of(field), field.label].filter(words => words.length).join(" ")
    readonly property alias text: input.text
    /// A number is typed that is not ``value`` yet: leaving the field commits it.
    readonly property bool uncommitted: {
        const n = input.text === field.shown() ? NaN : field.parseValue(input.text)
        return !isNaN(n) && field.held(n) !== field.value
    }
    signal commit(real n)
    signal cleared()
    signal submitted()

    // Changed elsewhere (an undo) while the caret is here, the new number shows.
    // In a ``live`` field it is the typing that changes it.
    onValueChanged: {
        if (input.activeFocus && !field.live)
            input.text = field.shown()
    }

    spacing: 6
    height: field.compact ? Style.btnCompactH : Style.ribbonH
    opacity: enabled ? 1 : Style.offOpacity

    function formatValue(n) {
        let s = field.displayScale !== 1 ? (n * field.displayScale).toFixed(field.decimals)
                : field.isFloat ? String(Math.round(n * 1000) / 1000) : String(Math.round(n))
        if (field.trimZeros && s.indexOf(".") >= 0)
            s = s.replace(/\.?0+$/, "")
        return field.unit.length ? s + " " + field.unit : s
    }
    /// What the field shows when nothing is typed in it.
    function shown() {
        return field.allowEmpty && field.empty ? "" : field.formatValue(field.value)
    }
    /// Whether ``text`` holds nothing but the unit.
    function isBlank(text) {
        return !String(text).replace(field.unit, "").trim().length
    }
    function parseValue(text) {
        const v = String(text).replace(field.unit, "").trim()
        if (field.displayScale !== 1)
            return parseFloat(v) / field.displayScale
        return field.isFloat ? parseFloat(v) : parseInt(v, 10)
    }
    /// ``n`` as the field commits it: within its limits, and rounded.
    function held(n) {
        if (field.minValue !== null && n < field.minValue)
            n = field.minValue
        if (field.maxValue !== null && n > field.maxValue)
            n = field.maxValue
        return field.isFloat ? Math.round(n * 1000) / 1000 : Math.round(n)
    }
    /// ``keepText``: as typed (``live``), the text is left as it is.
    function commitValue(n, keepText) {
        if (isNaN(n))
            return
        field.commit(field.held(n))
        if (input.activeFocus && !keepText)
            input.text = field.shown()
    }
    /// ``n`` steps on: from the number typed, when it is not committed yet.
    function stepBy(n) {
        const typed = !field.live && input.activeFocus && input.text !== field.shown()
                    ? field.parseValue(input.text) : NaN
        field.commitValue((isNaN(typed) ? field.value : typed) + n * field.step)
    }
    /// Test seam: the caret into the field, without a click.
    function focusInput() { input.forceActiveFocus() }

    /// The + or the -, with a rule down its left.
    component StepButton: Rectangle {
        id: button
        property alias sign: words.text
        signal stepped()

        width: parent.width
        Accessible.role: Accessible.Button
        Accessible.focusable: false
        Accessible.onPressAction: {
            if (button.enabled)
                button.stepped()
        }
        color: area.containsMouse ? Style.stepperBgHover : "transparent"
        Rectangle { width: 1; height: parent.height; color: Style.controlEdge }
        BadgeText {
            id: words
            anchors.centerIn: parent
            color: Style.chevronInk
            font.pixelSize: Style.fontMicro
        }
        ClickArea {
            id: area
            enabled: button.enabled
            onClicked: button.stepped()
        }
    }

    Text {
        visible: field.label.length > 0
        anchors.verticalCenter: parent.verticalCenter
        text: field.label
        color: Style.textCaption
        font.pixelSize: field.compact ? Style.fontSmall : Style.ribbonCaption
    }
    Rectangle {
        width: field.fieldWidth
        height: field.height
        radius: Style.radiusSmall
        color: input.activeFocus ? Style.fieldFaceFocus : Style.fieldFace
        border.color: input.activeFocus ? Style.focusEdge
                    : (hover.containsMouse ? Style.controlEdgeHover : Style.controlEdge)
        clip: true

        TextInput {
            id: input
            anchors.left: parent.left
            anchors.right: field.stepper ? spinner.left : parent.right
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.leftMargin: 9
            verticalAlignment: TextInput.AlignVCenter
            color: Style.text
            font.pixelSize: field.compact ? Style.fontBody : Style.ribbonFont
            activeFocusOnTab: field.tabFocus && (!Modals.open || Modals.tabReaches(input))
            Accessible.name: field.accessibleName
            Binding on text {
                when: !input.activeFocus
                value: field.shown()
                restoreMode: Binding.RestoreNone
            }
            onTextChanged: {
                if (!field.live || !input.activeFocus)
                    return
                if (field.allowEmpty && field.isBlank(text))
                    field.cleared()
                else
                    field.commitValue(field.parseValue(text), true)
            }
            // Brought into view and selected for Tab; a click is already over it.
            onActiveFocusChanged: {
                if (activeFocus && !hover.containsMouse) {
                    InSight.bring(field)
                    input.selectAll()
                }
            }
            onEditingFinished: {
                // Leaving a field untouched writes nothing: what it shows
                // may be another object's by then.
                if (text === field.shown())
                    return
                if (field.allowEmpty && field.isBlank(text)) {
                    field.cleared()
                    return
                }
                const n = field.parseValue(text)
                if (isNaN(n)) {
                    text = field.shown()
                    return
                }
                field.commitValue(n)
            }
            // Enter commits and gives the keys back to the editor.
            Keys.onReturnPressed: {
                field.forceActiveFocus()
                field.submitted()
            }
            Keys.onEnterPressed: {
                field.forceActiveFocus()
                field.submitted()
            }
            Keys.onUpPressed: field.stepBy(1)
            Keys.onDownPressed: field.stepBy(-1)
        }
        Text {
            anchors.left: input.left
            anchors.right: input.right
            anchors.verticalCenter: parent.verticalCenter
            visible: field.placeholder.length > 0 && !input.text.length && !input.activeFocus
            elide: Text.ElideRight
            text: field.placeholder
            color: Style.fieldPlaceholder
            font.pixelSize: input.font.pixelSize
        }
        MouseArea {
            id: hover
            anchors.fill: parent
            hoverEnabled: true
            acceptedButtons: Qt.NoButton
            cursorShape: Qt.IBeamCursor
        }
        Column {
            id: spinner
            visible: field.stepper
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.topMargin: 1
            anchors.bottomMargin: 1
            anchors.rightMargin: 1
            width: field.compact ? 15 : Style.ribbonStepW
            StepButton {
                objectName: "stepUp"
                Accessible.name: qsTr("More")
                height: Math.floor(parent.height / 2)
                sign: "+"
                onStepped: field.stepBy(1)
            }
            StepButton {
                objectName: "stepDown"
                Accessible.name: qsTr("Less")
                height: Math.ceil(parent.height / 2)
                sign: "\u2212"
                onStepped: field.stepBy(-1)
                Rectangle { width: parent.width; height: 1; color: Style.controlEdge }
            }
        }
    }
}
