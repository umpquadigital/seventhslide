// What the page knows of the server: its sections as last sent (session,
// stacks, service, lines, outputs, images, advance, and the tab's Preview:
// preview, previewLines, previewImages), the line this device has asked for
// and not yet seen, and the reads of them more than one view makes. What only
// one view keeps (a selection, a search) is in its module.

export const state = {
  // This run of the server (the hello frame): thumbnail URLs carry it.
  boot: '',
  session: { advancingStackIds: [] },
  stacks: { defs: [], occupied: [], focusedStackId: '', showStackTabs: false },
  service: { items: [] },
  lines: { rows: [], slideMaps: [] },
  outputs: { list: [] },
  images: { active: false, images: [], index: -1 },
  advance: { byStack: {} },
  preview: { available: false, occupied: false },
  previewLines: { rows: [], slideMaps: [] },
  previewImages: { active: false, images: [], index: -1 },
  // The line asked for on each side and not yet confirmed: its well shows
  // it at once.
  pendingCursor: null,
  previewPendingCursor: null,
  // Keep each well's current line in view (the Controller menu's switch).
  autoScroll: true,
};

export function focusedStackId() {
  return state.stacks.focusedStackId;
}

/* This device's stack as ``stacks.occupied`` lists it (its blank, freeze,
   and whether something is live or cued on it); null while it holds
   nothing. */
export function focusedEntry() {
  const fid = focusedStackId();
  return state.stacks.occupied.find((s) => s.id === fid) || null;
}

export function stackTabsShown() {
  return state.stacks.showStackTabs;
}

// Blank and Freeze act on every output not exempt from them.
export function globalBlank() {
  return !!state.session.globalBlank;
}

export function globalFreeze() {
  return !!state.session.globalFreeze;
}

/* A stack's auto-advance settings, every field (the server sends each
   stack's), or null for no stack or before the server has said. */
export function advanceFor(stackId) {
  return state.advance.byStack[stackId] || null;
}

export function isAdvancing(stackId) {
  return state.session.advancingStackIds.includes(stackId);
}

export function cursor() {
  if (state.pendingCursor !== null) return state.pendingCursor;
  return state.session.lineCursor;
}

export function syncPendingCursor() {
  if (state.session.lineCursor === state.pendingCursor) state.pendingCursor = null;
  if (state.preview.lineCursor === state.previewPendingCursor) state.previewPendingCursor = null;
}

/* The line the Preview's well shows as current: one asked for, or the
   server's. */
export function previewCursor() {
  if (state.previewPendingCursor !== null) return state.previewPendingCursor;
  return state.preview.lineCursor;
}

/* Lines asked for that will not come: each well shows the server's again.
   True when there were any. */
export function dropPendingCursors() {
  const had = state.pendingCursor !== null || state.previewPendingCursor !== null;
  state.pendingCursor = null;
  state.previewPendingCursor = null;
  return had;
}
