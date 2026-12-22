pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import SeventhSlide

// The sidebar: Properties (the selection's, each part a section that folds;
// which sections show is what the selection is) and, for a Freeform item,
// Build (the slide's animations) and Notes (its speaker notes). A theme has
// no tabs, having neither.
Item {
    id: side
    required property SlideEditState dialog
    readonly property bool tabbed: side.dialog.isFreeform
    readonly property string tab: side.tabbed ? side.dialog.sidebarTab : "properties"
    readonly property SessionFacade session: side.dialog.session
    readonly property var sel: side.dialog.sel
    readonly property bool has: side.dialog.hasSel
    readonly property string type: side.dialog.selType
    readonly property string binding: side.dialog.selBinding
    readonly property bool textLike: side.has && side.dialog.selSupports("font")
    /// A shape, or a box whose words can have a frame behind them.
    readonly property bool fillable: side.has && side.dialog.selSupports("fill")
    /// Anything a shadow, glow or soft edge can go round.
    readonly property bool effectable: side.has && side.dialog.selSupports("effects")
    readonly property bool lyrics: side.dialog.isTextTheme && side.binding === "lyrics"
    readonly property bool passage: side.dialog.isTextTheme && side.binding === "bible_text"
    /// A theme's box of the lines still to come.
    readonly property bool upcoming: side.dialog.isTextTheme && side.binding === "upcoming"
    /// The box a theme's live sources play in.
    readonly property bool liveArea: side.dialog.themeContext === "live" && side.binding === "video_area"
    /// A theme's lines follow: the active one in its own type.
    readonly property bool following: Number(side.dialog.setting("follow_lines")) > 0
    /// A box whose words are styled run by run.
    readonly property bool runs: side.dialog.selSupports("runs")
    /// A text box of a Freeform slide's or a theme's own words.
    readonly property bool staticText: side.type === "text" && side.binding === "static"
    /// A Freeform text box that shows its cues' lines.
    readonly property bool linkedText: side.type === "text" && !!side.sel.cue_linked
    readonly property string fillKind: String(side.sel.fill_kind)
    readonly property bool arrow: side.sel.shape_kind === "arrow" || side.sel.shape_kind === "double_arrow"
    /// A drawn shape not joined up: a line, with ends and no fill.
    readonly property bool shapeOpen: side.has && side.sel.shape_kind === "drawn" && !side.sel.shape_closed
    readonly property var lineEnds: [
        { value: "none", label: qsTr("None") },
        { value: "arrow", label: qsTr("Arrow") },
        { value: "dot", label: qsTr("Dot") }
    ]
    /// How a picture or a video fills its box.
    readonly property var fits: [
        { value: "contain", label: qsTr("Fit inside") },
        { value: "cover", label: qsTr("Fill, cropping") },
        { value: "fill", label: qsTr("Stretch") }
    ]

    function setProp(name, value) { side.dialog.setProp(name, value) }

    readonly property int tabIndex: side.tab === "notes" ? 2 : side.tab === "build" ? 1 : 0
    readonly property var tabIds: ["properties", "build", "notes"]

    // The tabs: a switch over the sidebar's wells, its options sharing the
    // width. Not the panels' underline strip, which heads a bar over one well.
    SegmentedControl {
        id: tabs
        objectName: "sideTabs"
        visible: side.tabbed
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        // Its right edge on the sections', short of Properties' scroll bar.
        anchors.rightMargin: side.tab === "properties" ? Style.scrollGutter(flick) : 0
        height: visible ? implicitHeight : 0
        stretch: true
        accessibleName: qsTr("Sidebar")
        options: [qsTr("Properties"), qsTr("Build"), qsTr("Notes")]
        current: side.tabIndex
        onChosen: function (index) { side.dialog.sidebarTab = side.tabIds[index] }
    }

    // ---- Build: the slide's animations in order, each step's number on
    // the one that starts it; picked to edit on the Animations tab, dragged
    // to reorder, played over the stage
    Loader {
        id: buildSlot
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: tabs.bottom
        anchors.bottom: parent.bottom
        anchors.topMargin: side.tabbed ? 8 : 0
        // Made the first time its tab shows, then kept.
        property bool kept: false
        active: side.tab === "build" || buildSlot.kept
        visible: side.tab === "build"
        onLoaded: buildSlot.kept = true
        sourceComponent: Component {
            SidebarBuildPane {
                dialog: side.dialog
            }
        }
    }

    // ---- Notes: the slide's speaker notes, saved with the slide
    Loader {
        id: notesSlot
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: tabs.bottom
        anchors.bottom: parent.bottom
        anchors.topMargin: side.tabbed ? 8 : 0
        // Made the first time its tab shows, then kept.
        property bool kept: false
        active: side.tab === "notes" || notesSlot.kept
        visible: side.tab === "notes"
        onLoaded: notesSlot.kept = true
        sourceComponent: Component {
            SidebarNotesPane {
                dialog: side.dialog
            }
        }
    }

    Flickable {
        id: flick
        objectName: "sideProperties"
        visible: side.tab === "properties"
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: tabs.bottom
        anchors.bottom: parent.bottom
        anchors.topMargin: side.tabbed ? 8 : 0
        contentHeight: column.implicitHeight + 8
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: AppScrollBar {}

        ColumnLayout {
            id: column
            width: flick.width - Style.scrollGutter(flick)
            spacing: 6

            Text {
                visible: !side.has
                Layout.fillWidth: true
                Layout.topMargin: 24
                horizontalAlignment: Text.AlignHCenter
                text: qsTr("Nothing selected")
                color: Style.textCaption
                font.pixelSize: Style.fontBody
            }

            // ---- a theme's lyrics box: the active line's and the other
            // lines' types, where lines follow
            SidebarLineType {
                objectName: "sideActiveLineSection"
                visible: side.lyrics && side.following
                side: side
                line: "active_line"
                title: qsTr("Active line")
            }
            SidebarLineType {
                objectName: "sideOtherLinesSection"
                visible: side.lyrics && side.following && !side.dialog.setting("active_lines_only")
                side: side
                line: "other_lines"
                title: qsTr("Other lines")
            }

            SidebarLyricLinesSection {
                side: side
            }

            SidebarUpcomingSection {
                side: side
            }

            SidebarChordsSection {
                side: side
            }

            SidebarCitationsSection {
                side: side
            }

            SidebarFillSection {
                side: side
            }
            SidebarOutlineSection {
                side: side
            }
            SidebarEffectsSection {
                side: side
            }

            SidebarShapeSection {
                side: side
            }

            SidebarPictureSection {
                side: side
            }

            SidebarTableSection {
                side: side
            }

            SidebarVideoSection {
                side: side
            }

            SidebarTextSection {
                side: side
            }

            SidebarLiveSection {
                side: side
            }

            SidebarShownOnSection {
                side: side
            }

            SidebarGeometrySection {
                side: side
            }
        }
    }
}

