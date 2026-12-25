import QtQuick
import SeventhSlide
import "../js/Reorder.js" as Reorder

// The Settings dialog's Stacks page: the stacks front to back, what each one
// receives, its name and icon, whether it has a Preview on this computer,
// adding, reordering and deleting them. Every change persists at once.
//
// The dialog shows what this asks for: ``reported`` errors in its footer and
// a confirm for ``deleteAsked`` and ``previewOffAsked``.
QtObject {
    id: state

    /// The show whose stacks these pages edit.
    property ShowConsole show

    /// The stack picked in the list, or "". What Delete and the arrows act
    /// on is ``shownStackId``: this one while it is listed, else the front one.
    property string selectedStackId: ""

    /// A result to show: an error, or "" to clear the last one.
    signal reported(string error)
    /// Deleting the open stack needs the operator's word; ``message`` says
    /// what goes. On yes, call performDeleteStack(selectedStackId).
    signal deleteAsked(string message)
    /// Taking away a Preview with something cued drops it, so it needs the
    /// operator's word; ``message`` says what goes. On yes, call
    /// performPreviewOff(selectedStackId).
    signal previewOffAsked(string message)

    /// The content types a stack can receive, with their glyphs.
    readonly property var stackTypeItems: ContentTypes.items

    // Core stores stacks back-to-front; the list reads front-to-back (top draws
    // on top), so every display index is the mirror of a core index.
    readonly property var stackRows: (state.show ? state.show.stacks.all || [] : []).slice().reverse()

    readonly property var typeDefaults: state.show ? state.show.stacks.typeDefaults : ({})
    /// Where a type goes when no other stack takes it.
    readonly property string fallbackId: state.show ? state.show.stacks.fallbackId : ""

    readonly property string shownStackId: {
        const at = Reorder.shownIndex(state.stackRows.map(row => row.id), state.selectedStackId)
        return at >= 0 ? state.stackRows[at].id : ""
    }

    function stackDisplayIndex(id) {
        return state.stackRows.findIndex(row => row.id === id)
    }

    /// Stack ``id``'s entry in ``stackRows``, or null.
    function stackRow(id) {
        return state.stackRows.find(row => row.id === id) ?? null
    }

    function stackName(id) {
        const i = state.stackDisplayIndex(id)
        return i >= 0 ? String(state.stackRows[i].name || id) : ""
    }

    /// The type keys that play on ``stackId``.
    function receivedKeys(stackId) {
        const td = state.typeDefaults || {}
        return state.stackTypeItems.filter(item => td[item.key] === stackId).map(item => item.key)
    }

    /// The glyphs of the types that play on ``stackId``.
    function receivedGlyphs(stackId) {
        const td = state.typeDefaults || {}
        return state.stackTypeItems.filter(item => td[item.key] === stackId).map(item => item.icon)
    }

    /// Which of Style's stack colors each stack has, by id: given as a stack
    /// is first seen, back to front, and its own from then on, wherever it is
    /// moved. A new one takes the first color no other listed stack has.
    property var colorIndices: ({})
    function giveColors() {
        const next = {}
        const taken = new Set()
        for (const row of state.stackRows) {
            if (state.colorIndices[row.id] !== undefined) {
                next[row.id] = state.colorIndices[row.id]
                taken.add(next[row.id])
            }
        }
        const colors = Style.stackColors.length
        for (const row of state.stackRows.slice().reverse()) {
            if (next[row.id] !== undefined)
                continue
            let at = 0
            while (at < colors && taken.has(at))
                ++at
            next[row.id] = at < colors ? at : Object.keys(next).length % colors
            taken.add(next[row.id])
        }
        state.colorIndices = next
    }
    onStackRowsChanged: state.giveColors()
    function stackColor(id) {
        return Style.stackColors[state.colorIndices[id] ?? 0]
    }

    /// The Receives checklist for ``stackId``: { id, label, glyph, locked }
    /// per type. On the fallback stack a type it has cannot be unticked: there
    /// is nowhere else for it to go.
    function receivesModel(stackId) {
        const fallback = stackId === state.fallbackId
        const td = state.typeDefaults || {}
        return state.stackTypeItems.map(function (item) {
            return {
                id: item.key,
                label: item.label,
                glyph: item.icon,
                locked: fallback && td[item.key] === stackId
            }
        })
    }

    /// Tick or untick type ``key`` on ``stackId``: ticking moves it here,
    /// unticking sends it back to the fallback stack.
    function toggleReceives(stackId, key) {
        if (!state.show)
            return
        const td = state.typeDefaults || {}
        state.reported(td[key] === stackId
                       ? state.show.stacks.releaseStackTypeDefault(key, stackId)
                       : state.show.stacks.setStackTypeDefault(key, stackId))
    }

    /// The page opens fresh: no row picked.
    function reset() {
        state.selectedStackId = ""
    }

    function selectStack(id) {
        state.selectedStackId = id
    }

    /// Add a stack in front and pick it. Whether it was added.
    function addNewStack() {
        if (!state.show)
            return false
        const err = state.show.stacks.addStack(qsTr("Stack"), "layers")
        state.reported(err)
        if (err.length)
            return false
        // add_stack puts the new stack in front: the top row here. Pick it.
        const rows = state.stackRows
        if (rows.length)
            state.selectedStackId = rows[0].id
        return true
    }

    /// Name stack ``id`` ``value``, when it is a change.
    function renameStack(id, value) {
        const name = String(value || "").trim()
        if (!state.show || !name.length || name === state.stackName(id))
            return
        state.reported(state.show.stacks.renameStack(id, name))
    }

    function setStackIcon(id, icon) {
        if (state.show)
            state.reported(state.show.stacks.setStackIcon(id, icon))
    }

    /// Give stack ``id`` a Preview, or take it away: asked first when
    /// something is cued in it.
    function setPreview(id, on) {
        if (!state.show)
            return
        state.selectedStackId = id
        if (!on && state.show.stacks.previewCued(id)) {
            state.reported("")
            state.previewOffAsked(qsTr("Turn Preview off for “%1”? What is cued in it clears; "
                                       + "what is live stays.").arg(state.stackName(id)))
            return
        }
        state.reported(state.show.stacks.setStackPreview(id, on))
    }

    /// Stack ``id`` goes on from the top of its schedule after its last
    /// entry, or not (a signage program's).
    function setLoop(id, on) {
        if (!state.show || !id.length)
            return
        state.selectedStackId = id
        state.reported(state.show.stacks.setStackLoop(id, on))
    }

    function performPreviewOff(id) {
        if (state.show && id.length)
            state.reported(state.show.stacks.setStackPreview(id, false))
    }

    function beginDeleteStack(id) {
        if (state.stackDisplayIndex(id) < 0 || state.stackRows.length < 2)
            return
        state.selectedStackId = id
        state.reported("")
        state.deleteAsked(qsTr("Delete the stack “%1”? Anything live on it clears.")
                          .arg(state.stackName(id)))
    }

    function performDeleteStack(id) {
        if (!state.show || !id.length)
            return
        const err = state.show.stacks.removeStack(id)
        state.reported(err)
        if (!err.length && state.selectedStackId === id)
            state.selectedStackId = ""
    }

    /// Whether stack ``id`` can move ``step`` rows (-1 up, toward the front;
    /// 1 down) and stay in the list.
    function canMoveStack(id, step) {
        return Reorder.canStep(state.stackDisplayIndex(id), state.stackRows.length, step)
    }

    /// Move stack ``id`` ``step`` rows (-1 up, 1 down).
    function moveStack(id, step) {
        if (state.canMoveStack(id, step))
            state.moveStackTo(id, state.stackDisplayIndex(id) + step)
    }

    /// Move stack ``id`` to row ``to``. Core wants the reversed
    /// (back-to-front) id list.
    function moveStackTo(id, to) {
        const from = state.stackDisplayIndex(id)
        if (!state.show || from < 0 || to < 0 || to >= state.stackRows.length || to === from)
            return
        const rows = Reorder.moved(state.stackRows, from, to)
        state.reported(state.show.stacks.reorderStacks(rows.map(row => row.id).reverse()))
    }
}
