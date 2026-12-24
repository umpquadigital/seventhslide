// Every picture width the client asks for (`width=` in a module's URLs) is one the
// server serves (`k_widths` in src/remote/remote_thumbs.cpp): it sends the
// nearest width it has, so a page asking for another gets what it did not ask
// for, and no browser says so. And every live source's id goes into its
// picture's path encoded twice (docs/API.md "Pictures"): encoded once, an id
// with slashes in it (`stream:srt://cam:9000`) is never found. lint.mjs runs
// it.

import { clientFiles, read } from './tree.mjs';

function serverWidths() {
  const list = read('src/remote/remote_thumbs.cpp').match(/k_widths\s*\{([^}]*)\}/);
  return new Set(list ? [...list[1].matchAll(/\d+/g)].map((m) => Number(m[0])) : []);
}

export function checkThumbs() {
  const widths = serverWidths();
  if (!widths.size) return ['no widths found in src/remote/remote_thumbs.cpp'];
  const problems = [];
  let asked = 0;
  for (const { file, text } of clientFiles('js')) {
    for (const m of text.matchAll(/[?&]width=(\d+)/g)) {
      asked += 1;
      if (!widths.has(Number(m[1]))) {
        problems.push(`${file}: asks for width=${m[1]}, which the server does not serve `
          + `(src/remote/remote_thumbs.cpp: ${[...widths].join(', ')})`);
      }
    }
    for (const m of text.matchAll(/thumbs\/live-source\/\$\{([^}]*)\}/g)) {
      if (!/^encodeURIComponent\(encodeURIComponent\(/.test(m[1])) {
        problems.push(`${file}: a live source's picture has its id as \${${m[1]}}, `
          + 'not encoded twice (docs/API.md "Pictures")');
      }
    }
  }
  if (!asked) problems.push('no picture widths found in the client (width=)');
  return problems;
}
