// The Bibles tab: which Bible, the reference typed and the book names
// suggested for it, and the chapter's verses to choose and play.

import { $, TYPING_PAUSE_MS, el, emptyNote } from './dom.js';
import { api, send } from './connection.js';
import { clearChosen, makeRow, renderBibles, syncLibToolbar } from './library.js';
import { wireMenu } from './menus.js';

// The Bible and chapter shown, the Bibles there are, the chapter's verses,
// the reference they answer (null none), the book names suggested, and if a
// reference found nothing, the server's reason. The reference typed is the
// field's (typedReference).
const bible = {
  current: { id: '', name: '', book: '', chapter: 0 },
  list: [],
  verses: [],
  resolvedFor: null,
  // Each {name, reference}: the reference picking it makes of suggestedFor.
  suggestions: [],
  suggestedFor: '',
  suggestIndex: 0,
  reason: '',
};

function typedReference() {
  return $('bibleQuickRef').value;
}

export async function ensureBibles() {
  const body = await api('/api/v1/library/bibles?q=&offset=0&limit=50');
  bible.list = (body.rows || []).filter((b) => b.id);
  // A Bible the list no longer has (another library was opened) is no
  // choice: the first one is chosen instead.
  const known = bible.list.some((b) => b.id === bible.current.id);
  if (!known && bible.list[0]) {
    bible.current = {
      id: bible.list[0].id, name: bible.list[0].name, book: '', chapter: 0,
    };
  }
}

export function renderBibleVerses(list) {
  if (!bible.list.length) {
    list.appendChild(emptyNote('No Bibles imported'));
    return;
  }
  if (!bible.verses.length && bible.reason) {
    list.appendChild(emptyNote(bible.reason));
    return;
  }
  for (const v of bible.verses) {
    const { id, book, chapter } = bible.current;
    list.appendChild(makeRow({
      cls: 'verse-item',
      thumb: el('span', 'verse-num', String(v.verse)),
      title: v.text,
      key: `verse:${id}:${book}:${chapter}:${v.verse}`,
      activate: () => send('bible.play', {
        bible: id, book, chapter, verseStart: v.verse, verseEnd: v.verse,
      }),
    }));
  }
}

let bibleSearchGen = 0;
// The lookup waiting for typing to pause.
let bibleSearchTimer = null;

/* Look up the reference as it reads now, in place of any lookup waiting or
   on its way. The passage found opens at its first verse, or with
   ``keepPlace`` where the list is scrolled to. */
export async function liveBibleSearch({ keepPlace = false } = {}) {
  const gen = ++bibleSearchGen;
  clearTimeout(bibleSearchTimer);
  closeBibleSuggest();
  bible.resolvedFor = null;
  bible.reason = '';
  bible.verses = [];
  clearChosen();
  if (!bible.current.id) {
    renderBibles();
    return;
  }
  const reference = typedReference();
  if (!reference.trim()) {
    bible.suggestions = [];
    renderBibles();
    return;
  }
  const ack = await send('bible.resolve', { bible: bible.current.id, reference });
  if (gen !== bibleSearchGen) return;
  const data = ack.data || {};
  if (data.found) {
    bible.resolvedFor = reference;
    bible.current.book = data.book;
    bible.current.chapter = data.chapter;
    bible.verses = data.verses;
    bible.suggestions = [];
    closeBibleSuggest();
    renderBibles({ top: !keepPlace });
    return;
  }
  const books = await bibleBooksFor(reference);
  if (gen !== bibleSearchGen) return;
  // For someone typing, not for a reference left in the field.
  bible.suggestions = document.activeElement === $('bibleQuickRef') ? books : [];
  bible.suggestedFor = reference;
  bible.suggestIndex = 0;
  // Typed on since: the lookup waiting for the pause shows its own.
  if (typedReference() === reference) renderBibleSuggest();
  // Books to choose from answer a reference still being typed; without
  // them, say why it found nothing (or why it was not looked up).
  if (!bible.suggestions.length) bible.reason = data.message || ack.error || '';
  renderBibles();
}

/** The books to offer for ``reference`` as typed; [] for none. */
async function bibleBooksFor(reference) {
  const ack = await send('bible.suggestBooks', { bible: bible.current.id, reference });
  return (ack.data && ack.data.books) || [];
}

function renderBibleSuggest() {
  const box = $('bibleSuggest');
  box.textContent = '';
  if (!bible.suggestions.length) {
    closeBibleSuggest();
    return;
  }
  bible.suggestions.forEach((book, i) => {
    const btn = el('button', 'menu-item' + (i === bible.suggestIndex ? ' is-current' : ''), book.name);
    btn.setAttribute('role', 'option');
    btn.setAttribute('aria-selected', String(i === bible.suggestIndex));
    btn.onmouseenter = () => {
      bible.suggestIndex = i;
      for (const option of box.querySelectorAll('.menu-item')) option.classList.remove('is-current');
      btn.classList.add('is-current');
    };
    btn.onclick = () => acceptBibleSuggestion(book);
    box.appendChild(btn);
  });
  box.classList.add('open');
}

