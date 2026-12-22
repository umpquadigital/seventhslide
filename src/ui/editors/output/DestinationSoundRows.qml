pragma ComponentBehavior: Bound

import QtQuick
import SeventhSlide

// A destination's sound on a sound device of its own, as rows of its Audio
// group: a sound device destination's Device, or a display's or window's
// Sound (None among its choices); and, once it has a device, the channels it
// lands on (a pair, or one alone, of as many as the device has once it has
// opened), a pair as mono, and a delay to meet a picture that reaches its
// screen late. Each change goes to the host at once, as the other destination
// settings do, and starts its sound again. Under the device, why it is silent,
// or that Listen plays there too.
Column {
    id: rows

    required property OutputDestinationsState dialog
    required property var dest
    /// The width the panel gives each control.
    property real controlW: Style.fieldMediumW
    /// The device Listen plays on (an id the devices' rows key), or "" when
    /// not known: a destination there is heard twice.
    property string listenDeviceKey: ""

    readonly property bool soundDevice: !!rows.dest && rows.dest.type === "audio"
    /// The device its sound plays on; "" for none.
    readonly property string deviceKey: !rows.dest ? ""
                                        : rows.soundDevice ? (rows.dest.targetKey || "")
                                                           : (rows.dest.audioDevice || "")
    /// Its device's name, as the field shows it: a sound device's as the
    /// host names it, a display's or window's from the devices listed.
    readonly property string deviceLabel: {
        if (rows.soundDevice)
            return rows.dest.screenLabel || qsTr("Choose a device")
        if (!rows.deviceKey)
            return qsTr("None")
        const found = rows.dialog.soundDevices.find(d => d.key === rows.deviceKey)
        return found ? found.label : qsTr("Not connected")
    }
    readonly property var layout: (rows.dest && rows.dest.sound) || ({})
    /// Sending now, and its device not playing it.
    readonly property bool silent: rows.deviceKey.length > 0 && !!rows.dest.live
                                   && !rows.dest.soundPlaying
    /// Its channels as the Channels field keys them.
    readonly property string channelKey: rows.layout.first + ":" + rows.layout.channels
    /// The Channels field's choices: those of the device when it has opened.
    readonly property var channelOptions: DestinationText.soundChannels(
                                              (rows.dest && rows.dest.deviceChannels) || 0)

    function change(changes) {
        if (rows.dest)
            rows.dialog.setDestinationSoundLayout(rows.dest.id, changes)
    }

    SettingRow {
        label: rows.soundDevice ? qsTr("Device") : qsTr("Sound")
        hint: rows.silent ? qsTr("Not connected")
            : rows.deviceKey.length > 0 && rows.deviceKey === rows.listenDeviceKey
              ? qsTr("Listen also plays on this device.") : ""
        hintInk: rows.silent ? Style.textWarning : Style.textCaption
        DestinationPicker {
            width: rows.controlW
            dialog: rows.dialog
            dest: rows.dest
            menuKind: "sound"
            valueText: rows.deviceLabel
            currentKey: rows.deviceKey
        }
    }
    SettingRow {
        visible: rows.deviceKey.length > 0
        label: qsTr("Channels")
        hint: !!rows.dest && rows.dest.soundFits === false ? qsTr("Not on this device") : ""
        hintInk: Style.textWarning
        OptionField {
            width: rows.controlW
            value: rows.channelKey
            options: rows.channelOptions.map(o => ({ value: o.key, label: o.label }))
            onPicked: function (key) {
                const picked = rows.channelOptions.find(o => o.key === key)
                if (picked)
                    rows.change({ first: picked.first, channels: picked.channels })
            }
        }
    }
    // One channel alone is both sides already.
    SettingRow {
        visible: rows.deviceKey.length > 0 && rows.layout.channels === 2
        label: qsTr("Mono")
        ToggleSwitch {
            checked: !!rows.layout.mono
            onToggled: rows.change({ mono: !rows.layout.mono })
        }
    }
    SettingRow {
        visible: rows.deviceKey.length > 0
        label: qsTr("Delay")
        NumberField {
            compact: true
            height: Style.controlH
            fieldWidth: Style.fieldShortW
            unit: qsTr("ms")
            step: 10
            minValue: 0
            maxValue: rows.dialog.editor ? rows.dialog.editor.maxSoundDelayMs : null
            value: rows.layout.delayMs || 0
            onCommit: function (n) {
                if (n !== rows.layout.delayMs)
                    rows.change({ delayMs: n })
            }
        }
    }
}
