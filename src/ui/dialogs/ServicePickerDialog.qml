pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import QtQuick.Window
import SeventhSlide

// Configure Programs: the library's services (Services) and its signage
// programs (Signage, SignageProgramsPage), each a page of the rail.
//
// Services: a table of the services in a dark well, as Settings'
// Bibles are, each with a thumbnail of its first slide, by date (newest
// first) or by name: click a column's name to sort by it, again to turn it
// round. Over the well the search, its tag button opening the tags in use
// (TagFilterMenu; as many picked as wanted: the services with every one),
// and Settings, Delete and New for the one picked: Settings (and
// New, for the service it makes) opens Service Settings on it, over this
// window. Double-click a service (or Open, or Enter) to load it. What it
// shows and does is ServicesState; this is the window around it.
Item {
    id: root
    visible: open
    z: Style.sheetZ
    focus: open

    required property SessionFacade session
    /// The library show: services open in it, and are themed for its outputs.
    readonly property ShowConsole libraryShow: root.session ? root.session.libraryShow : null
    property bool open: false
    property string errorText: ""
    /// The page shown: "services" or "signage".
    property string page: "services"

    /// Service Settings is asked for, over this window, on ``serviceId``; for
    /// a new service, with the cursor in its title. The owner opens it, and
    /// calls settingsClosed() when it closes.
    signal settingsAsked(var serviceId, bool isNew)
    /// Program Settings is asked for, over this window, on ``programId``, as
    /// Service Settings is; the owner calls settingsClosed() when it closes.
    signal programSettingsAsked(var programId, bool isNew)

    /// The Signage page, once it has been shown.
    readonly property SignageProgramsPage signagePage: signageLoader.item as SignageProgramsPage

    readonly property bool searching: services.search.trim().length > 0
    readonly property bool filtering: services.filterTags.length > 0
    /// Bumped each time the window opens and Service Settings closes: the
    /// thumbnails are read again, as of now.
    property int showing: 0
    /// The table's thumbnail, in the first output's shape, and its Date and
    /// Time columns.
    readonly property int thumbH: 36
    readonly property int thumbW: {
        const aspect = root.libraryShow ? root.libraryShow.outputPreviews.slideAspect : 16 / 9
        return Math.round(root.thumbH * Math.max(1, Math.min(aspect, 2.4)))
    }
    readonly property int dateW: 132
    readonly property int timeW: 84

    ServicesState {
        id: services
        session: root.session
        onReported: function (error) { root.errorText = error }
        onDeleteAsked: function (id, message) {
            deleteConfirm.serviceId = id
            deleteConfirm.ask(message)
        }
        onOpened: root.close()
        onCreated: function (id) {
            serviceList.positionViewAtIndex(services.browser.shownIds.indexOf(id),
                                            ListView.Contain)
            root.settingsAsked(id, true)
        }
    }

    /// Back from Service Settings, the keys are this window's again, and
    /// the thumbnails show what it changed.
    function settingsClosed() {
        root.showing += 1
        if (root.open)
            root.forceActiveFocus()
    }

    /// How many items service ``id`` holds, as of ``showing``: read again
    /// each time the window opens.
    function itemCountOf(id, showing) {
        return root.session ? root.session.library.serviceItemCount(id) : -1
    }

    /// Open on the Services page.
    function show() {
        root.showPage("services")
    }

    /// Open on ``page``: "services" or "signage".
    function showPage(page) {
        root.page = page === "signage" ? "signage" : "services"
        services.reset()
        if (root.signagePage)
            root.signagePage.reset()
        tagMenu.close()
        root.errorText = ""
        root.showing += 1
        root.open = true
        root.forceActiveFocus()
        const at = services.browser.shownIds.indexOf(services.selectedId)
        if (at >= 0)
            Qt.callLater(serviceList.positionViewAtIndex, at, ListView.Contain)
    }

    function close() {
        tagMenu.close()
        root.open = false
        root.errorText = ""
    }

    function toggleTagMenu() {
        tagMenu.toggle()
    }

    parent: Window.window ? Window.window.contentItem : parent
    width: visible && parent ? parent.width : 0
    height: visible && parent ? parent.height : 0

    ModalScrim {
        anchors.fill: parent
        tint: Style.sheetScrim
        onClicked: root.close()
    }

    WindowShell {
        id: box
        anchors.centerIn: parent
        width: Math.min(Style.servicesWindowW, parent.width - 40)
        height: Math.min(Style.settingsWindowH, parent.height - 40)
        title: qsTr("Configure Programs")
        pages: [
            { id: "services", label: qsTr("Services"), icon: "list" },
            { id: "signage", label: qsTr("Signage"), icon: "tv" }
        ]
        page: root.page
        onPageActivated: function (id) {
            // Off what held the keys on the page left: Enter opens what is
            // picked on this one.
            root.forceActiveFocus()
            root.page = id
            root.errorText = ""
        }
        errorText: root.errorText
        acceptLabel: qsTr("Open")
        acceptEnabled: root.page === "signage" ? !!root.signagePage && root.signagePage.canOpen
                                              : services.canOpen
        onCanceled: root.close()
        onAccepted: root.openSelected()

        LazyLoader {
            id: signageLoader
            objectName: "SignageProgramsPage"
            anchors.fill: parent
            readonly property bool shown: root.open && root.page === "signage"
            visible: root.page === "signage"
            onShownChanged: {
                if (signageLoader.shown)
                    signageLoader.load()
            }
            sourceComponent: SignageProgramsPage {
                session: root.session
                thumbW: root.thumbW
                thumbH: root.thumbH
                showing: root.showing
                onReported: function (error) { root.errorText = error }
                onOpened: root.close()
                onSettingsAsked: function (id, isNew) { root.programSettingsAsked(id, isNew) }
                onSendAsked: function (id, name, machine) {
                    (sendLoader.load() as SendProgramDialog).openFor(id, name, machine)
                }
                onDeleteAsked: function (id, message) {
                    programDeleteConfirm.programId = id
                    programDeleteConfirm.ask(message)
                }
            }
        }

        ColumnLayout {
            anchors.fill: parent
            visible: root.page === "services"
            spacing: 14

            PageHeader {
                Layout.fillWidth: true
                title: qsTr("Service List")
                text: qsTr("Every service in this library, past and upcoming, ready to open, plan or organize.")
            }

            // The search, and Settings, Delete and New, over the well.
            RowLayout {
                Layout.fillWidth: true
                spacing: 6

                SearchFilterField {
                    id: searchField
                    objectName: "serviceSearchField"
                    Layout.preferredWidth: Style.fieldLongW
                    placeholder: qsTr("Search services")
                    text: services.search
                    filtering: root.filtering
                    filterLabel: tagMenu.summary
                    onEdited: function (value) { services.search = value }
                    onEscaped: searchField.blur()
                    onFilterClicked: root.toggleTagMenu()
                }
                Item { Layout.fillWidth: true }
                AppButton {
                    objectName: "serviceSettingsButton"
                    hint: qsTr("Service settings")
                    size: "control"
                    iconSource: Icons.url("settings", ink)
                    enabled: services.selected !== null
                    onClicked: root.settingsAsked(services.selectedId, false)
                }
                AppButton {
                    hint: qsTr("Delete")
                    size: "control"
                    iconSource: Icons.url("trash", ink)
                    enabled: services.selected !== null
                    onClicked: services.beginDelete(services.selectedId, services.selected.name)
                }
                AppButton {
                    objectName: "serviceImportButton"
                    hint: qsTr("Import")
                    size: "control"
                    iconSource: Icons.url("import", ink)
                    enabled: !!root.session && root.session.ready
                    onClicked: (importLoader.load() as FreeformImportDialog).start()
                }
                AppButton {
                    size: "control"
                    primary: true
                    label: qsTr("New")
                    iconSource: Icons.url("plus", ink)
                    enabled: !!root.session && root.session.ready
                    onClicked: services.createService()
                }
            }

            ListWell {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.topMargin: -4

                WellPane {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    // The columns' names are the well's bar.
                    showHeader: false

                    // The columns' names; Name and Date sort.
                    TableHeaderBar {
                        rightInset: Style.scrollGutter(serviceList)

                        // The thumbnails' column; the rows' inset from the
                        // well's edge with it, so the grooves line up.
                        TableColumnHead {
                            Layout.preferredWidth: root.thumbW + 16 + serviceList.leftMargin
                            label: qsTr("Preview")
                        }
                        TableGroove {}
                        TableColumnHead {
                            Layout.fillWidth: true
                            label: qsTr("Name")
                            sortable: true
                            sorted: services.sortKey === "name"
                            ascending: services.sortAscending
                            onClicked: services.sortBy("name")
                        }
                        TableGroove {}
                        TableColumnHead {
                            Layout.preferredWidth: root.dateW
                            label: qsTr("Date")
                            sortable: true
                            sorted: services.sortKey === "date"
                            ascending: services.sortAscending
                            onClicked: services.sortBy("date")
                        }
                        TableGroove {}
                        TableColumnHead {
                            Layout.preferredWidth: root.timeW + 6
                            label: qsTr("Time")
                        }
                    }

                    ListView {
                        id: serviceList
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        // The bar a gap in from the well's edge, as the Library's is.
                        Layout.rightMargin: Style.scrollGap
                        // Inset and apart, as Settings' tables' rows are.
                        topMargin: 6
                        bottomMargin: 6
                        leftMargin: 6
                        rightMargin: Style.scrollGutter(serviceList)
                        spacing: 3
                        clip: true
                        boundsBehavior: Flickable.StopAtBounds
                        model: services.browser
                        ScrollBar.vertical: AppScrollBar {}
                        ListInsertGuard {
                            view: serviceList
                        }

                        // One row per service, keyed by the model: a change to
                        // a service updates its row in place.
                        delegate: ServiceTableRow {
                            id: serviceRow
                            thumbW: root.thumbW
                            thumbH: root.thumbH
                            thumbUrl: root.session
                                      ? root.session.serviceThumbs.thumbUrl(serviceRow.serviceId,
                                                                            root.showing)
                                      : ""
                            itemCount: root.itemCountOf(serviceRow.serviceId, root.showing)
                            dateW: root.dateW
                            timeW: root.timeW
                            selected: services.selectedId === serviceRow.serviceId
                            onClicked: services.select(serviceRow.serviceId)
                            onDoubleClicked: services.openService(serviceRow.serviceId)
                        }

                        // Nothing to list: no services, none with the tags, or none found.
                        EmptyListNote {
                            visible: serviceList.count === 0
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.margins: 14
                            title: root.searching || root.filtering ? qsTr("No matches")
                                                                    : qsTr("No services yet")
                            hint: root.searching
                              ? qsTr("Nothing found for “%1”.").arg(services.search.trim())
                              : root.filtering ? qsTr("No service has every tag picked.")
                                               : qsTr("Use New to make one.")
                        }
                    }
                }
            }
        }
    }

    // The tags, from the search field's tag button.
    TagFilterMenu {
        id: tagMenu
        objectName: "serviceTagMenu"
        anchorItem: searchField.filterButton
        tags: services.browser.tags
        picked: services.filterTags
        emptyDetail: qsTr("Tag a service in its Settings.")
        onToggled: function (name) { services.toggleTag(name) }
    }

    // Import a service's package (or any Freeform file) into this library.
    LazyLoader {
        id: importLoader
        objectName: "FreeformImportDialog"
        sourceComponent: FreeformImportDialog {
            id: serviceImport
            session: root.session
            onFailed: function (why) { importNote.title = qsTr("Could not import"); importNote.ask(why) }
            onImported: function (result) {
                if (result.serviceId >= 0)
                    services.select(result.serviceId)
                importNote.title = qsTr("Imported")
                importNote.ask(serviceImport.describe(result))
            }
        }
    }

    AppDialog {
        id: importNote
        acknowledge: true
    }

    AppDialog {
        id: deleteConfirm
        property var serviceId: -1
        title: qsTr("Delete service")
        acceptLabel: qsTr("Delete")
        onAccepted: services.performDelete(deleteConfirm.serviceId)
    }

    LazyLoader {
        id: sendLoader
        objectName: "SendProgramDialog"
        sourceComponent: SendProgramDialog {
            machines: root.session ? root.session.signageMachines : null
            onReported: function (error) { root.errorText = error }
        }
    }

    AppDialog {
        id: programDeleteConfirm
        objectName: "programDeleteConfirm"
        property var programId: -1
        title: qsTr("Delete program")
        acceptLabel: qsTr("Delete")
        onAccepted: root.signagePage.performDelete(programDeleteConfirm.programId)
    }

    /// Open what is picked on the page shown, as Open does.
    function openSelected() {
        if (root.page !== "signage")
            services.openSelected()
        else if (root.signagePage)
            root.signagePage.openSelected()
    }

    Keys.onEscapePressed: function (event) {
        root.close()
        event.accepted = true
    }
    // Enter opens what is picked, as Open does (a field takes its own).
    Keys.onReturnPressed: function (event) {
        root.openSelected()
        event.accepted = true
    }
    Keys.onEnterPressed: function (event) {
        root.openSelected()
        event.accepted = true
    }
}
