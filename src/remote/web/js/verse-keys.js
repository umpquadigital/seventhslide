// The keys that go to a verse of a song, as on the console
// (src/ui/js/SectionKeys.js): Alt, or Option on a Mac, with a letter. Each asks
// for a verse code; a letter alone is any verse of its type.

const VERSES = {
  A: 'v1', S: 'v2', D: 'v3', F: 'v4', G: 'v5', H: 'v6',
  C: 'c1', X: 'c2', Z: 'c3',
  B: 'b1', N: 'b2', M: 'b3',
  P: 'p', I: 'i', O: 'e', T: 'o',
};

const ALT = navigator.platform.startsWith('Mac') ? '⌥' : 'Alt+';

/* What the key pressed asks for; undefined for one that asks for none. Read
   by keyCode, the letter printed on the key: with Option held, ``key`` is what
   it types (ç) or "Dead", and ``code`` is where the key is, whatever its
   letter. 229 is a key an input method has taken. */
export function verseOf(e) {
  return VERSES[e.keyCode === 229 ? e.code.replace('Key', '') : String.fromCharCode(e.keyCode)];
}

/* The key that goes to ``verse`` ("v1"), as it is written here; empty when
   none does. */
export function verseKey(verse) {
  const key = Object.keys(VERSES)
    .find((letter) => VERSES[letter] === verse || VERSES[letter] === verse?.[0]);
  return key ? ALT + key : '';
}
