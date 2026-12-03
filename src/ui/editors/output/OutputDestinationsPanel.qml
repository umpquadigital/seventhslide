pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import SeventhSlide

// Destinations page of the Output window: where this output's picture goes,
// in the destinations table (DestinationsTable) under the page's header.
Item {
    id: panel

    /// The destinations' state.
    required property OutputDestinationsState dialog

    ColumnLayout {
        anchors.fill: parent
        spacing: 14

        PageHeader {
            Layout.fillWidth: true
            title: qsTr("Destinations")
            text: qsTr("Where this output’s picture goes: a monitor or projector, a window on "
                       + "the desktop, an NDI® source on the network, an SRT stream, a Blackmagic "
                       + "card or a virtual camera.")
        }

        DestinationsTable {
            Layout.fillWidth: true
            Layout.fillHeight: true
            dialog: panel.dialog
        }
    }
}
