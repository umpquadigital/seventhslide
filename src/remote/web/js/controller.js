// The centre column: what is live on this device's stack (its well: lines, a
// gallery, a picture), following it as it moves, the media clock and
// transport under it, and the controls above it (next and previous, Blank and
// Freeze of every output, auto-advance, the settings menu). A stack with a
// Preview shows its Preview beside it (preview.js).

import { $, clock, setPlayButton } from './dom.js';
import {
  advanceFor, cursor, focusedEntry, focusedStackId, globalBlank, globalFreeze, isAdvancing,
  stackTabsShown, state,
} from './state.js';
import { send } from './connection.js';
import { renderStackTabs } from './stacks.js';
import { wireMenu } from './menus.js';
import { makeWell } from './well.js';
import { followPreview, previewKeydown, renderPreview, resetPreviewFollow } from './preview.js';

let seekHeld = false;

/* What is live: the Program's well. */
const program = makeWell({
  box: $('u_lines'),
  side: 'program',
  sections: () => ({
    shown: state.program, lines: state.programLines, images: state.programImages,
  }),
  cursor,
  // Shown at once; the server's answer confirms it, or a refusal drops it.
  ask: (line) => { state.pendingCursor = line; },
  advancing: () => isAdvancing(focusedStackId()),
});

function toggleBlank() {
  send('show.blank');
}

function toggleFreeze() {
  send('show.freeze');
}

/* Shift+B / Shift+F: this device's stack, on every output. Whether anything
   is live on it is the server's to say (it refuses, and says why, when
   nothing is): the page hears of a take a moment after its words, even on a
   stack that held nothing before, and a key pressed just after one is meant
   for what was taken. */
function toggleStackBlank() {
  const stack = focusedStackId();
  if (stack) send('stack.blank', { stack });
}

function toggleStackFreeze() {
  const stack = focusedStackId();
  if (stack) send('stack.freeze', { stack });
}

/* A snapshot redraws everything: place the views again, without animating. */
export function resetFollow() {
  program.resetFollow();
  resetPreviewFollow();
}

export function renderLive() {
  const { title, playback, web: page } = state.program;
  $('mobileNavTitle').textContent = title || 'Controller';

  const blank = globalBlank();
  const freeze = globalFreeze();
  for (const id of BLANK_BUTTONS) $(id).classList.toggle('is-blank', blank);
  for (const id of FREEZE_BUTTONS) $(id).classList.toggle('is-freeze', freeze);

  renderStackTabs();
  renderVideoBar();

  // Video and audio share the transport; only video has a picture. A web
  // page has its own: the page before, and Reload.
  const transport = !!playback;
  const web = !transport && !!page;
  $('slideControls').hidden = transport || web;
  $('videoControls').hidden = !transport;
  $('webControls').hidden = !web;
  $('btnWebBack').disabled = !page?.canGoBack;
  setPlayButton($('btnVideoPlay'), !!playback?.playing);

  program.render();
  renderPreview();
}

// Each transport row's Blank and Freeze.
const BLANK_BUTTONS = ['btnBlank', 'btnBlankVideo', 'btnBlankWeb'];
const FREEZE_BUTTONS = ['btnFreeze', 'btnFreezeVideo', 'btnFreezeWeb'];

function renderVideoBar() {
  const { playback } = state.program;
  $('videoBar').hidden = !playback;
  if (!playback) return;
  const { positionSec, durationSec } = playback;
  $('videoPos').textContent = clock(positionSec);
  $('videoDur').textContent = clock(durationSec);
  if (!seekHeld) {
    $('videoSeek').value = durationSec > 0
      ? String(Math.round((positionSec / durationSec) * 1000)) : '0';
  }
}

export function renderAdvance() {
  const id = focusedStackId();
  const adv = advanceFor(id);
  const chip = $('btnAutoAdvance');
  const interval = $('autoAdvanceInterval');
  const loop = $('autoAdvanceLoop');
  chip.classList.toggle('is-on', !!(adv && adv.enabled));
  chip.disabled = !adv;
  if (!adv) return;
  if (document.activeElement !== interval) interval.value = String(adv.intervalSec);
  loop.checked = !!adv.loop;
}

/* ``sendTo(stack)`` for the focused stack, when it has auto-advance. Each
   sends only the setting the operator changed: the server keeps every one
   left out, so a change made meanwhile on the console is not written back.
   The arguments are written where they are sent, so commands.mjs reads
   them. */
function patchAdvance(sendTo) {
  const stack = focusedStackId();
  if (advanceFor(stack)) sendTo(stack);
}

/* Next or previous (``dir``) through what is live. On lines, the line it
   goes to shows at once: the server sends where each line goes. */
