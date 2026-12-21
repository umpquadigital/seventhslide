pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide

// General page of the Output window: the output's name, canvas and icon, whose
// slide breaks it shows, which stacks and content types it shows, how audio
// fades on it, and whether global Blank / Freeze reach it. The output is
// OutputEditState (`dialog`); its Save saves these.
ScrollPage {
    id: panel

    /// The state this shows. Every `panel.dialog.` below is its interface to it.
    required property OutputEditState dialog

    PageHeader {
        width: panel.columnWidth
        title: qsTr("General")
        text: qsTr("Give this output a name and size, and choose what it shows. A screen facing "
                   + "the platform, for example, might show only the words.")
    }

    GroupHeading {
        text: qsTr("Output")
    }
    GroupList {
        width: panel.columnWidth

        SettingRow {
            label: qsTr("Name")
            DialogField {
                implicitWidth: Style.fieldLongW
                text: panel.dialog.editName
                placeholder: qsTr("Output name")
                onEdited: function (v) { panel.dialog.editName = v }
            }
        }
        // The canvas by name ("Custom" for a size no preset is), and its size
        // as fields under it.
        SettingRow {
            label: qsTr("Canvas")
            DropdownField {
                id: canvasField
                // As wide as its widest name needs ("1080p Vertical").
                implicitWidth: 140
                text: panel.dialog.canvasInfo.preset || qsTr("Custom")
                // The fields under it say the size; a custom one's shape
                // is said here.
                detail: panel.dialog.canvasInfo.preset ? "" : panel.dialog.canvasInfo.aspect
                open: canvasMenu.visible
                onClicked: canvasMenu.visible ? canvasMenu.close() : canvasMenu.openAt()

                AppMenu {
                    id: canvasMenu
                    anchorItem: canvasField
                    minWidth: canvasField.width
                    Repeater {
                        model: panel.dialog.canvasPresetGroups
                        delegate: MenuSection {
                            id: shapeSection
                            required property var modelData
                            title: modelData.heading
                            Repeater {
                                model: shapeSection.modelData.presets
                                delegate: MenuItemRow {
                                    required property var modelData
                                    checkable: true
                                    checkSlot: false
                                    checked: modelData.title === panel.dialog.canvasInfo.preset
                                    label: modelData.name
                                    onTriggered: {
                                        panel.dialog.pickCanvasPreset(modelData.width,
                                                                      modelData.height)
                                        canvasMenu.close()
                                    }
                                }
                            }
                        }
                    }
                    MenuRule {}
                    MenuItemRow {
                        checkable: true
                        checkSlot: false
                        checked: !panel.dialog.canvasInfo.preset
                        label: qsTr("Custom…")
                        onTriggered: {
                            canvasMenu.close()
                            widthField.focusInput()
                        }
                    }
                }
            }
        }
        SettingRow {
            label: qsTr("Size")
            hint: panel.dialog.canvasInfo.problem
            hintInk: Style.textWarning
            Row {
                spacing: 8
                DialogField {
                    id: widthField
                    width: 70
                    text: panel.dialog.canvasW
                    placeholder: qsTr("Width")
                    onEdited: function (v) { panel.dialog.canvasW = v }
                }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: "×"
                    color: Style.textCaption
                    font.pixelSize: Style.fontBody
                }
                DialogField {
                    width: 70
                    text: panel.dialog.canvasH
                    placeholder: qsTr("Height")
                    onEdited: function (v) { panel.dialog.canvasH = v }
                }
                IconToolButton {
                    objectName: "canvasSwapSides"
                    hint: qsTr("Swap width and height")
                    size: "control"
                    icon: "swap"
                    onClicked: panel.dialog.swapCanvasSides()
                }
            }
        }
        SettingRow {
            label: qsTr("Icon")
            IconPickerButton {
                icons: panel.dialog.show ? panel.dialog.show.outputSettings.iconIds() : []
                current: panel.dialog.editIcon
                onPicked: function (id) { panel.dialog.editIcon = id }
            }
        }
        // An output can show another's slides as that one shows them: it has
        // no say in where they break, and words too big for its box shrink.
        SettingRow {
            label: qsTr("Slide breaks")
            hint: panel.dialog.slideBreaksFrom
                  ? qsTr("Songs and passages break into slides as that output's do. Words too "
                         + "big for a slide shrink to fit.")
                  : panel.dialog.slideBreaksShownBy.length > 0
                    ? qsTr("Its slides are shown on %1, so it keeps its own.")
                          .arg(panel.dialog.slideBreaksShownBy.join(", "))
                    : qsTr("It can show the slides another output shows.")
            OptionField {
                objectName: "outputSlideBreaks"
                implicitWidth: Style.fieldLongW
                value: panel.dialog.slideBreaksFrom
                options: [{ value: "", label: qsTr("Its own") }].concat(
                             panel.dialog.slideBreakSources.map(o => ({
                                 value: o.id,
                                 label: qsTr("Same as %1").arg(o.name)
                             })))
                onPicked: v => panel.dialog.slideBreaksFrom = v
            }
        }
    }

    GroupHeading {
        text: qsTr("Stacks")
    }
    GroupList {
        width: panel.columnWidth

        Repeater {
            model: panel.dialog.show ? panel.dialog.show.stacks.all : []
            delegate: IconToggleRow {
                required property var modelData
                icon: modelData.icon
                label: modelData.name || modelData.id
                checked: panel.dialog.stackIsEnabled(modelData.id)
                onToggled: panel.dialog.toggleOutputStack(modelData.id)
            }
        }
    }

    GroupHeading {
        text: qsTr("Content")
    }
    GroupList {
        width: panel.columnWidth

        Repeater {
            model: ContentTypes.items
            delegate: IconToggleRow {
                required property var modelData
                icon: modelData.icon
                label: modelData.label
                checked: panel.dialog.contentTypeIsEnabled(modelData.key)
                onToggled: panel.dialog.toggleContentType(modelData.key)
            }
        }
    }

    GroupHeading {
        text: qsTr("Audio")
    }
    GroupList {
        width: panel.columnWidth

        // How an audio item's sound comes and goes here, unless the service
        // or the audio file says otherwise. A video's sound goes with its
        // picture instead, over this output's Media theme's Video transition.
        FadeRows {
            typed: panel.dialog.audioFades
            allowEmpty: false
            namePrefix: "outputAudio_"
            onEdited: (key, v) => panel.dialog.setAudioFade(key, v)
        }
        SettingRow {
            label: qsTr("Fades apply to play/pause")
            ToggleSwitch {
                objectName: "outputAudio_on_play_pause"
                checked: panel.dialog.audioFadesOnPlayPause
                onToggled: panel.dialog.audioFadesOnPlayPause = !panel.dialog.audioFadesOnPlayPause
            }
        }
    }

    GroupHeading {
        text: qsTr("Live control")
    }
    GroupList {
        width: panel.columnWidth

        SettingRow {
            label: qsTr("Ignore global Blank")
            ToggleSwitch {
                checked: panel.dialog.exemptBlank
                onToggled: panel.dialog.exemptBlank = !panel.dialog.exemptBlank
            }
        }
        SettingRow {
            label: qsTr("Ignore global Freeze")
            ToggleSwitch {
                checked: panel.dialog.exemptFreeze
                onToggled: panel.dialog.exemptFreeze = !panel.dialog.exemptFreeze
            }
        }
    }
}