async function acceptBibleSuggestion(book) {
  let picked = book;
  let askedFor = bible.suggestedFor;
  // Typed on since the books came: the book goes into the reference as it
  // reads now, asked again until nothing more is typed while asking. A
  // book it no longer offers is typed in full already, and the reference
  // stays as it is.
  while (picked && askedFor !== typedReference()) {
    askedFor = typedReference();
    const books = await bibleBooksFor(askedFor);
    picked = books.find((b) => b.name === book.name);
  }
  const input = $('bibleQuickRef');
  if (picked) input.value = picked.reference;
  input.focus();
  bible.suggestions = [];
  closeBibleSuggest();
  liveBibleSearch();
}

function closeBibleSuggest() {
  const box = $('bibleSuggest');
  box.classList.remove('open');
  box.textContent = '';
}

/* The Bible menu's rows: the Bibles switched on, the one shown chosen. */
function fillBibleMenu() {
  closeBibleSuggest();
  const menu = $('bibleMenu');
  menu.textContent = '';
  for (const b of bible.list) {
    const btn = el('button', 'menu-item' + (b.id === bible.current.id ? ' is-chosen' : ''), b.name);
    btn.setAttribute('role', 'menuitemradio');
    btn.setAttribute('aria-checked', String(b.id === bible.current.id));
    btn.onclick = () => pickBible(b.id, b.name);
    menu.appendChild(btn);
  }
}

function pickBible(id, name) {
  bible.current = { id, name, book: '', chapter: 0 };
  bible.suggestions = [];
  syncLibToolbar();
  // A passage shown stays where it is scrolled as its Bible changes.
  liveBibleSearch({ keepPlace: bible.resolvedFor === typedReference() });
}

/* Enter: play the reference as it reads now, or put the highlighted book in
   it. What was found or suggested for an earlier one is no answer to it. */
async function quickBibleSearch() {
  const reference = typedReference();
  const book = bible.suggestions[bible.suggestIndex];
  if (book && bible.suggestedFor === reference) {
    acceptBibleSuggestion(book);
    return;
  }
  if (bible.resolvedFor !== reference) await liveBibleSearch();
  if (bible.resolvedFor !== reference) {
    // Typed on since the books came: the one highlighted, if still offered.
    const offered = book && bible.suggestedFor === reference
      && bible.suggestions.find((b) => b.name === book.name);
    if (offered) acceptBibleSuggestion(offered);
    return;
  }
  const start = bible.verses[0].verse;
  const end = bible.verses[bible.verses.length - 1].verse;
  send('bible.play', {
    bible: bible.current.id, book: bible.current.book, chapter: bible.current.chapter,
    verseStart: start, verseEnd: end,
  });
}

export function wireBible() {
  $('bibleQuickRef').addEventListener('input', () => {
    clearTimeout(bibleSearchTimer);
    bibleSearchTimer = setTimeout(liveBibleSearch, TYPING_PAUSE_MS);
  });
  $('bibleQuickRef').addEventListener('keydown', (e) => {
    if (e.key === 'ArrowDown' && bible.suggestions.length) {
      e.preventDefault();
      bible.suggestIndex = Math.min(
        bible.suggestions.length - 1, bible.suggestIndex + 1);
      renderBibleSuggest();
    } else if (e.key === 'ArrowUp' && bible.suggestions.length) {
      e.preventDefault();
      bible.suggestIndex = Math.max(0, bible.suggestIndex - 1);
      renderBibleSuggest();
    } else if (e.key === 'Tab' && e.shiftKey) {
      // Back a field, as the browser takes it.
      bible.suggestions = [];
      closeBibleSuggest();
    } else if (e.key === 'Tab' && bible.suggestions.length) {
      e.preventDefault();
      acceptBibleSuggestion(bible.suggestions[bible.suggestIndex]);
    } else if (e.key === 'Enter') {
      e.preventDefault();
      quickBibleSearch();
    } else if (e.key === 'Escape' && bible.suggestions.length) {
      e.preventDefault();
      bible.suggestions = [];
      closeBibleSuggest();
    }
  });
  $('bibleSearchClear').onclick = () => {
    $('bibleQuickRef').value = '';
    $('bibleQuickRef').focus();
    liveBibleSearch();
  };
  wireMenu($('bibleSelectBtn'), $('bibleMenu'), fillBibleMenu);
  document.addEventListener('click', (e) => {
    if (!$('bibleSearchField').contains(e.target)) closeBibleSuggest();
  });
}

/* The Bibles tab's part of the library toolbar: the Bible chosen. */
export function syncBibleToolbar() {
  $('bibleSelectLabel').textContent = bible.current.name || 'Select bible…';
}
