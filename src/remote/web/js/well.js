// One well of the Controller: what one side of this device's stack shows
// (its lines, a gallery, a picture, the app's mark), kept on its current line
// as it moves. The Program's well and the Preview's are two of these, each over
// its side's sections (program / programLines / programImages, or preview /
// previewLines / previewImages, which the server sends alike).

import { $, el, emptyNote, glyph, placeChildren, retryPicture } from './dom.js';
import { focusedStackId, isAdvancing, state } from './state.js';
import { send } from './connection.js';
import { verseKey } from './verse-keys.js';

const FOLLOW_ANCHOR = 0.37;

/* The well in ``box`` of ``side``: 'program' or 'preview'. */
export function makeWell(box, side) {
  const cued = side === 'preview';
  // Commands name the Preview; the Program is what they work by default.
  const sideArgs = cued ? { side: 'preview' } : {};
  // Keeping the current line in view: nav marks a move this device asked
  // for; line, item and deck (the build they are in) are the server's, as last
  // drawn. No deck: a snapshot came, and the view is not placed yet.
  const follow = { nav: false, line: null, item: null, deck: '' };

  function shown() { return state[side]; }
  function lines() { return state[`${side}Lines`]; }
  function images() { return state[`${side}Images`]; }

  /* The line it shows as current: one asked for, or the server's; -1 for
     none. */
  function cursor() { return state.asked[side] ?? shown().line ?? -1; }

  function command(name, args) {
    send(name, { ...args, ...sideArgs });
  }

  function pick(line) {
    state.asked[side] = line;
    render();
    command('slide.goTo', { line });
  }

  function setMode(mode) {
    box.classList.toggle('is-gallery', mode === 'images' || mode === 'freeform');
    box.classList.toggle('is-media', ['image-single', 'mark'].includes(mode));
    if (box.dataset.mode === mode) return false;
    box.dataset.mode = mode;
    box.replaceChildren();
    return true;
  }

  /* Nothing to show in words or pictures (nothing there, a video, audio, a
     web page, a live source): the app's mark, faint, as the console's
     Controller shows it. */
  function renderMark() {
    if (setMode('mark')) {
      const mark = el('div', 'well-mark');
      mark.appendChild(glyph('logo'));
      box.replaceChildren(mark);
    }
  }

  /* The slide each output shows at ``line``, by output id: each divides the
     lines its own way. */
  function slidesAtLine(line) {
    const at = {};
    for (const [output, slides] of Object.entries(lines().slides)) at[output] = slides[line] ?? 0;
    return at;
  }

  /* The slide each output shows now; of a line asked for, its slides before
     the server says so. */
  function currentSlides() {
    return cursor() === (shown().line ?? -1) ? shown().slides : slidesAtLine(cursor());
  }

  /* The line next (dir > 0) or prev moves to from ``line``, or -1. The
     server sends the target of every line, so a cursor it has not reached
     yet (a quick second tap) still gets the answer it will give. */
  function changeTarget(line, dir) {
    const { next, previous } = lines();
    return (dir > 0 ? next : previous)[line] ?? -1;
  }

  /* ``line`` is on the slide some output shows, and is not the current one. */
  function lineIsVisible(line, active) {
    if (line === active) return false;
    const showing = currentSlides();
    return Object.entries(slidesAtLine(line))
      .some(([output, slide]) => slide === showing[output]);
  }

  function lineClass(line, active) {
    let cls = 'lyric-line';
    if (line === active) cls += ' current';
    else if (line === changeTarget(active, +1)) cls += ' next-line';
    if (lineIsVisible(line, active)) cls += ' visible';
    return cls;
  }

  function fillLineEl(div, row, line, active) {
    div.className = lineClass(line, active);
    // The label as it comes: its narrow column ends a long one with an ellipsis.
    const label = div.querySelector('.line-label > span');
    const content = div.querySelector('.line-content');
    const labelText = row.label || '';
    if (label.textContent !== labelText) label.textContent = labelText;
    const body = row.text || '(empty)';
    if (content.textContent !== body) content.textContent = body;
    content.classList.toggle('is-empty', !row.text);
    // The keys work what is live.
    if (!cued) div.querySelector('.verse-key').textContent = verseKey(row.verse);
    div.onclick = () => pick(line);
  }

  function makeLineEl() {
    const div = el('div');
    const label = el('div', 'line-label');
    label.append(el('span'));
    div.append(label, el('div', 'line-content'));
    if (!cued) div.append(el('div', 'verse-key'));
    return div;
  }

  function renderLineMap() {
    const rows = lines().lines;
    const active = cursor();
    if (!rows.length) {
      renderMark();
      return;
    }
    setMode('lines');
    if (box.children.length !== rows.length) box.replaceChildren(...rows.map(makeLineEl));
    rows.forEach((row, line) => fillLineEl(box.children[line], row, line, active));
  }

  function patchThumb(btn, cell) {
    btn.className = 'img-thumb-ctrl' + (cell.active ? ' active' : '');
    const img = btn.querySelector('img');
    if (img.getAttribute('src') !== cell.src) img.src = cell.src;
    const num = btn.querySelector('.img-thumb-num');
    if (num.textContent !== cell.label) num.textContent = cell.label;
    btn.onclick = cell.onClick;
  }

  function makeThumb(key) {
    const btn = el('button');
    btn.dataset.key = key;
    // The number under it is what the button is called.
    const img = el('img');
    img.alt = '';
    img.decoding = 'async';
    img.loading = 'lazy';
    retryPicture(img);
    btn.append(img, el('span', 'img-thumb-num'));
    return btn;
  }

  /* Show a gallery (``mode``): one grid, a thumbnail for each of ``cells``. */
  function showThumbs(mode, cells) {
    if (setMode(mode)) box.replaceChildren(el('div', 'img-gallery-grid'));
    const grid = box.firstChild;
    const byKey = new Map([...grid.children].map((t) => [t.dataset.key, t]));
    placeChildren(grid, cells.map((cell) => {
      const thumb = byKey.get(cell.key) || makeThumb(cell.key);
      patchThumb(thumb, cell);
      return thumb;
    }));
  }

  /* A lone picture's frame, with a rim. */
  function makeMediaStage() {
    const stage = el('div', 'media-preview');
    const fit = el('div', 'media-fit');
    const img = el('img', 'media-preview-img');
    img.decoding = 'async';
    retryPicture(img);
    fit.append(img, el('div', 'media-rim'));
    stage.append(fit);
    return stage;
  }

  function renderImageGallery() {
    const { filenames: files, index } = images();
    if (!files.length) {
      if (setMode('empty')) box.replaceChildren(emptyNote('No images'));
      return;
    }
    const revision = `${state.boot}-${state.show.libraryRevision}`;
    if (files.length === 1) {
      const src = `/api/v1/thumbs/media/images/${encodeURIComponent(files[0])}?width=640`
        + `&revision=${revision}`;
      if (setMode('image-single')) box.replaceChildren(makeMediaStage());
      const img = box.querySelector('img');
      img.alt = files[0];
      if (img.getAttribute('src') !== src) img.src = src;
      return;
    }
    showThumbs('images', files.map((filename, i) => ({
      key: filename,
      src: `/api/v1/thumbs/media/images/${encodeURIComponent(filename)}?width=320`
        + `&revision=${revision}`,
      label: String(i + 1),
      active: i === index,
      onClick: () => command('slide.goTo', { line: i }),
    })));
  }

  function renderFreeformGallery() {
    const count = lines().lines.length;
    const active = cursor();
    const { step, stepCount } = shown();
    const out = state.outputs.primary;
    if (!count || !out) {
      renderLineMap();
      return;
    }
    // The deck, its side and its build name the slides, so a thumbnail
    // changes exactly when they do (the same slide index of another item is
    // another picture).
    const { stack, build } = lines();
    const rev = `${state.boot}-${build}`;
    const onSide = cued ? '&side=preview' : '';
    showThumbs('freeform', Array.from({ length: count }, (_, i) => ({
      key: `${out}:${stack}:${side}:${rev}:${i}`,
      src: `/api/v1/thumbs/output/${encodeURIComponent(out)}?width=320&slide=${i}`
        + `&stack=${encodeURIComponent(stack)}${onSide}&revision=${rev}`,
      // The current slide says where it is in its builds: "3 · step 2 of 3".
      label: i === active && stepCount > 1
        ? `${i + 1} · step ${step + 1} of ${stepCount}`
        : String(i + 1),
      active: i === active,
      onClick: () => pick(i),
    })));
  }

  /* Scroll so ``target`` sits at the follow anchor (a third of the way
     down), measured where it is: a long line wraps, so rows differ in
     height. */
  function scrollToFollow(target, smooth) {
    const top = target.getBoundingClientRect().top - box.getBoundingClientRect().top
      + box.scrollTop;
    const ideal = top - (box.clientHeight - target.offsetHeight) * FOLLOW_ANCHOR;
    const maxY = Math.max(0, box.scrollHeight - box.clientHeight);
    const y = Math.max(0, Math.min(ideal, maxY));
    if (Math.abs(box.scrollTop - y) < 1) return;
    if (smooth) box.scrollTo({ top: y, behavior: 'smooth' });
    else box.scrollTop = y;
  }

  function followCurrent(animated) {
    if (!$('autoScroll').checked) return;
    const reduce = window.matchMedia('(prefers-reduced-motion: reduce)').matches;
    const target = box.querySelector('.lyric-line.current, .img-thumb-ctrl.active');
    if (target) scrollToFollow(target, animated && !reduce);
  }

  function followAfterRender() {
    const { line, item } = shown();
    const deck = `${lines().stack}:${lines().build}`;
    const placed = deck === follow.deck;
    const moved = line !== follow.line || item !== follow.item;
    Object.assign(follow, { line, item, deck });
    if (!placed) {
      // Other rows in the box (a take, something sent, a new build of what is
      // there), or a snapshot: placed on the current line at once.
      followCurrent(false);
    } else if (follow.nav || (moved && !cued && isAdvancing(focusedStackId()))) {
      follow.nav = false;
      followCurrent(true);
    }
  }

  /* Draw what the side shows. */
  function render() {
    const s = shown();
    // A folder whose pictures are all gone still says so.
    if (images().filenames.length || s.content === 'image') {
      renderImageGallery();
    } else if (s.playback || s.web || s.liveSource) {
      renderMark();
    } else if (s.gallery) {
      renderFreeformGallery();
    } else {
      renderLineMap();
    }
    followAfterRender();
  }

  return {
    render,
    /* What it shows now: 'lines', 'images', 'freeform', 'mark', ... */
    mode: () => box.dataset.mode,
    /* Where next (dir > 0) or previous goes from its current line, or -1. */
    target: (dir) => changeTarget(cursor(), dir),
    /* A move this device asks for: followed when it lands. */
    navigated() { follow.nav = true; },
    resetFollow() { follow.deck = ''; },
    followCurrent,
    command,
  };
}
