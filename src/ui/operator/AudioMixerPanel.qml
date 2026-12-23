pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SeventhSlide

// The Audio Mixer panel, after OBS's vertical audio mixer: a Stacks tab with a
// strip per stack and an Outputs tab with a strip per output, side by side
// and scrolling sideways; or ``horizontal``, a row for each, one under another
// and scrolling down. Listen plays on the sound device Settings' General page
// chooses, and a line under the strips says which, or that it is off or not
// connected. Every change is kept on this computer for the open library as it
// is made (see mixer_controller.hpp); there is nothing to save. The panel's
// frame and title are DockPanel's.
Item {
    id: root
    required property SessionFacade session
    required property ShowConsole show
    /// The faders run left to right (Layout ▾).
    property bool horizontal: false
    /// A change the mixer refused.
    signal failed(string message)

    readonly property MixerController mixer: root.show ? root.show.mixer : null
    readonly property bool outputsTab: !!root.mixer && root.mixer.shownTab === "outputs"
    /// Where Listen plays now.
    readonly property string listenCaption: {
        if (root.session.listenOff)
            return qsTr("Listen: off")
        if (!root.session.listenPlaying)
            return qsTr("Listen: not connected")
        return qsTr("Listen: %1").arg(root.session.listenDeviceName)
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        PanelTabStrip {
            Layout.fillWidth: true
            titles: [qsTr("Stacks"), qsTr("Outputs")]
            currentIndex: root.outputsTab ? 1 : 0
            onTabClicked: index => {
                if (root.mixer)
                    root.mixer.shownTab = index === 1 ? "outputs" : "stacks"
            }
        }

        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 1
            color: Style.border
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            color: Style.wellBg
            clip: true

            ListView {
                id: strips
                anchors.fill: parent
                orientation: root.horizontal ? ListView.Vertical : ListView.Horizontal
                boundsBehavior: Flickable.StopAtBounds
                clip: true
                model: !root.mixer ? null : (root.outputsTab ? root.mixer.outputs : root.mixer.stacks)
                // No gap above the bar: the strips' hairlines run down to it,
                // and only a strip's own bottom margin sits between its
                // buttons and the bar, as above the panel's edge while the
                // bar is hidden.
                ScrollBar.horizontal: AppScrollBar {
                    contentGap: 0
                }
                ScrollBar.vertical: AppScrollBar {
                    contentGap: 0
                    stickyGutter: false
                }
                delegate: root.horizontal ? rowDelegate : stripDelegate

                // The channels' other properties are the model's roles.
                Component {
                    id: stripDelegate
                    MixerStrip {
                        height: strips.height - Style.scrollGutterH(strips)
                        mixer: root.mixer
                        kind: root.outputsTab ? "output" : "stack"
                        onFailed: message => root.failed(message)
                    }
                }
                Component {
                    id: rowDelegate
                    MixerRow {
                        width: strips.width - Style.scrollGutter(strips)
                        mixer: root.mixer
                        kind: root.outputsTab ? "output" : "stack"
                        onFailed: message => root.failed(message)
                    }
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 1
            color: Style.border
        }

        Text {
            objectName: "listenCaption"
            Layout.fillWidth: true
            Layout.leftMargin: 8
            Layout.rightMargin: 8
            Layout.topMargin: 4
            Layout.bottomMargin: 4
            text: root.listenCaption
            color: Style.textCaption
            font.pixelSize: Style.fontCaption
            elide: Text.ElideRight
        }
    }
}
