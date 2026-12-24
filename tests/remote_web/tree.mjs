// The source tree, as the lint's checks read it.

import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const top = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..', '..');
const web = 'src/remote/web';

/** The file ``rel``, from the top of the tree. */
export const read = (rel) => fs.readFileSync(path.join(top, rel), 'utf8');

/** The web remote's files in its folder ``dir``: each ``{ file, text }``. */
export const clientFiles = (dir) => fs.readdirSync(path.join(top, web, dir))
  .map((file) => ({ file, text: read(`${web}/${dir}/${file}`) }));
