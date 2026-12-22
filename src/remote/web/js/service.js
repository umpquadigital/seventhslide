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
  song: 'song',
  bible: 'bible',
  video: 'video',
  audio: 'audio',
  image: 'image',
  freeform: 'freeform',
  web: 'globe',
  live: 'cast',
  divider: 'divider',
};

/* The rundown is named for the service, which the page does not show in
   words: a screen reader says it. */
function nameRundown() {
  $('serviceItems').setAttribute('aria-label', state.rundown.service?.name || 'Service');
}

/* Mark the item that is live, without drawing the rows again. */
export function patchServiceChrome() {
  const { item } = state.program;
  for (const row of $('serviceItems').querySelectorAll('[data-item-id]')) {
    row.classList.toggle('playing', !!item && row.dataset.itemId === item);
  }
}

/* The items another one brings with it: the other end of a link shows it
   too, as on the console. */
function broughtAlong(items) {
  return new Set(items.flatMap((item) => item.alsoPlay.filter((uid) => uid !== item.id)));
}

export function renderService() {
  nameRundown();
  const list = $('serviceItems');
  const { items } = state.rundown;
  list.textContent = '';

  // No service open, or an empty one: the well stays empty, as the
  // console's does.
  if (!items.length) return;

  const brought = broughtAlong(items);
  let selectedStill = false;
  items.forEach((item) => {
    const uid = item.id || '';
    const divider = item.type === 'divider';
    const isLive = item.live || (!!uid && uid === state.program.item);
    const selected = !!uid && rundown.selected === uid;
    if (selected) selectedStill = true;

    if (divider) {
      const row = el('div', 'service-divider');
      row.dataset.itemId = uid;
      row.appendChild(el('span', 'divider-label', item.title || 'Section'));
      list.appendChild(row);
      return;
    }

    const row = el('div', 'list-item' + (isLive ? ' playing' : '')
      + (selected ? ' marquee-selected' : ''));
    row.dataset.itemId = uid;
    row.setAttribute('role', 'option');
    row.setAttribute('aria-selected', String(selected));

    const glyphName = TYPE_GLYPH[item.type] || '';
    const linked = item.alsoPlay.length > 0 || brought.has(uid);
    if (item.number) row.appendChild(el('span', 'row-num', `${item.number}.`));
    if (glyphName) row.appendChild(glyph(glyphName, 'row-ic'));
    row.appendChild(el('span', 'row-title', item.title || item.type));
    if (linked) row.appendChild(glyph('chain', 'svc-mark'));
    if (item.stack && stackTabsShown()) {
      const badge = stackBadge(item);
      if (badge) row.appendChild(badge);
    }
    bindServiceRow(row, uid);
    list.appendChild(row);
  });

  if (!selectedStill) rundown.selected = '';
}

function stackBadge(item) {
  const url = stackEntry(item.stack)?.iconUrl;
  return url ? picture(url, 'svc-mark-img') : null;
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
