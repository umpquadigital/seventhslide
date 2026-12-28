import QtQuick
import SeventhSlide

// The Home tab: the type, the paragraph and arranging. What is done often
// to the selection; the sidebar has the rest.
Row {
    id: tab
    required property SlideEditState dialog
    readonly property SessionFacade session: tab.dialog.session
    readonly property SlideObjectsSession objects: tab.dialog.edit.objects
    readonly property bool text: tab.dialog.selSupports("font")
    readonly property bool runs: tab.dialog.selSupports("runs")

    RibbonGroup {
        enabled: tab.text
        row1: [
            FontField {
                objectName: "ribbonFontFamily"
                width: 150
                session: tab.session
                value: tab.dialog.fontFamilyShown()
                onPicked: function (v) { tab.dialog.commitFontFamily(v) }
            },
            NumberField {
                objectName: "ribbonFontSize"
                accessibleName: qsTr("Size")
                fieldWidth: 60
                minValue: tab.dialog.selRanges.font_size.min
                maxValue: tab.dialog.selRanges.font_size.max
                value: Number(tab.dialog.fontSizeShown())
                onCommit: function (n) { tab.dialog.commitFontSize(n) }
            }
        ]
        row2: [
            RibbonStrip {
                objectName: "ribbonTypeStrip"
                enabled: tab.dialog.selSupports("weight")
                opacity: enabled ? 1 : Style.offOpacity
                items: [
                    { id: "bold", label: "B", bold: true, hint: qsTr("Bold"), on: tab.dialog.flagOn("bold") },
                    { id: "italic", label: "I", italic: true, hint: qsTr("Italic"), on: tab.dialog.flagOn("italic") },
                    { id: "underline", label: "U", underline: true, hint: qsTr("Underline"),
                      on: tab.dialog.flagOn("underline") },
                    { id: "super", label: "x²", hint: qsTr("Superscript"), on: tab.dialog.superOn() }
                ]
                onClicked: function (id) {
                    if (id === "super")
                        tab.dialog.toggleSuper()
                    else
                        tab.dialog.toggleFlag(id)
                }
            },
            Item { width: 1; height: 1 },
            RibbonSwatch {
                objectName: "ribbonFontColor"
                letter: "A"
                value: String(tab.dialog.fontColorShown() || "")
                dialogTitle: qsTr("Text color")
                onEdited: function (v) { tab.dialog.commitFontColor(v) }
            },
            RibbonSwatch {
                icon: "lineColor"
                value: String(tab.dialog.sel.text_outline_color || "")
                dialogTitle: qsTr("Text outline color")
                onEdited: function (v) {
                    // A colour shows only on an outline with some width.
                    if (!(Number(tab.dialog.sel.text_outline_width) > 0))
                        tab.dialog.setProp("text_outline_width", 2)
                    tab.dialog.setProp("text_outline_color", v)
                }
            }
        ]
    }
    RibbonGroup {
        enabled: tab.text
        row1: [
            RibbonStrip {
                objectName: "ribbonAlignStrip"
                readonly property string align: String(tab.dialog.paragraphValue("align"))
                items: [
                    { id: "left", icon: "textLeft", hint: qsTr("Align left"), on: align === "left" },
                    { id: "center", icon: "textCenter", hint: qsTr("Center"), on: align === "center" },
                    { id: "right", icon: "textRight", hint: qsTr("Align right"), on: align === "right" }
                ]
                onClicked: function (id) { tab.dialog.setParagraphProp("align", id) }
            },
            // Bullets: a mark before each line; the one that is on, picked, goes off.
            RibbonChoice {
                objectName: "ribbonBullets"
                hint: qsTr("Bullets")
                icon: "bullets"
                enabled: tab.runs
                value: String(tab.dialog.sel.bullets)
                defaultValue: "disc"
                options: [
                    { value: "disc", label: qsTr("Bullets") },
                    { value: "number", label: qsTr("Numbering") }
                ]
                onPicked: function (v) { tab.dialog.setProp("bullets", tab.dialog.sel.bullets === v ? "none" : v) }
            }
        ]
        row2: [
            RibbonStrip {
                items: [
                    { id: "top", icon: "textTop", hint: qsTr("Align top"),
                      on: tab.dialog.sel.valign === "top" },
                    { id: "middle", icon: "textMiddle", hint: qsTr("Align middle"),
                      on: tab.dialog.sel.valign === "middle" },
                    { id: "bottom", icon: "textBottom", hint: qsTr("Align bottom"),
                      on: tab.dialog.sel.valign === "bottom" }
                ]
                onClicked: function (id) { tab.dialog.setProp("valign", id) }
            },
            RibbonChoice {
                hint: qsTr("Line spacing")
                icon: "lineSpacing"
                enabled: tab.runs
                value: Number(tab.dialog.paragraphValue("line_height"))
                options: [
                    { value: 1, label: qsTr("Single") },
                    { value: 1.15, label: "1.15" },
                    { value: 1.5, label: "1.5" },
                    { value: 2, label: qsTr("Double") }
                ]
                onPicked: function (v) { tab.dialog.setParagraphProp("line_height", v) }
            },
            // Columns: the sidebar's Text options set the gap.
            RibbonChoice {
                hint: qsTr("Columns")
                icon: "columns"
                enabled: tab.dialog.selType === "text" && tab.dialog.selBinding === "static" && !tab.dialog.sel.cue_linked
                value: Number(tab.dialog.sel.columns)
                options: [
                    { value: 1, label: qsTr("One column") },
                    { value: 2, label: qsTr("Two columns") },
                    { value: 3, label: qsTr("Three columns") }
                ]
                onPicked: function (v) { tab.dialog.setProp("columns", v) }
            }
        ]
    }
    RibbonGroup {
        enabled: tab.dialog.hasSel
        row1: [
            RibbonMenuButton {
                id: alignButton
                objectName: "ribbonAlign"
                icon: "alignLeft"
                label: qsTr("Align")
                onClicked: alignButton.toggleMenu()
                MenuItemRow {
                    icon: "alignLeft"
                    label: qsTr("Left")
                    onTriggered: tab.dialog.report(tab.settled().align(CanvasAlign.Left))
                }
                MenuItemRow {
                    icon: "alignCenter"
                    label: qsTr("Center")
                    onTriggered: tab.dialog.report(tab.settled().align(CanvasAlign.Center))
                }
                MenuItemRow {
                    icon: "alignRight"
                    label: qsTr("Right")
                    onTriggered: tab.dialog.report(tab.settled().align(CanvasAlign.Right))
                }
                MenuRule {}
                MenuItemRow {
                    icon: "alignTop"
                    label: qsTr("Top")
                    onTriggered: tab.dialog.report(tab.settled().align(CanvasAlign.Top))
                }
                MenuItemRow {
                    icon: "alignMiddle"
                    label: qsTr("Middle")
                    onTriggered: tab.dialog.report(tab.settled().align(CanvasAlign.Middle))
                }
                MenuItemRow {
                    icon: "alignBottom"
                    label: qsTr("Bottom")
                    onTriggered: tab.dialog.report(tab.settled().align(CanvasAlign.Bottom))
                }
                MenuRule {}
                MenuItemRow {
                    icon: "distributeH"
                    label: qsTr("Distribute horizontally")
                    enabled: tab.dialog.selCount >= 3
                    onTriggered: tab.dialog.report(tab.settled().distribute(CanvasDistribute.Horizontal))
                }
                MenuItemRow {
                    icon: "distributeV"
                    label: qsTr("Distribute vertically")
                    enabled: tab.dialog.selCount >= 3
                    onTriggered: tab.dialog.report(tab.settled().distribute(CanvasDistribute.Vertical))
                }
            },
            RibbonMenuButton {
                id: orderButton
                objectName: "ribbonOrder"
                icon: "toFront"
                label: qsTr("Order")
                onClicked: orderButton.toggleMenu()
                MenuItemRow {
                    icon: "toFront"
                    label: qsTr("Bring to front")
                    shortcut: Platform.shortcutText("Ctrl+Shift+]")
                    enabled: tab.objects.canRaise
                    onTriggered: tab.dialog.report(tab.settled().reorderSelected(CanvasOrder.Front))
                }
                MenuItemRow {
                    icon: "up"
                    label: qsTr("Bring forward")
                    shortcut: Platform.shortcutText("Ctrl+]")
                    enabled: tab.objects.canRaise
                    onTriggered: tab.dialog.report(tab.settled().reorderSelected(CanvasOrder.Forward))
                }
                MenuItemRow {
                    icon: "down"
                    label: qsTr("Send backward")
                    shortcut: Platform.shortcutText("Ctrl+[")
                    enabled: tab.objects.canLower
                    onTriggered: tab.dialog.report(tab.settled().reorderSelected(CanvasOrder.Backward))
                }
                MenuItemRow {
                    icon: "toBack"
                    label: qsTr("Send to back")
                    shortcut: Platform.shortcutText("Ctrl+Shift+[")
                    enabled: tab.objects.canLower
                    onTriggered: tab.dialog.report(tab.settled().reorderSelected(CanvasOrder.Back))
                }
            }
        ]
        row2: [
            RibbonMenuButton {
                objectName: "ribbonGroup"
                icon: tab.objects.canUngroup ? "ungroup" : "group"
                label: tab.objects.canUngroup ? qsTr("Ungroup") : qsTr("Group")
                enabled: tab.objects.canGroup || tab.objects.canUngroup
                onClicked: {
                    const ungroups = tab.objects.canUngroup
                    const objects = tab.settled()
                    tab.dialog.report(ungroups ? objects.ungroup() : objects.group())
                }
                MenuItemRow {
                    icon: "group"
                    label: qsTr("Group")
                    shortcut: Platform.shortcutText("Ctrl+G")
                    enabled: tab.objects.canGroup
                    onTriggered: tab.dialog.report(tab.settled().group())
                }
                MenuItemRow {
                    icon: "ungroup"
                    label: qsTr("Ungroup")
                    shortcut: Platform.shortcutText("Ctrl+Shift+G")
                    enabled: tab.objects.canUngroup
                    onTriggered: tab.dialog.report(tab.settled().ungroup())
                }
            },
            RibbonMenuButton {
                objectName: "ribbonRotate"
                icon: "reload"
                label: qsTr("Rotate")
                onClicked: tab.dialog.report(tab.settled().rotate(90))
                MenuItemRow {
                    icon: "reload"
                    label: qsTr("Rotate right 90°")
                    hint: qsTr("By 15°: %1\nBy 1°: %2").arg(Platform.shortcutText("Alt+Right"))
                                                     .arg(Platform.shortcutText("Alt+Shift+Right"))
                    onTriggered: tab.dialog.report(tab.settled().rotate(90))
                }
                MenuItemRow {
                    icon: "reset"
                    label: qsTr("Rotate left 90°")
                    hint: qsTr("By 15°: %1\nBy 1°: %2").arg(Platform.shortcutText("Alt+Left"))
                                                     .arg(Platform.shortcutText("Alt+Shift+Left"))
                    onTriggered: tab.dialog.report(tab.settled().rotate(-90))
                }
                MenuRule {}
                MenuItemRow {
                    icon: "flipH"
                    label: qsTr("Flip horizontally")
                    onTriggered: tab.dialog.report(tab.settled().flip(CanvasFlip.Horizontal))
                }
                MenuItemRow {
                    icon: "flipV"
                    label: qsTr("Flip vertically")
                    onTriggered: tab.dialog.report(tab.settled().flip(CanvasFlip.Vertical))
                }
            },
            RibbonButton {
                objectName: "ribbonLock"
                icon: tab.objects.selectionLocked ? "lock" : "unlock"
                hint: tab.objects.selectionLocked ? qsTr("Unlock") : qsTr("Lock")
                toggled: tab.objects.selectionLocked
                onClicked: {
                    const locks = !tab.objects.selectionLocked
                    tab.dialog.report(tab.settled().setLocked(locks))
                }
            },
            RibbonButton {
                objectName: "ribbonDelete"
                icon: "trash"
                hint: qsTr("Delete")
                // The words typed are kept first, so Undo brings them back with
                // the box. The typing ends once the box is gone: ended before,
                // it would select a picture that waits for it, and that would
                // be deleted.
                onClicked: {
                    if (tab.dialog.textEditing)
                        tab.dialog.commitEditLines()
                    if (tab.dialog.report(tab.objects.deleteSelected()))
                        tab.dialog.endTextEdit(false)
                }
            }
        ]
    }

    /// The objects, with what was being typed kept: a change of how they are
    /// arranged ends the typing first. That may land and select a picture, so a
    /// button that does one of two things settles which before it calls this.
    function settled(): SlideObjectsSession {
        tab.dialog.endTextEdit(true)
        return tab.objects
    }
}
