// Every glyph the client draws is in the app's table (src/app/glyphs.cpp),
// whose sprite the server puts in the page: a name missing there draws
// nothing, and no browser says so. lint.mjs runs it.
//
// The client names a glyph as `#ic-NAME` in index.html; in a module, as the
// first argument of `glyph('NAME'`, `thumbBox('NAME'` or `arrowButton('NAME'`,
// or as a value of an object it calls `..._GLYPH` / `..._GLYPHS`.

import { clientFiles, read } from './tree.mjs';

function tableNames() {
  return new Set([...read('src/app/glyphs.cpp')
    .matchAll(/^\s*\{"([\w/]+)",\s*(?:Stroke|Fill|Solid|Raw)\b/gm)]
    .map((m) => m[1]));
}

/** Each glyph name the client uses, with where. */
function clientNames() {
  const used = [];
  for (const m of read('src/remote/web/index.html').matchAll(/#ic-([\w/]+)/g)) {
    used.push({ name: m[1], where: 'index.html' });
  }
  for (const { file, text } of clientFiles('js')) {
    for (const m of text.matchAll(/\b(?:glyph|thumbBox|arrowButton)\(\s*'([\w/]+)'/g)) {
      used.push({ name: m[1], where: file });
    }
    for (const block of text.matchAll(/_GLYPHS?\s*=\s*\{([^}]*)\}/g)) {
      for (const m of block[1].matchAll(/:\s*'([\w/]+)'/g)) used.push({ name: m[1], where: file });
    }
  }
  return used;
}

export function checkGlyphs() {
  const table = tableNames();
  if (!table.size) return ['no glyphs found in src/app/glyphs.cpp'];
  return clientNames()
    .filter(({ name }) => !table.has(name))
    .map(({ name, where }) => `${where}: glyph "${name}" is not in src/app/glyphs.cpp`);
}
