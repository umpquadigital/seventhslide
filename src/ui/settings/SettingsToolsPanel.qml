pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SeventhSlide

// Updates & Tools page of Settings: SeventhSlide's updates, and the programs
// it runs for media. Nothing waits for Save: its controls act at once.
ScrollPage {
    id: panel

    required property SessionFacade session
    readonly property AppUpdater updates: panel.session.updates
    /// Install asked for, where installing closes SeventhSlide: the dialog
    /// confirms, then calls ``updates.install()``.
    signal installAsked()
    readonly property ToolsController tools: panel.session.tools
    readonly property YtdlpUpdater ytdlp: panel.tools.ytdlp
    /// What the tools list knows of the yt-dlp downloads use: the app's own
    /// copy when it is installed, since that is looked for first, else the
    /// system's.
    readonly property var ytdlpTool: panel.tools.tools.find(t => t.name === "yt-dlp") ?? null
    /// A yt-dlp is found somewhere, the app's own or another.
    readonly property bool ytdlpFound: !!panel.ytdlpTool && !!panel.ytdlpTool.found
    /// That yt-dlp's version, as the tools list read it.
    readonly property string ytdlpVersion: {
        if (!panel.ytdlpFound)
            return qsTr("Not installed")
        if (panel.ytdlpTool.probing)
            return qsTr("Checking…")
        return panel.ytdlpTool.version || qsTr("Found")
    }
    /// Under the dedicated binary: an install, update or uninstall going on
    /// or what it came to, unless the newer build's own row shows it.
    readonly property string ytdlpInstallNote: {
        const ours = panel.ytdlp.action === "uninstall"
                     || (panel.ytdlp.action === "update" && !panel.ytdlp.available)
        return ours ? panel.ytdlp.status : ""
    }
    /// Under yt-dlp's Check for updates: what a check is doing or came to,
    /// else when the last one was and whether that found the copy current.
    readonly property string ytdlpCheckState: {
        if (panel.ytdlp.action === "check" && panel.ytdlp.status.length)
            return panel.ytdlp.status
        const last = DateText.momentText(panel.ytdlp.lastChecked)
        if (!last.length)
            return qsTr("Not checked yet.")
        return panel.ytdlp.available ? qsTr("Last checked %1.").arg(last)
                                     : qsTr("Up to date. Last checked %1.").arg(last)
    }
    /// Under Check for updates: what a check is doing or came to, else when
    /// the last one was.
    readonly property string updateState: {
        if (panel.updates.status.length)
            return panel.updates.status
        const last = DateText.momentText(panel.updates.lastChecked)
        return last.length ? qsTr("Last checked %1.").arg(last) : qsTr("Not checked yet.")
    }

    onVisibleChanged: {
        if (panel.visible) {
            panel.updates.clearStatus()
            panel.ytdlp.clearStatus()
            panel.tools.refresh()
        }
    }

    PageHeader {
        width: panel.columnWidth
        title: qsTr("Updates & Tools")
        text: qsTr("Keep SeventhSlide up to date, and see the programs it uses to convert and "
                   + "download media.")
    }

    GroupHeading {
        text: qsTr("SeventhSlide")
    }
    GroupList {
        width: panel.columnWidth

        SettingRow {
            label: qsTr("Version")
            hint: panel.updates.checks
                  ? ""
                  : qsTr("This copy of SeventhSlide gets its updates from wherever it was "
                         + "installed from.")
            Text {
                text: panel.updates.version
                color: Style.textStrong
                font.pixelSize: Style.fontBody
            }
        }
        SettingRow {
            visible: panel.updates.checks
            label: qsTr("Check for updates")
            hint: panel.updateState
            hintInk: panel.updates.failed && !panel.updates.busy ? Style.textWarning
                                                                 : Style.textHint
            AppButton {
                size: "control"
                label: qsTr("Check now")
                enabled: !panel.updates.busy
                onClicked: panel.updates.checkNow()
            }
        }
        SettingRow {
            visible: panel.updates.checks
            label: qsTr("Query automatically")
            ToggleSwitch {
                checked: panel.updates.autoCheck
                onToggled: panel.updates.autoCheck = !panel.updates.autoCheck
            }
        }
        SettingRow {
            visible: panel.updates.checks
            label: qsTr("Release channel")
            SegmentedControl {
                // The release being downloaded or installed stays the one
                // it was.
                enabled: !panel.updates.busy
                options: [qsTr("Stable"), qsTr("Beta")]
                current: panel.updates.channel === "beta" ? 1 : 0
                onChosen: index => panel.updates.channel = index === 1 ? "beta" : "stable"
            }
        }
    }

    // A newer release, in a group of its own under the settings.
    Item {
        width: 1
        height: 12
        visible: panel.updates.available
    }
    GroupList {
        width: panel.columnWidth
        visible: panel.updates.available

        // A newer release: what can be done with it, then its notes across
        // the row's whole width.
        GroupRow {
            ColumnLayout {
                Layout.fillWidth: true
                Layout.topMargin: 2
                Layout.bottomMargin: 6
                spacing: 6
                FormRow {
                    Layout.fillWidth: true
                    label: panel.updates.installed
                           ? qsTr("SeventhSlide %1 is installed").arg(panel.updates.latestVersion)
                           : qsTr("SeventhSlide %1 is available").arg(panel.updates.latestVersion)
                    hint: panel.updates.installed ? qsTr("Restart SeventhSlide to use it.") : ""
                    Row {
                        spacing: 6
                        ProgressRing {
                            anchors.verticalCenter: parent.verticalCenter
                            visible: panel.updates.downloading
                            value: panel.updates.progress
                        }
                        AppButton {
                            visible: panel.updates.canDownload
                            size: "control"
                            label: qsTr("What’s new")
                            onClicked: Qt.openUrlExternally(panel.updates.releaseUrl)
                        }
                        // A build that was not packaged gets the release's
                        // page, where each package is.
                        AppButton {
                            visible: !panel.updates.canDownload
                            size: "control"
                            primary: true
                            label: qsTr("Open release page")
                            onClicked: Qt.openUrlExternally(panel.updates.releaseUrl)
                        }
                        AppButton {
                            visible: panel.updates.canDownload && panel.updates.downloading
                            size: "control"
                            label: qsTr("Cancel")
                            onClicked: panel.updates.cancelDownload()
                        }
                        AppButton {
                            visible: panel.updates.canDownload && !panel.updates.downloading
                                     && !panel.updates.installed
                            size: "control"
                            primary: true
                            label: panel.updates.downloaded ? qsTr("Install") : qsTr("Download")
                            enabled: !panel.updates.busy
                            onClicked: {
                                if (!panel.updates.downloaded)
                                    panel.updates.download()
                                else if (panel.updates.installCloses)
                                    panel.installAsked()
                                else
                                    panel.updates.install()
                            }
                        }
                        AppButton {
                            visible: panel.updates.installed
                            size: "control"
                            primary: true
                            label: qsTr("Restart now")
                            onClicked: panel.updates.restart()
                        }
                    }
                }
                ReleaseNotesWell {
                    objectName: "releaseNotes"
                    Layout.fillWidth: true
                    notes: panel.updates.notes
                }
            }
        }
    }

    GroupHeading {
        text: qsTr("Programs")
        tools: AppButton {
            size: "control"
            label: qsTr("Check again")
            enabled: !panel.tools.probing
            onClicked: panel.tools.refresh()
        }
    }
    GroupList {
        width: panel.columnWidth

        Repeater {
            model: panel.tools.tools
            delegate: GroupRow {
                id: toolRow
                required property var modelData
                readonly property bool found: !!toolRow.modelData.found
                readonly property string error: toolRow.modelData.error || ""
                readonly property string version: toolRow.modelData.version || ""
                readonly property bool probing: !!toolRow.modelData.probing
                readonly property bool good: toolRow.found && !toolRow.error.length
                                             && !toolRow.probing

                // The light before the name; the name fills, so the version
                // and path sit at the row's right edge.
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.topMargin: 2
                    Layout.bottomMargin: 2
                    spacing: 3
                    RowLayout {
                        spacing: 8
                        Rectangle {
                            implicitWidth: 8
                            implicitHeight: 8
                            radius: 4
                            color: toolRow.error.length ? Style.textDanger
                                 : toolRow.good ? Style.runningDot
                                 : Style.textFaint
                        }
                        Text {
                            Layout.fillWidth: true
                            text: toolRow.modelData.name
                            color: Style.textStrong
                            font.pixelSize: Style.fontBody
                        }
                    }
                }
                ColumnLayout {
                    Layout.maximumWidth: 300
                    Layout.topMargin: 2
                    Layout.bottomMargin: 2
                    spacing: 3
                    Text {
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignRight
                        elide: Text.ElideLeft
                        text: !toolRow.found ? qsTr("Not found")
                            : toolRow.error.length ? qsTr("Found, but it would not run")
                            : toolRow.probing ? qsTr("Checking…")
                            : toolRow.version.length ? toolRow.version : qsTr("Found")
                        textFormat: Text.PlainText
                        color: toolRow.good ? Style.textStrong : Style.textCaption
                        font.pixelSize: Style.fontBody
                    }
                    Text {
                        Layout.fillWidth: true
                        visible: toolRow.found
                        horizontalAlignment: Text.AlignRight
                        elide: Text.ElideLeft
                        text: toolRow.error.length ? toolRow.error : toolRow.modelData.path
                        textFormat: Text.PlainText
                        color: toolRow.error.length ? Style.textDanger : Style.textCaption
                        font.pixelSize: Style.fontSmall
                    }
                }
            }
        }
    }

    Text {
        width: panel.columnWidth
        topPadding: 10
        text: qsTr("A program that is not found can be installed, or put in %1.")
              .arg(panel.tools.toolsDir)
        textFormat: Text.PlainText
        color: Style.textCaption
        font.pixelSize: Style.fontSmall
        wrapMode: Text.Wrap
    }

    GroupHeading {
        text: qsTr("yt-dlp")
    }
    GroupList {
        width: panel.columnWidth

        SettingRow {
            label: qsTr("Version")
            // The version, and under it, as the Programs list puts a path,
            // which copy it is when it is not the app's own.
            Column {
                spacing: 3
                Text {
                    anchors.right: parent.right
                    text: panel.ytdlpVersion
                    textFormat: Text.PlainText
                    color: panel.ytdlpFound ? Style.textStrong : Style.textCaption
                    font.pixelSize: Style.fontBody
                }
                Text {
                    anchors.right: parent.right
                    visible: !panel.ytdlp.installed && panel.ytdlpFound
                    text: qsTr("System binary")
                    color: Style.textCaption
                    font.pixelSize: Style.fontSmall
                }
            }
        }
        // Install while the app has no copy of its own, even with the
        // system's found; Uninstall once it has.
        SettingRow {
            label: qsTr("Dedicated binary")
            // Only an install or uninstall going on, or what it came to.
            hint: panel.ytdlpInstallNote
            hintInk: panel.ytdlp.failed && !panel.ytdlp.busy && panel.ytdlpInstallNote.length
                     ? Style.textWarning : Style.textHint
            Row {
                spacing: 6
                // Not while a version is read: Windows will not delete a
                // program that is running.
                AppButton {
                    visible: panel.ytdlp.installed
                    size: "control"
                    label: qsTr("Uninstall")
                    enabled: !panel.ytdlp.busy && !panel.tools.probing
                    // Its refusal, if any, shows in the hint (status).
                    onClicked: panel.ytdlp.uninstall()
                }
                AppButton {
                    visible: !panel.ytdlp.installed
                    size: "control"
                    primary: true
                    label: qsTr("Install")
                    enabled: !panel.ytdlp.busy
                    onClicked: panel.ytdlp.update()
                }
            }
        }
        SettingRow {
            visible: panel.ytdlp.installed
            label: qsTr("Check for updates")
            hint: panel.ytdlpCheckState
            hintInk: panel.ytdlp.failed && !panel.ytdlp.busy && panel.ytdlp.action === "check"
                     ? Style.textWarning : Style.textHint
            AppButton {
                size: "control"
                label: qsTr("Check now")
                enabled: !panel.ytdlp.busy
                onClicked: panel.ytdlp.check()
            }
        }
        SettingRow {
            visible: panel.ytdlp.installed
            label: qsTr("Query automatically")
            ToggleSwitch {
                checked: panel.ytdlp.autoCheck
                onToggled: panel.ytdlp.autoCheck = !panel.ytdlp.autoCheck
            }
        }
    }

    // A newer build, in a group of its own under the settings.
    Item {
        width: 1
        height: 12
        visible: panel.ytdlp.available
    }
    GroupList {
        width: panel.columnWidth
        visible: panel.ytdlp.available

        SettingRow {
            label: panel.ytdlp.latestVersion.length
                   ? qsTr("yt-dlp %1 is available").arg(panel.ytdlp.latestVersion)
                   : qsTr("A newer yt-dlp is available")
            hint: panel.ytdlp.action === "update" ? panel.ytdlp.status : ""
            hintInk: panel.ytdlp.failed && !panel.ytdlp.busy ? Style.textWarning
                                                             : Style.textHint
            AppButton {
                size: "control"
                primary: true
                label: qsTr("Update")
                enabled: !panel.ytdlp.busy
                onClicked: panel.ytdlp.update()
            }
        }
    }
}