function step(dir) {
  const { step: at, stepCount } = state.program;
  // A build step on the slide: the line stays, so there is nothing to guess.
  const stepping = dir > 0 ? at + 1 < stepCount : at > 0;
  if (program.mode() === 'lines' && !stepping) {
    const to = program.target(dir);
    if (to < 0) return;
    state.pendingCursor = to;
    program.navigated();
    send(dir > 0 ? 'slide.next' : 'slide.previous');
    program.render();
    return;
  }
  program.navigated();
  send(dir > 0 ? 'slide.next' : 'slide.previous');
}

/* The controller's keys: next and previous (what is live), Blank and Freeze
   as on the console (B / F every output, Shift with them this device's
   stack, Shift+Esc lifts them all), and T, the take. */
export function controllerKeydown(e) {
  if (previewKeydown(e)) return;
  const key = e.key.toLowerCase();
  if (e.key === 'ArrowRight' || e.key === 'ArrowDown' || e.key === 'PageDown') {
    e.preventDefault();
    // A web page has no next.
    if ($('webControls').hidden) $('btnNext').click();
  } else if (e.key === 'ArrowLeft' || e.key === 'ArrowUp' || e.key === 'PageUp') {
    e.preventDefault();
    // A web page's Previous is the page before it.
    if (!$('webControls').hidden) $('btnWebBack').click();
    else $('btnPrev').click();
  } else if (key === 'b') {
    if (e.shiftKey) toggleStackBlank();
    else toggleBlank();
  } else if (key === 'f') {
    if (e.shiftKey) toggleStackFreeze();
    else toggleFreeze();
  } else if (e.key === 'Escape' && e.shiftKey) {
    send('show.clearBlankFreeze');
  }
}

export function wireController() {
  $('btnNext').onclick = () => step(+1);
  $('btnPrev').onclick = () => step(-1);
  for (const id of BLANK_BUTTONS) $(id).onclick = toggleBlank;
  for (const id of FREEZE_BUTTONS) $(id).onclick = toggleFreeze;
  $('btnWebBack').onclick = () => send('webPage.back');
  $('btnWebReload').onclick = () => send('webPage.reload');
  $('btnVideoPlay').onclick = () =>
    send(state.program.playback?.playing ? 'playback.pause' : 'playback.play');
  $('btnVideoRestart').onclick = () => send('playback.restart');
  $('videoSeek').addEventListener('pointerdown', () => { seekHeld = true; });
  // A press let go of without moving the bar fires no change, which would
  // leave it held and still. Let go of it here, once the change a move does
  // fire (in the same task as the release) has had its turn.
  const releaseSeek = () => {
    if (!seekHeld) return;
    setTimeout(() => {
      if (!seekHeld) return;
      seekHeld = false;
      renderVideoBar();
    }, 0);
  };
  document.addEventListener('pointerup', releaseSeek);
  document.addEventListener('pointercancel', releaseSeek);
  $('videoSeek').addEventListener('change', () => {
    seekHeld = false;
    const dur = state.program.playback?.durationSec ?? 0;
    send('playback.seek', { positionSec: (Number($('videoSeek').value) / 1000) * dur });
  });

  $('btnAutoAdvance').onclick = () => {
    const cur = advanceFor(focusedStackId());
    if (cur) {
      patchAdvance((stack) => send('stack.setAutoAdvance', { stack, enabled: !cur.enabled }));
    }
  };
  // What is not a number of seconds is not sent, and the field shows the
  // stack's again.
  $('autoAdvanceInterval').onchange = (e) => {
    const sec = Math.floor(Number(e.target.value));
    if (sec >= 1) {
      patchAdvance((stack) => send('stack.setAutoAdvance', { stack, intervalSec: sec }));
    } else {
      e.target.value = String(advanceFor(focusedStackId())?.intervalSec ?? '');
    }
  };
  $('autoAdvanceLoop').onchange = (e) =>
    patchAdvance((stack) => send('stack.setAutoAdvance', { stack, loop: e.target.checked }));
  $('autoScroll').onchange = (e) => {
    state.autoScroll = e.target.checked;
    if (state.autoScroll) {
      program.followCurrent(true);
      followPreview();
    }
  };

  // The Stacks section shows while the strip does.
  wireMenu($('ctrlSettingsBtn'), $('ctrlDropdown'), {
    onOpen: () => {
      $('ctrlMenuStacks').hidden = !stackTabsShown();
      const stack = focusedEntry();
      $('menuClearStack').disabled = !(stack && stack.live);
    },
  });

  // Clear stack clears what is live on this device's stack.
  $('menuClearStack').onclick = () => {
    const stack = focusedEntry();
    if (stack && stack.live) send('stack.clear', { stack: stack.id });
  };
  $('menuClearAllStacks').onclick = () => send('show.clear');
}
