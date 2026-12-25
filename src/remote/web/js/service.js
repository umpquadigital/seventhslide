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

export function renderService() {
  const list = $('serviceItems');
  const { service, items } = state.rundown;
  // The page does not show the service's name: a screen reader says it.
  list.setAttribute('aria-label', service?.name || 'Service');

  // A row whose place still has the same item and stack icon is left as it
  // is: drawing all of a long service at every item played keeps a phone
  // waiting.
  items.forEach((item, i) => {
    const stack = stackTabsShown() && stackEntry(item.stack);
    const stackIcon = stack ? stack.iconUrl : '';
    const drawnFrom = JSON.stringify([item, stackIcon]);
    const old = list.children[i];
    if (old?.drawnFrom === drawnFrom) return;
    const row = makeServiceRow(item, stackIcon);
    row.drawnFrom = drawnFrom;
    if (old) old.replaceWith(row);
    else list.appendChild(row);
  });
  while (list.children.length > items.length) list.lastElementChild.remove();

  if (!items.some((item) => item.id === rundown.selected)) rundown.selected = '';
  paintRundownSelection();
}

function makeServiceRow(item, stackIcon) {
  const uid = item.id || '';
  if (item.type === 'divider') {
    const row = el('div', 'service-divider');
    row.dataset.itemId = uid;
    row.appendChild(el('span', 'divider-label', item.title || 'Section'));
    return row;
  }

  // Live on this device's tab, as the rundown plays it: an item sent once to
  // another stack is not marked there.
  const row = el('div', 'list-item' + (item.live ? ' playing' : ''));
  row.dataset.itemId = uid;
  row.setAttribute('role', 'option');

  const glyphName = TYPE_GLYPH[item.type] || '';
  if (item.number) row.appendChild(el('span', 'row-num', `${item.number}.`));
  if (glyphName) row.appendChild(glyph(glyphName, 'row-ic'));
  row.appendChild(el('span', 'row-title', item.title || item.type));
  if (item.actions.length) row.appendChild(glyph('bolt', 'svc-mark'));
  if (stackIcon) row.appendChild(picture(stackIcon, 'svc-mark-img'));
  bindServiceRow(row, uid);
  return row;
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
