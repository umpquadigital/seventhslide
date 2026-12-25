// The left column's two panels (collapsing and resizing them) and, on a
// phone, the drawer that holds them.

import { $ } from './dom.js';

function wireSplitter() {
  const col = $('colLeft');
  const div = $('leftPanelDivider');
  div.addEventListener('pointerdown', (e) => {
    if (col.classList.contains('collapsed-top') || col.classList.contains('collapsed-bottom')) return;
    col.classList.add('left-resizing');
    div.setPointerCapture(e.pointerId);
  });
  div.addEventListener('pointermove', (e) => {
    if (!col.classList.contains('left-resizing')) return;
    const rect = col.getBoundingClientRect();
    const ratio = (e.clientY - rect.top) / rect.height;
    col.style.setProperty('--split-top', String(Math.min(0.85, Math.max(0.15, ratio))));
  });
  const end = () => col.classList.remove('left-resizing');
  div.addEventListener('pointerup', end);
  div.addEventListener('pointercancel', end);
}

function setDrawer(open) {
  document.body.classList.toggle('drawer-left-open', open);
  $('btnDrawer').setAttribute('aria-expanded', String(open));
}

export function wirePanels() {
  wireSplitter();
  // A panel's title bar folds it away, and the other takes the room.
  $('svcHeader').onclick = () => $('colLeft').classList.toggle('collapsed-top');
  $('libHeader').onclick = () => $('colLeft').classList.toggle('collapsed-bottom');
  $('btnDrawer').onclick = () => setDrawer(!document.body.classList.contains('drawer-left-open'));
  $('drawerBackdrop').onclick = () => setDrawer(false);
}
