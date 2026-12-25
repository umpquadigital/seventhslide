pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide

// General page of the Output window: the output's name, canvas and icon,
// which stacks and content types it shows, how audio fades on it, whether
// global Blank / Freeze reach it and whether Blank hides background themes.
// The output is OutputEditState (`dialog`); its Save saves these.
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
                onClicked: canvasMenu.toggle()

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
                AppButton {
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
    GroupPairs {
        width: panel.columnWidth
        model: ContentTypes.items
        delegate: IconToggleRow {
            required property var modelData
            icon: modelData.icon
            label: modelData.label
            checked: panel.dialog.contentTypeIsEnabled(modelData.key)
            onToggled: panel.dialog.toggleContentType(modelData.key)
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
    Column {
        width: panel.columnWidth
        spacing: Style.groupPairGap

        GroupPairs {
            width: parent.width
            model: [
                { key: "exemptBlank", label: qsTr("Ignore global Blank") },
                { key: "exemptFreeze", label: qsTr("Ignore global Freeze") }
            ]
            delegate: SettingRow {
                id: exemption
                required property var modelData
                label: modelData.label
                ToggleSwitch {
                    checked: panel.dialog[exemption.modelData.key]
                    onToggled: panel.dialog[exemption.modelData.key] = !checked
                }
            }
        }
        GroupList {
            width: parent.width

            SettingRow {
                label: qsTr("Blank hides background themes")
                ToggleSwitch {
                    objectName: "outputBlankBackgrounds"
                    checked: panel.dialog.blankBackgrounds
                    onToggled: panel.dialog.blankBackgrounds = !panel.dialog.blankBackgrounds
                }
            }
        }
    }
}
