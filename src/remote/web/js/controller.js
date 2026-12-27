// The centre column: what is live on this device's stack (its well: lines, a
// gallery, a picture, a web page's address), following it as it moves, the
// media clock and transport under it, and the controls above it (next and
// previous, Blank and Freeze of every output, auto-advance, the settings
// menu). A stack with a Preview shows its Preview beside it (preview.js).

import { $, clock, setPlayButton } from './dom.js';
import { advanceFor, focusedEntry, focusedStackId, stackTabsShown, state } from './state.js';
import { send } from './connection.js';
import { renderStackTabs } from './stacks.js';
import { wireMenu } from './menus.js';
import { makeWell } from './well.js';
import { preview, previewKeydown, renderPreview } from './preview.js';

let seekHeld = false;

/* What is live: the Program's well. */
const program = makeWell($('u_lines'), 'program');

/* A snapshot redraws everything: place the views again, without animating. */
export function resetFollow() {
  program.resetFollow();
  preview.resetFollow();
}

export function renderLive() {
  const { title, playback, web: page } = state.program;
  $('mobileNavTitle').textContent = title || 'Controller';

  const { blank, frozen } = state.show;
  $('btnBlank').classList.toggle('is-blank', blank);
  $('btnFreeze').classList.toggle('is-freeze', frozen);

  renderStackTabs();
  renderVideoBar();

  const media = !!playback;
  const web = !media && !!page;
  $('btnPrev').hidden = $('btnNext').hidden = media || web;
  $('btnVideoPlay').hidden = $('btnVideoRestart').hidden = !media;
  $('btnWebBack').hidden = $('btnWebReload').hidden = !web;
  $('btnWebBack').disabled = !page?.canGoBack;
  setPlayButton($('btnVideoPlay'), !!playback?.playing);

  program.render();
  renderPreview();
}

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

/* Next or previous (``dir``) through what is live. On lines, the line it
   goes to shows at once: the server sends where each line goes. */
function step(dir) {
  const { step: at, stepCount } = state.program;
  // A build step on the slide: the line stays, so there is nothing to guess.
  const stepping = dir > 0 ? at + 1 < stepCount : at > 0;
  const guess = program.mode() === 'lines' && !stepping;
  if (guess) {
    const to = program.target(dir);
    if (to < 0) return;
    state.asked.program = to;
  }
  program.navigated();
  send(dir > 0 ? 'slide.next' : 'slide.previous');
  if (guess) program.render();
}

/* The controller's keys: next and previous (what is live), Blank and Freeze
   as on the console (B / F every output, Shift with them this device's
   stack, Shift+Esc lifts them all), and T, the take. Whether anything is
   live on the stack is the server's to say: the page hears of a take a moment
   later, and a key pressed just after one is meant for what was taken. */
export function controllerKeydown(e) {
  // A browser's own shortcut.
  if (e.ctrlKey || e.metaKey || e.altKey) return;
  if (previewKeydown(e)) return;
  const key = e.key.toLowerCase();
  const stack = focusedStackId();
  if (e.key === 'ArrowRight' || e.key === 'ArrowDown' || e.key === 'PageDown') {
    e.preventDefault();
    // A web page has no next.
    if ($('btnWebBack').hidden) $('btnNext').click();
  } else if (e.key === 'ArrowLeft' || e.key === 'ArrowUp' || e.key === 'PageUp') {
    e.preventDefault();
    // A web page's Previous is the page before it.
    if (!$('btnWebBack').hidden) $('btnWebBack').click();
    else $('btnPrev').click();
  } else if (key === 'b') {
    if (!e.shiftKey) send('show.blank');
    else if (stack) send('stack.blank', { stack });
  } else if (key === 'f') {
    if (!e.shiftKey) send('show.freeze');
    else if (stack) send('stack.freeze', { stack });
  } else if (e.key === 'Escape' && e.shiftKey) {
    send('show.clearBlankFreeze');
  }
}

export function wireController() {
  $('btnNext').onclick = () => step(+1);
  $('btnPrev').onclick = () => step(-1);
  $('btnBlank').onclick = () => send('show.blank');
  $('btnFreeze').onclick = () => send('show.freeze');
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

  // Only the setting changed is sent: the server keeps every one left out,
  // so a change made meanwhile on the console is not written back.
  $('btnAutoAdvance').onclick = () => {
    const stack = focusedStackId();
    const cur = advanceFor(stack);
    if (cur) send('stack.setAutoAdvance', { stack, enabled: !cur.enabled });
  };
  // What is not a number of seconds is not sent, and the field shows the
  // stack's again.
  $('autoAdvanceInterval').onchange = (e) => {
    const stack = focusedStackId();
    const cur = advanceFor(stack);
    const sec = Math.floor(Number(e.target.value));
    if (sec < 1 || Number.isNaN(sec)) e.target.value = String(cur?.intervalSec ?? '');
    else if (cur) send('stack.setAutoAdvance', { stack, intervalSec: sec });
  };
  $('autoAdvanceLoop').onchange = (e) => {
    const stack = focusedStackId();
    if (advanceFor(stack)) send('stack.setAutoAdvance', { stack, loop: e.target.checked });
  };
  $('autoScroll').onchange = (e) => {
    if (!e.target.checked) return;
    program.followCurrent(true);
    preview.followCurrent(true);
  };

  // The Stacks section shows while the strip does.
  wireMenu($('ctrlSettingsBtn'), $('ctrlDropdown'), () => {
    $('ctrlMenuStacks').hidden = !stackTabsShown();
    const stack = focusedEntry();
    $('menuClearStack').disabled = !(stack && stack.live);
  });

  // Clear stack clears what is live on this device's stack.
  $('menuClearStack').onclick = () => {
    const stack = focusedEntry();
    if (stack && stack.live) send('stack.clear', { stack: stack.id });
  };
  $('menuClearAllStacks').onclick = () => send('show.clear');
}
