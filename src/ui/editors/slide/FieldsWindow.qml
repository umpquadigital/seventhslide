pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SeventhSlide

// The Fields window: the document's fields in a table (name, value, where
// used), Delete and New under it. A text box being typed into gets a + per
// row, which puts the field's token at the caret (its split arrow offers the
// form that hides the line when the field is empty), and From selection,
// which makes a field of the text selected and puts its token in its place.
// Verse lists the tokens for the verse playing, which are not fields; nor is
// the organization's name, which has its own button.
// A theme has no fields of its own: the same window lists the tokens filled in
// as it plays, name only, with the same + column; a songbook's tokens come
// once for each book in the library (``tune:Hymnal``).
Item {
    id: root
    required property SlideEditState dialog
    /// The stage, for the caret.
    required property SlideStage stage
    readonly property SlideEditSession edit: root.dialog.edit
    readonly property bool open: card.open
    /// A theme: its tokens, read-only.
    readonly property bool tokensOnly: root.dialog.isTheme
    property string selectedName: ""
    /// Why the last field edit was refused, under the table until a field
    /// edit goes through.
    readonly property EditorError error: EditorError {
        id: fieldsError
    }
    readonly property alias errorText: fieldsError.text

    function show() {
        root.error.clear()
        card.open = true
    }
    function hide() { card.open = false }
    /// A field edit's answer: "" clears the error, else it shows.
    function report(err) {
        return root.error.report(err)
    }
    /// Rename the field ``from``, or delete it when ``to`` is "": whether it went
    /// through. It rewrites the words that use the field, so a box typed in is
    /// kept first, and read again with the same words selected.
    function changeField(from, to) {
        const fields = root.edit.fields
        const typing = root.typing
        // The words before each end of the selection.
        let before = [root.dialog.editSelStart, root.dialog.editSelEnd].map(
                at => root.dialog.textEditDraft.slice(0, at))
        if (typing)
            root.dialog.commitEditLines()
        const done = root.report(to.length ? fields.rename(from, to) : fields.remove(from))
        if (done) {
            for (const hide of [false, true])
                before = before.map(words => words.split(fields.tokenFor(from, hide))
                                                  .join(to.length ? fields.tokenFor(to, hide) : ""))
        }
        if (typing) {
            root.dialog.beginTextEdit(root.dialog.sel)
            // Once the words drawn again are in.
            Qt.callLater(() => root.stage.selectWords(before[0].length, before[1].length))
        }
        return done
    }
    /// ``{name}`` at the caret of the box being typed into; ``hide`` makes it
    /// ``{-name}``, the form that hides its line when the field is empty.
    function insertToken(name, hide) {
        if (!root.typing)
            return
        root.stage.insertAtCaret(root.edit.fields.tokenFor(name, hide))
    }
    readonly property bool typing: root.dialog.textEditing
    readonly property bool hasTextSelection: root.typing
                                             && String(root.stage.selectedText() || "").length > 0
                                             && root.dialog.editSelTick >= 0
    /// A theme's tokens as the table's rows: with each songbook's own, for
    /// the books the library's songs are in, read again as the window opens.
    readonly property var tokenRows: {
        if (!root.tokensOnly || !card.open)
            return []
        return root.edit.fields.tokenNames(root.dialog.themeContext,
                                           root.dialog.session.library.songs.songbookNames()).map(
                    name => ({ name: name, value: "" }))
    }

    // The insert arrow's menu, for the row or the button that opened it.
    AppMenu {
        id: insertMenu
        property string forName: ""
        alignRight: true
        MenuItemRow {
            label: qsTr("Insert")
            onTriggered: { insertMenu.close(); root.insertToken(insertMenu.forName, false) }
        }
        MenuItemRow {
            objectName: "fieldsInsertHidden"
            label: qsTr("Insert, hiding the line when empty")
            onTriggered: { insertMenu.close(); root.insertToken(insertMenu.forName, true) }
        }
    }

    // The verse tokens, each with what it reads on a song's first verse.
    AppMenu {
        id: verseMenu
        anchorItem: verseButton
        Repeater {
            model: root.tokensOnly ? [] : root.edit.fields.verseTokens()
            delegate: MenuItemRow {
                required property var modelData
                label: String(modelData.name)
                shortcut: String(modelData.example)
                onTriggered: { verseMenu.close(); root.insertToken(modelData.name, false) }
            }
        }
        MenuItemRow {
            objectName: "fieldsNextVerseHidden"
            label: qsTr("next-verse, hiding the line on the last verse")
            onTriggered: { verseMenu.close(); root.insertToken("next-verse", true) }
        }
    }

    AppDialog {
        id: card
        title: qsTr("Fields")
        acknowledge: true
        cardWidth: Style.modalWidestW
        maxCardHeight: 520

        /// Close, Escape or a click outside: what is being typed is taken
        /// first, and refused, it keeps the card open to say why.
        function close() {
            root.error.clear()
            card.forceActiveFocus()
            if (!root.errorText.length)
                card.open = false
        }

        RowLayout {
            Layout.fillWidth: true
            visible: !root.tokensOnly
            spacing: 8
            AppButton {
                objectName: "fieldsFromSelection"
                size: "compact"
                iconSource: Icons.url("braces", ink, 2)
                label: qsTr("From selection")
                enabled: root.hasTextSelection
                onClicked: {
                    const text = String(root.stage.selectedText() || "")
                    if (!text.length)
                        return
                    // The token goes in first, while the selection is live:
                    // the field's edits reload the box's words from the
                    // draft, which then carries it. (A fresh name is always
                    // taken.)
                    const name = root.edit.fields.freshName()
                    root.stage.replaceSelection(root.edit.fields.tokenFor(name))
                    if (!root.report(root.edit.fields.add(name)))
                        return
                    root.report(root.edit.fields.set(name, text))
                    root.selectedName = name
                }
            }
            AppButton {
                id: verseButton
                objectName: "fieldsVerse"
                size: "compact"
                iconSource: Icons.url("indicator", ink, 2)
                label: qsTr("Verse")
                menuOpen: verseMenu.visible
                enabled: root.typing
                onClicked: verseMenu.toggle()
            }
            AppButton {
                id: organizationButton
                objectName: "fieldsOrganization"
                size: "compact"
                label: qsTr("Organization name")
                splitMenu: true
                menuOpen: insertMenu.visible && insertMenu.anchorItem === organizationButton
                enabled: root.typing
                onClicked: root.insertToken("organization-name", false)
                onMenuClicked: {
                    insertMenu.forName = "organization-name"
                    insertMenu.anchorItem = organizationButton
                    insertMenu.openAt()
                }
            }
            Item { Layout.fillWidth: true }
            AppButton {
                objectName: "fieldsDelete"
                hint: qsTr("Delete field")
                size: "compact"
                iconSource: Icons.url("trash", ink, 2)
                enabled: root.selectedName.length > 0
                onClicked: {
                    if (root.changeField(root.selectedName, ""))
                        root.selectedName = ""
                }
            }
            AppButton {
                objectName: "fieldsNew"
                size: "compact"
                primary: true
                iconSource: Icons.url("plus", ink, 2)
                label: qsTr("New")
                onClicked: {
                    const name = root.edit.fields.freshName()
                    if (root.report(root.edit.fields.add(name)))
                        root.selectedName = name
                }
            }
        }
        Rectangle {
            id: well
            Layout.fillWidth: true
            Layout.fillHeight: true
            implicitHeight: 300
            radius: Style.radiusLarge
            color: Style.wellBg
            border.color: Style.wellEdge
            clip: true

            readonly property int nameW: 150
            readonly property int usedW: root.tokensOnly ? 0 : 80
            readonly property int plusW: 60
            readonly property int valueW: root.tokensOnly ? 0 : width - 2 - 10 - nameW - usedW - plusW

            Rectangle {
                id: head
                x: 1
                y: 1
                width: parent.width - 2
                height: 30
                color: Style.wellHead
                Row {
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    Text { width: root.tokensOnly ? head.width - 10 - well.plusW : well.nameW; anchors.verticalCenter: parent.verticalCenter; text: qsTr("Name"); color: Style.textSoft; font.pixelSize: Style.fontBody; font.bold: true }
                    Text { visible: !root.tokensOnly; width: well.valueW; anchors.verticalCenter: parent.verticalCenter; text: qsTr("Value"); color: Style.textSoft; font.pixelSize: Style.fontBody; font.bold: true }
                    Text { visible: !root.tokensOnly; width: well.usedW; anchors.verticalCenter: parent.verticalCenter; text: qsTr("Used"); color: Style.textSoft; font.pixelSize: Style.fontBody; font.bold: true }
                    Text { width: well.plusW; anchors.verticalCenter: parent.verticalCenter; text: qsTr("Insert"); color: Style.textSoft; font.pixelSize: Style.fontBody; font.bold: true }
                }
                EdgeRule {}
            }

            ListView {
                id: list
                objectName: "fieldsList"
                anchors.fill: parent
                anchors.topMargin: head.height + 5
                anchors.leftMargin: 5
                anchors.rightMargin: 5
                anchors.bottomMargin: 5
                spacing: 3
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: AppScrollBar {}
                model: root.tokensOnly ? root.tokenRows
                                       : (root.edit.active ? root.edit.fields.list : null)
                delegate: Rectangle {
                    id: fieldRow
                    required property int index
                    required property string name
                    required property string value
                    readonly property bool selected: !root.tokensOnly && root.selectedName === fieldRow.name
                    // Follows the document, which usage() alone does not.
                    readonly property int uses: root.edit.revision >= 0 && !root.tokensOnly
                                                ? root.edit.fields.usage(fieldRow.name) : 0
                    width: list.width - Style.scrollGutter(list)
                    height: 38
                    radius: Style.radiusSmall
                    color: fieldRow.selected ? Style.panelRowSel : Style.groupBg
                    MouseArea {
                        anchors.fill: parent
                        onPressed: function (mouse) {
                            if (!root.tokensOnly)
                                root.selectedName = fieldRow.name
                            mouse.accepted = false
                        }
                    }
                    Row {
                        anchors.fill: parent
                        anchors.leftMargin: 9
                        // A field's name is typed; a token's is read.
                        DialogField {
                            objectName: "fieldName"
                            accessibleName: qsTr("Name")
                            visible: !root.tokensOnly
                            width: well.nameW - 8
                            anchors.verticalCenter: parent.verticalCenter
                            text: fieldRow.name
                            onCommitted: function (v) {
                                const to = root.edit.fields.sanitize(v)
                                const from = fieldRow.name
                                if (!to.length || to === from)
                                    return
                                if (root.changeField(from, to))
                                    root.selectedName = to
                            }
                        }
                        Text {
                            objectName: "tokenName"
                            visible: root.tokensOnly
                            width: fieldRow.width - 6 - well.plusW
                            anchors.verticalCenter: parent.verticalCenter
                            leftPadding: 4
                            text: fieldRow.name
                            textFormat: Text.PlainText
                            color: Style.text
                            font.pixelSize: Style.fontBody
                            elide: Text.ElideRight
                        }
                        Item { visible: !root.tokensOnly; width: 8; height: 1 }
                        DialogField {
                            objectName: "fieldValue"
                            accessibleName: qsTr("%1, value").arg(fieldRow.name)
                            visible: !root.tokensOnly
                            width: well.valueW - 8
                            anchors.verticalCenter: parent.verticalCenter
                            text: fieldRow.value
                            onCommitted: function (v) {
                                if (v !== fieldRow.value)
                                    root.report(root.edit.fields.set(fieldRow.name, v))
                            }
                        }
                        Item {
                            visible: !root.tokensOnly
                            width: well.usedW
                            height: parent.height
                            Text {
                                visible: fieldRow.uses > 0
                                anchors.verticalCenter: parent.verticalCenter
                                x: 2
                                text: String(fieldRow.uses)
                                color: Style.textFaint
                                font.pixelSize: Style.fontSmall
                            }
                            StatusBadge {
                                visible: fieldRow.uses <= 0
                                anchors.verticalCenter: parent.verticalCenter
                                x: 2
                                capitals: false
                                text: qsTr("Not used")
                            }
                        }
                        AppButton {
                            id: insertButton
                            objectName: "fieldInsert"
                            hint: qsTr("Insert")
                            anchors.verticalCenter: parent.verticalCenter
                            size: "compact"
                            splitMenu: true
                            menuOpen: insertMenu.visible && insertMenu.forName === fieldRow.name
                            iconSource: Icons.url("plus", ink, 2)
                            enabled: root.typing
                            onClicked: root.insertToken(fieldRow.name, false)
                            onMenuClicked: {
                                insertMenu.forName = fieldRow.name
                                insertMenu.anchorItem = insertButton
                                insertMenu.openAt()
                            }
                        }
                    }
                }
                EmptyListNote {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.margins: 20
                    visible: list.count === 0
                    title: qsTr("No fields yet")
                    hint: qsTr("New makes one; its token goes wherever its value should show.")
                }
            }
        }

        Text {
            Layout.fillWidth: true
            visible: root.errorText.length > 0
            wrapMode: Text.WordWrap
            text: root.errorText
            color: Style.btnDangerInk
            font.pixelSize: Style.fontSmall
        }

    }
}
