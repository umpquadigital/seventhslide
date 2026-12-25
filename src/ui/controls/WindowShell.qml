pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import SeventhSlide

// The frame every window shares (Settings, Output, the song editor,
// Services): a title bar with the window's name, a rail of pages on the
// left, the page itself, and a footer bar with Cancel and Save. The window's
// scrim, keys and confirms stay with the window; this is only the box, in the
// window's middle. The window sizes it.
//
// ``pages`` are { id, label, icon, count } (icon: an Icons glyph; count,
// when given, sits at the right) or { heading } for a quiet label between
// groups of pages; none, no rail. A long rail scrolls.
// The window owns which page shows: bind ``page`` and switch on
// ``pageActivated``. What is declared inside is the page area, inset by the
// page padding.
Rectangle {
    id: shell

    property string title: ""
    property var pages: []
    property string page: ""
    signal pageActivated(string id)

    /// A quiet note at the footer's left (why a computer's role can't be changed).
    property string note: ""
    /// Why Save was refused; shown in place of the note.
    property string errorText: ""
    property string acceptLabel: qsTr("Save")
    property bool acceptEnabled: true
    /// A lone Close (a page whose changes apply as they are made); it emits
    /// ``canceled``.
    property bool closeOnly: false
    /// An editor's window: Ctrl+S is its Save while the keys are in this
    /// item (FooterButtons.saveKeyScope); null, no key.
    property Item saveKeyScope: null
    /// Save was pressed, and the field being typed in is about to commit: the
    /// window clears an error it shows, so one that field has now stays.
    signal accepting()
    signal accepted()
    signal canceled()

    /// Save: leave the field being typed in, so it commits what it holds (a
    /// field commits as its focus leaves), then ``accepted``. Refused, a
    /// button the keyboard pressed has the keys again.
    function accept() {
        const button = shell.Window.activeFocusItem as AppButton
        shell.accepting()
        shell.forceActiveFocus()
        shell.accepted()
        if (button && button.enabled && shell.Window.activeFocusItem === shell)
            button.forceActiveFocus(Qt.TabFocusReason)
    }

    default property alias content: body.data
    /// The page area, for layers that place things in its coordinates.
    readonly property alias body: body

    // A page in the rail, or a heading between groups of them.
    component RailItem: Rectangle {
        id: railItem
        required property var modelData
        /// The page showing: the shell's.
        property string current: ""
        signal activated(string id)
        readonly property bool heading: modelData.heading !== undefined
        readonly property bool on: !heading && modelData.id === railItem.current
        readonly property bool counted: !heading && modelData.count !== undefined

        function activate() {
            if (!railItem.heading && !railItem.on)
                railItem.activated(railItem.modelData.id)
        }

        Accessible.role: railItem.heading ? Accessible.StaticText : Accessible.PageTab
        Accessible.name: railItem.heading ? railItem.modelData.heading : railItem.modelData.label
        Accessible.selectable: !railItem.heading
        Accessible.selected: railItem.on
        Accessible.focusable: railItem.activeFocusOnTab
        Accessible.onPressAction: railItem.activate()
        activeFocusOnTab: !railItem.heading && Modals.tabReaches(railItem)
        Keys.forwardTo: [ring]

        FocusRing {
            id: ring
            onPressed: railItem.activate()
        }

        width: parent ? parent.width : 0
        height: heading ? 30 : 32
        radius: Style.radiusSmall
        color: railItem.on ? Style.railItemOn
             : (railHover.containsMouse && !railItem.heading ? Style.ghostHover
                                                             : "transparent")
        // A heading sits at the rail's edge, over the pages' own edges.
        Text {
            visible: railItem.heading
            x: 1
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 6
            text: railItem.heading ? railItem.modelData.heading : ""
            color: Style.textFaint
            font.pixelSize: Style.fontSmall
            font.bold: true
        }
        Row {
            visible: !railItem.heading
            x: 10
            width: parent.width - 10 - (countLabel.visible ? countLabel.width + 14 : 8)
            anchors.verticalCenter: parent.verticalCenter
            spacing: 10
            Image {
                id: railIcon
                anchors.verticalCenter: parent.verticalCenter
                width: 16
                height: 16
                source: railItem.heading ? "" : Icons.url(railItem.modelData.icon,
                                  railItem.on ? Style.textBright
                                  : (railHover.containsMouse ? Style.textHover
                                                             : Style.textCaption), 2)
                sourceSize: Qt.size(16, 16)
            }
            Text {
                width: parent.width - railIcon.width - parent.spacing
                anchors.verticalCenter: parent.verticalCenter
                text: railItem.heading ? "" : railItem.modelData.label
                color: railItem.on ? Style.textStrong
                     : (railHover.containsMouse ? Style.textHover : Style.textCaption)
                font.pixelSize: Style.fontUi
                font.weight: railItem.on ? Font.DemiBold : Font.Normal
                elide: Text.ElideRight
            }
        }
        Text {
            id: countLabel
            visible: railItem.counted
            anchors.right: parent.right
            anchors.rightMargin: 10
            anchors.verticalCenter: parent.verticalCenter
            text: railItem.counted ? String(railItem.modelData.count) : ""
            color: Style.textFaint
            font.pixelSize: Style.fontSmall
        }
        MouseArea {
            id: railHover
            anchors.fill: parent
            enabled: !railItem.heading
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: railItem.activate()
        }
    }

    anchors.centerIn: parent
    radius: Style.radiusLarge
    color: Style.panelBg

    // Under the window, when it is stacked over another.
    ModalShadow {
        anchors.fill: parent
        z: -1
        radius: shell.radius
    }

    // A click on the window's own surface goes no further (not to the scrim).
    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.AllButtons
        onWheel: function (wheel) { wheel.accepted = true }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 1
        spacing: 0

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: Style.windowBarH
            color: Style.windowBar
            topLeftRadius: Style.radiusLarge - 1
            topRightRadius: Style.radiusLarge - 1

            Text {
                x: 16
                anchors.verticalCenter: parent.verticalCenter
                text: shell.title
                color: Style.textBright
                font.pixelSize: Style.fontHeading
                font.bold: true
            }
            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 1
                color: Style.border
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            Rectangle {
                visible: shell.pages.length > 0
                Layout.preferredWidth: Style.windowRailW
                Layout.fillHeight: true
                color: Style.windowRail

                Flickable {
                    id: railFlick
                    anchors.fill: parent
                    // Scrolling, the bar a gap in from the rail's edge (and
                    // its rule), as a well's is from the well's.
                    anchors.rightMargin: railFlick.interactive ? 1 + Style.scrollGap : 0
                    contentHeight: railColumn.height + 20
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    interactive: contentHeight > height
                    ScrollBar.vertical: AppScrollBar {}

                Column {
                    id: railColumn
                    x: 8
                    y: 10
                    // The scrollbar's room only when the rail scrolls.
                    width: railFlick.interactive ? railFlick.width - 8 - Style.scrollGutter(railFlick)
                                                 : railFlick.width - 16
                    spacing: 2

                    Repeater {
                        model: shell.pages
                        delegate: RailItem {
                            current: shell.page
                            onActivated: function (id) { shell.pageActivated(id) }
                        }
                    }
                }
                }
                Rectangle {
                    anchors.right: parent.right
                    width: 1
                    height: parent.height
                    color: Style.border
                }
            }

            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true

                Item {
                    id: body
                    anchors.fill: parent
                    anchors.leftMargin: Style.windowPagePadX
                    anchors.rightMargin: Style.windowPagePadX
                    anchors.topMargin: Style.windowPagePadTop
                    anchors.bottomMargin: Style.windowPagePadBottom
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: Style.windowBarH
            color: Style.windowBar
            bottomLeftRadius: Style.radiusLarge - 1
            bottomRightRadius: Style.radiusLarge - 1

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                height: 1
                color: Style.border
            }
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 16
                anchors.rightMargin: 14
                spacing: 8

                Text {
                    Layout.fillWidth: true
                    text: shell.errorText.length ? shell.errorText : shell.note
                    textFormat: Text.PlainText
                    color: shell.errorText.length ? Style.textDanger : Style.textHint
                    font.pixelSize: Style.fontBody
                    elide: Text.ElideRight
                }
                FooterButtons {
                    acceptLabel: shell.acceptLabel
                    acceptEnabled: shell.acceptEnabled
                    closeOnly: shell.closeOnly
                    saveKeyScope: shell.saveKeyScope
                    onAccepted: shell.accept()
                    onCanceled: shell.canceled()
                }
            }
        }
    }

    // The outline, over everything, so no page can hide it.
    Rectangle {
        anchors.fill: parent
        radius: shell.radius
        color: "transparent"
        border.color: Style.windowEdge
        z: 1000
        enabled: false
    }
}
