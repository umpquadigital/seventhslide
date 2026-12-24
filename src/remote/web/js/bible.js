// The Bibles tab: which Bible, the reference typed and the book names
// suggested for it, and the chapter's verses to choose and play.

import { $, TYPING_PAUSE_MS, el, emptyNote, paintSelected } from './dom.js';
import { api, send } from './connection.js';
import { makeRow, renderLibrary, syncLibToolbar } from './library.js';
import { closeMenu, menuOpen, wireMenu } from './menus.js';

// The Bible and chapter shown, the reference typed, the Bibles there are,
// the chapter's verses and the one chosen (0 none), the reference they
// answer (null none), the book names suggested, and if a reference found
// nothing, the server's reason.
const bible = {
  current: { id: '', name: '', book: '', chapter: 0 },
  search: '',
  list: [],
  verses: [],
  selected: 0,
  resolvedFor: null,
  // Each {name, reference}: the reference picking it makes of suggestedFor.
  suggestions: [],
  suggestedFor: '',
  suggestIndex: 0,
  reason: '',
};

export async function ensureBibles(force) {
  if (force || !bible.list.length) {
    const body = await api('/api/v1/library/bibles?q=&offset=0&limit=50');
    bible.list = (body.rows || []).filter((b) => b.id);
  }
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
    const row = makeRow({
      cls: 'verse-item',
      thumb: el('span', 'verse-num', String(v.verse)),
      title: v.text || '',
      key: `verse:${id}:${book}:${chapter}:${v.verse}`,
      isChosen: () => bible.selected === v.verse,
      choose: () => {
        bible.selected = v.verse;
        paintBibleSelection();
      },
      activate: () => {
        if (!book || !chapter) return;
        send('bible.play', {
          bible: id, book, chapter, verseStart: v.verse, verseEnd: v.verse,
        });
      },
    });
    row.dataset.verse = String(v.verse);
    list.appendChild(row);
  }
}

function paintBibleSelection() {
  paintSelected(document.querySelectorAll('#libList .verse-item'),
    (row) => Number(row.dataset.verse) === bible.selected);
}

let bibleSearchGen = 0;
// The lookup waiting for typing to pause.
let bibleSearchTimer = null;

/* Look up the reference as it reads now, in place of any lookup waiting or
   on its way. */
export async function liveBibleSearch() {
  const gen = ++bibleSearchGen;
  clearTimeout(bibleSearchTimer);
  closeBibleSuggest();
  bible.resolvedFor = null;
  bible.reason = '';
  bible.verses = [];
  bible.selected = 0;
  if (!bible.current.id) {
    renderLibrary();
    return;
  }
  const reference = bible.search;
  if (!reference.trim()) {
    bible.suggestions = [];
    renderLibrary();
    return;
  }
  const ack = await send('bible.resolve', { bible: bible.current.id, reference });
  if (gen !== bibleSearchGen) return;
  const data = ack.data || {};
  if (data.found) {
    bible.resolvedFor = reference;
    bible.current.book = data.book;
    bible.current.chapter = data.chapter;
    bible.verses = data.verses || [];
    bible.selected = 0;
    bible.suggestions = [];
    closeBibleSuggest();
    renderLibrary();
    return;
  }
  const books = await bibleBooksFor(reference);
  if (gen !== bibleSearchGen) return;
  bible.suggestions = books;
  bible.suggestedFor = reference;
  bible.suggestIndex = 0;
  // Typed on since: the lookup waiting for the pause shows its own.
  if (bible.search === reference) renderBibleSuggest();
  // Books to choose from answer a reference still being typed; without
  // them, say why it found nothing (or why it was not looked up).
  if (!bible.suggestions.length) bible.reason = data.message || ack.error || '';
  renderLibrary();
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
    btn.onclick = (e) => {
      e.preventDefault();
      acceptBibleSuggestion(book);
    };
    box.appendChild(btn);
  });
  box.hidden = false;
  box.classList.add('open');
}

async function acceptBibleSuggestion(book) {
  let picked = book;
  let askedFor = bible.suggestedFor;
  // Typed on since the books came: the book goes into the reference as it
  // reads now, asked again until nothing more is typed while asking. A
  // book it no longer offers is typed in full already, and the reference
  // stays as it is.
  while (picked && askedFor !== bible.search) {
    askedFor = bible.search;
    const books = await bibleBooksFor(askedFor);
    picked = books.find((b) => b.name === book.name);
  }
  const input = $('bibleQuickRef');
  if (picked) {
    bible.search = picked.reference;
    input.value = bible.search;
  }
  input.focus();
  $('bibleSearchClear').hidden = !bible.search;
  bible.suggestions = [];
  closeBibleSuggest();
  liveBibleSearch();
}

export function closeBibleSuggest() {
  const box = $('bibleSuggest');
  box.hidden = true;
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

export function closeBibleMenu() {
  if (menuOpen($('bibleMenu'))) closeMenu();
}

function pickBible(id, name) {
  bible.current = { id, name, book: '', chapter: 0 };
  bible.suggestions = [];
  syncLibToolbar();
  liveBibleSearch();
}

/* Enter: play the reference as it reads now, or put the highlighted book in
   it. What was found or suggested for an earlier one is no answer to it. */
async function quickBibleSearch() {
  const reference = bible.search;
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
  if (!bible.verses.length) return;
  const start = bible.verses[0].verse;
  const end = bible.verses[bible.verses.length - 1].verse;
  send('bible.play', {
    bible: bible.current.id, book: bible.current.book, chapter: bible.current.chapter,
    verseStart: start, verseEnd: end,
  });
}

export function wireBible() {
  $('bibleQuickRef').addEventListener('input', (e) => {
    bible.search = e.target.value;
    $('bibleSearchClear').hidden = !bible.search;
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
    bible.search = '';
    $('bibleQuickRef').value = '';
    $('bibleSearchClear').hidden = true;
    $('bibleQuickRef').focus();
    liveBibleSearch();
  };
  wireMenu($('bibleSelectBtn'), $('bibleMenu'), { onOpen: fillBibleMenu });
  document.addEventListener('click', (e) => {
    if (!$('bibleSearchField').contains(e.target)) closeBibleSuggest();
  });
}

/* The Bibles tab's part of the library toolbar: the Bible chosen and the
   reference typed. */
export function syncBibleToolbar() {
  $('bibleSelectLabel').textContent = bible.current.name || 'Select bible…';
  const ref = $('bibleQuickRef');
  if (ref.value !== bible.search) ref.value = bible.search;
  $('bibleSearchClear').hidden = !bible.search;
}
