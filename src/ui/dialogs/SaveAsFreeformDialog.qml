import SeventhSlide

// Save as Freeform: snapshot a library song, a Bible passage or images.
AppPromptDialog {
    id: root

    /// Saves what was asked about under the name it is given; "" or why not.
    property var save: null

    /// The save failed; ``message`` says why. This prompt has closed by then,
    /// so the owner shows it.
    signal failed(string message)

    title: qsTr("Save as Freeform")
    label: qsTr("Name")
    acceptLabel: qsTr("Create")

    function askFor(name, save) {
        root.save = save
        root.ask(name)
    }

    onAccepted: {
        const save = root.save
        const why = save(root.value)
        if (why.length)
            root.failed(why)
    }
}
