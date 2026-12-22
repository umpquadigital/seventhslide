// The service rundown: the service the console has open, and choosing and
// playing its items. The remote plays a service; choosing and editing one
// stay on the console.

import { $, el, glyph, paintSelected, picture } from './dom.js';
import { state } from './state.js';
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
  const s = state.session;
  const name = s.openServiceId && s.openServiceName;
  $('serviceItems').setAttribute('aria-label', name || 'Service');
}

export function patchServiceChrome() {
  const s = state.session;
  nameRundown();
  const liveIndex = s.serviceItemIndex;
  for (const row of $('serviceItems').querySelectorAll('[data-idx]')) {
    row.classList.toggle('playing', Number(row.dataset.idx) === liveIndex);
  }
}

export function renderService() {
  nameRundown();
  const list = $('serviceItems');
  const { items } = state.service;
  const liveIndex = state.session.serviceItemIndex;
  list.textContent = '';

  // No service open, or an empty one: the well stays empty, as the
  // console's does.
  if (!items.length) return;

  let selectedStill = false;
  items.forEach((item, index) => {
    const divider = item.itemType === 'divider';
    const isLive = item.selected || index === liveIndex;
    const selected = !!item.itemId && rundown.selected === item.itemId;
    if (selected) selectedStill = true;

    if (divider) {
      const row = el('div', 'service-divider');
      row.dataset.itemId = item.itemId;
      row.dataset.idx = String(index);
      row.appendChild(el('span', 'divider-label', item.title || 'Section'));
      list.appendChild(row);
      return;
    }

    const row = el('div', 'list-item' + (isLive ? ' playing' : '')
      + (selected ? ' marquee-selected' : ''));
    row.dataset.itemId = item.itemId;
    row.dataset.idx = String(index);
    row.setAttribute('role', 'option');
    row.setAttribute('aria-selected', String(selected));

    const glyphName = TYPE_GLYPH[item.itemType] || '';
    const linked = (Array.isArray(item.alsoPlayIds) && item.alsoPlayIds.length)
      || (Array.isArray(item.alsoPlayWith) && item.alsoPlayWith.length);
    if (item.displayNumber) row.appendChild(el('span', 'row-num', `${item.displayNumber}.`));
    if (glyphName) row.appendChild(glyph(glyphName, 'row-ic'));
    row.appendChild(el('span', 'row-title', item.title || item.itemType));
    if (linked) row.appendChild(glyph('chain', 'svc-mark'));
    if (item.stackId && state.stacks.showStackTabs) {
      const badge = stackBadge(item);
      if (badge) row.appendChild(badge);
    }
    bindServiceRow(row, item, index);
    list.appendChild(row);
  });

  if (!selectedStill) rundown.selected = '';
}

function stackBadge(item) {
  const def = state.stacks.defs.find((d) => d.id === item.stackId);
  const url = def && def.iconUrl;
  if (!url) return null;
  return picture(url, 'svc-mark-img');
}

function bindServiceRow(row, item, index) {
  row.onclick = (e) => {
    const key = item.itemId;
    selectOrActivate(e, `svc:${key}`,
      () => rundown.selected === key,
      () => {
        rundown.selected = key;
        paintRundownSelection();
      },
      () => send('selectServiceItem', { index }));
  };
}

function paintRundownSelection() {
  paintSelected($('serviceItems').querySelectorAll('.list-item[data-item-id]'),
    (row) => !!rundown.selected && row.dataset.itemId === rundown.selected);
}
