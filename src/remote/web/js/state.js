// What the page knows of the server: its sections as last sent (docs/API.md),
// the line this device has asked for and not yet seen, and the reads of them
// more than one view makes. What only one view keeps (a selection, a search)
// is in its module.
//
// A patch brings any of the sections without the others, so nothing here
// takes two of them to agree.

export const state = {
  // This run of the server (the hello frame): thumbnail URLs carry it.
  boot: '',
  // Each side of this device's stack: what is live (program) and what is
  // cued (preview), and each one's lines and pictures.
  program: { stack: '', slides: {} },
  programLines: { lines: [], slides: {}, next: [], previous: [] },
  programImages: { filenames: [], index: null },
  preview: { stack: '', slides: {} },
  previewLines: { lines: [], slides: {}, next: [], previous: [] },
  previewImages: { filenames: [], index: null },
  // The whole show.
  show: { blank: false, frozen: false },
  stacks: { list: [] },
  outputs: { primary: null, list: [] },
  rundown: { service: null, items: [] },
  autoAdvance: { stacks: {} },
  // The line asked for on each side and not yet confirmed: its well shows
  // it at once. The server's answer confirms it, or a refusal drops it.
  asked: { program: null, preview: null },
};

/* This device's stack: the one what is live on its tab is on. */
export function focusedStackId() {
  return state.program.stack;
}

/* Stack ``id``, whatever it holds; null for one not in the list (yet). */
export function stackEntry(id) {
  return state.stacks.list.find((s) => s.id === id) || null;
}

/* The stacks with something live or cued, in order: the ones with a tab. */
export function heldStacks() {
  return state.stacks.list.filter((s) => s.live || s.cued);
}

/* This device's stack (its blank, its freeze, and whether something is live
   or cued on it); null while it holds nothing. */
export function focusedEntry() {
  return heldStacks().find((s) => s.id === focusedStackId()) || null;
}

/* More than one stack is up, so which is which matters. */
export function stackTabsShown() {
  return heldStacks().length > 1;
}

/* A stack's auto-advance settings, every field (the server sends each
   stack's), or null for no stack or before the server has said. */
export function advanceFor(stackId) {
  return state.autoAdvance.stacks[stackId] || null;
}

export function isAdvancing(stackId) {
  return !!advanceFor(stackId)?.enabled;
}

/* A line asked for is no longer pending once its side is on it. A side with
   no lines (null) counts as its first, so the first line of what was cleared
   does not wait to show on what plays next. */
export function syncPendingCursor() {
  for (const side of ['program', 'preview']) {
    if ((state[side].line ?? 0) === state.asked[side]) state.asked[side] = null;
  }
}

/* Lines asked for that will not come: each well shows the server's again.
   True when there were any. */
export function dropPendingCursors() {
  const had = state.asked.program !== null || state.asked.preview !== null;
  state.asked = { program: null, preview: null };
  return had;
}
