// The stack tabs above the controller, and "+N more" when they do not fit.

import { $, el, picture, placeChildren } from './dom.js';
import { focusedStackId, heldStacks, isAdvancing } from './state.js';
import { send } from './connection.js';
import { closeMenu, menuOpen, wireMenu } from './menus.js';

export function renderStackTabs() {
  const nav = $('stackTabs');
  // A tab for each stack with something live or cued, from the first, as the
  // console's strip.
  const held = heldStacks();
  nav.hidden = !held.length;
  const existing = new Map([...nav.children].map((tab) => [tab.dataset.stackId, tab]));
  const tabs = held.map((stack) => {
    const btn = existing.get(stack.id) || makeStackTab(stack.id);
    const active = stack.id === focusedStackId();
    btn.className = 'stack-tab' + (active ? ' is-active' : '')
      + (stack.blank ? ' is-blank' : '') + (stack.frozen ? ' is-frozen' : '');

    // Two tints ship with every stack, so the glyph can carry focus the way
    // the desktop strip does.
    const icon = btn.querySelector('img');
    const iconUrl = active ? stack.iconUrlActive : stack.iconUrlIdle;
    if (icon.getAttribute('src') !== iconUrl) icon.src = iconUrl;

    // The inner span carries the text; the outer one reserves the semibold
    // width through data-label, so focus never changes a tab's width.
    const name = btn.querySelector('.tab-name');
    const label = stack.name || stack.id;
    if (name.dataset.label !== label) {
      name.dataset.label = label;
      name.firstChild.textContent = label;
    }

    showDot(btn, isAdvancing(stack.id));
    return btn;
  });
  placeChildren(nav, tabs);
  // Fitted now, not on the next frame: reading offsetWidth flushes layout, so
  // the fit already sees the tabs this render just produced. A rAF would
  // strand a backgrounded phone with a stale fit until it next got a frame.
  layoutStackTabs();
}

/// The advancing dot on ``btn`` while ``on``.
function showDot(btn, on) {
  const dot = btn.querySelector('.adv-dot');
  if (on && !dot) btn.appendChild(el('span', 'adv-dot'));
  else if (!on && dot) dot.remove();
}

/// Gap between tabs and before "+N more". Mirrors .stack-strip / .stack-tabs.
const STACK_TAB_GAP = 3;
/// The stacks behind "+N more", in stack order, from the last fit.
let stackOverflow = [];

/// Decide which stacks get a tab and which go behind "+N more". The fit reads
/// the strip's width and stack order only, never focus, so focusing a tab
/// restyles it without moving anything. Tab widths already reserve their
/// semibold names, so no focus state can change the result.
function layoutStackTabs() {
  const strip = $('stackStrip');
  const more = $('stackMore');
  const tabs = [...$('stackTabs').children];
  tabs.forEach((t) => { t.hidden = false; });
  more.hidden = false;
  const moreWidth = more.offsetWidth + STACK_TAB_GAP;
  const widths = tabs.map((t) => t.offsetWidth);
  const avail = strip.clientWidth;
  const total = widths.reduce((a, w) => a + w, 0) + STACK_TAB_GAP * (widths.length - 1);
  let count = widths.length;
  if (total > avail) {
    count = 0;
    let used = 0;
    for (const w of widths) {
      const next = used + w + (count ? STACK_TAB_GAP : 0);
      if (next > avail - moreWidth) break;
      used = next;
      count += 1;
    }
  }
  tabs.forEach((t, i) => { t.hidden = i >= count; });
  // The tabs are these stacks, in this order: every change of them draws the tabs.
  stackOverflow = heldStacks().slice(count);
  more.hidden = !stackOverflow.length;
  if (more.hidden) {
    if (menuOpen($('stackMoreMenu'))) closeMenu();
    return;
  }

  const btn = $('stackMoreBtn');
  btn.classList.toggle('is-lit', stackOverflow.some((s) => s.id === focusedStackId()));
  $('stackMoreLabel').textContent = `+${stackOverflow.length} more`;

  // What the stacks behind it say on their tabs: advancing.
  showDot(btn, stackOverflow.some((s) => isAdvancing(s.id)));
  if (menuOpen($('stackMoreMenu'))) fillStackMoreMenu();
}

function fillStackMoreMenu() {
  const menu = $('stackMoreMenu');
  menu.textContent = '';
  for (const stack of stackOverflow) {
    const chosen = stack.id === focusedStackId();
    const item = el('button', 'menu-item' + (chosen ? ' is-chosen' : ''));
    item.setAttribute('role', 'menuitemradio');
    item.setAttribute('aria-checked', String(chosen));
    item.append(picture(chosen ? stack.iconUrlActive : stack.iconUrlIdle),
      el('span', 'menu-label', stack.name || stack.id));
    if (isAdvancing(stack.id)) item.appendChild(el('span', 'menu-tag', 'Auto'));
    if (stack.cued) item.appendChild(el('span', 'menu-tag', 'Cued'));
    if (stack.blank) item.appendChild(el('span', 'menu-tag is-blank', 'Blank'));
    if (stack.frozen) item.appendChild(el('span', 'menu-tag is-frozen', 'Frozen'));
    item.onclick = () => send('tab.select', { stack: stack.id });
    menu.appendChild(item);
  }
}

/// The tab of stack ``id``, its icon and name still to be set.
///
/// A 26px tab is too small to hold two targets, so it does one thing and the
/// whole tab is that target. Shift or middle clears it (what is live, or with
/// nothing live what is cued), everything else focuses; the strip looks
/// identical either way, so an incidental modifier press changes nothing on
/// screen while the room is watching. Touch has no modifier, so there the
/// menu's Clear stack and the Preview's Clear are the only routes - which is
/// the safer default for a phone held mid-service anyway.
function makeStackTab(id) {
  const btn = el('button');
  btn.dataset.stackId = id;
  const icon = el('img');
  icon.alt = '';
  const name = el('span', 'tab-name');
  name.appendChild(el('span'));
  btn.append(icon, name);
  btn.onclick = (e) => {
    if (e.shiftKey) send('stack.clear', { stack: id, side: 'either' });
    else send('tab.select', { stack: id });
  };
  btn.onauxclick = (e) => {
    if (e.button !== 1) return;
    e.preventDefault();
    send('stack.clear', { stack: id, side: 'either' });
  };
  return btn;
}

export function wireStacks() {
  // The strip's width moves for more reasons than a window resize - the drawer,
  // an orientation flip, the tools growing a chip. Watching the box itself
  // catches all of them, and the fit only toggles what's inside it, so no loop.
  new ResizeObserver(layoutStackTabs).observe($('stackStrip'));
  wireMenu($('stackMoreBtn'), $('stackMoreMenu'), { onOpen: fillStackMoreMenu });
}
