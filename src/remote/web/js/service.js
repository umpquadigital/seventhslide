// The service rundown: the service the console has open, and choosing and
// playing its items. The remote plays a service; choosing and editing one
// stay on the console.

import { $, el, glyph, paintSelected, picture } from './dom.js';
import { stackEntry, stackTabsShown, state } from './state.js';
import { send } from './connection.js';
import { selectOrActivate } from './gestures.js';

// The row chosen (an item's uid).
const rundown = { selected: '' };

// Each item type's glyph, as the console's rundown draws it.
const TYPE_GLYPH = {
  song: 'tile/song',
  bible: 'bible',
  video: 'video',
  audio: 'audio',
  image: 'image',
  freeform: 'freeform',
  web: 'globe',
  live: 'cast',
};

/* Mark the item that is live, without drawing the rows again. */
export function patchServiceChrome() {
  const { item } = state.program;
  for (const row of $('serviceItems').querySelectorAll('[data-item-id]')) {
    row.classList.toggle('playing', !!item && row.dataset.itemId === item);
  }
}

export function renderService() {
  const list = $('serviceItems');
  const { service, items } = state.rundown;
  // The page does not show the service's name: a screen reader says it.
  list.setAttribute('aria-label', service?.name || 'Service');
  list.textContent = '';

  items.forEach((item) => {
    const uid = item.id || '';
    if (item.type === 'divider') {
      const row = el('div', 'service-divider');
      row.dataset.itemId = uid;
      row.appendChild(el('span', 'divider-label', item.title || 'Section'));
      list.appendChild(row);
      return;
    }

    const row = el('div', 'list-item');
    row.dataset.itemId = uid;
    row.setAttribute('role', 'option');

    const glyphName = TYPE_GLYPH[item.type] || '';
    if (item.number) row.appendChild(el('span', 'row-num', `${item.number}.`));
    if (glyphName) row.appendChild(glyph(glyphName, 'row-ic'));
    row.appendChild(el('span', 'row-title', item.title || item.type));
    if (item.actions.length) row.appendChild(glyph('bolt', 'svc-mark'));
    const stack = stackTabsShown() && stackEntry(item.stack);
    if (stack) row.appendChild(picture(stack.iconUrl, 'svc-mark-img'));
    bindServiceRow(row, uid);
    list.appendChild(row);
  });

  if (!items.some((item) => item.id === rundown.selected)) rundown.selected = '';
  paintRundownSelection();
  patchServiceChrome();
}

function bindServiceRow(row, uid) {
  row.onclick = (e) => {
    selectOrActivate(e, `svc:${uid}`,
      () => rundown.selected === uid,
      () => {
        rundown.selected = uid;
        paintRundownSelection();
      },
      () => send('rundown.play', { item: uid }));
  };
}

function paintRundownSelection() {
  paintSelected($('serviceItems').querySelectorAll('.list-item[data-item-id]'),
    (row) => !!rundown.selected && row.dataset.itemId === rundown.selected);
}
