// Every remote command is answered for: each one in the
// protocol table (src/remote/remote_protocol.cpp) is sent by the bundled
// client or held to what it does by a bridge test
// (tests/test_session_remote_bridge.cpp). lint.mjs runs it.
//
//     node commands.mjs

import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const top = path.resolve(here, '..', '..');
const read = (rel) => fs.readFileSync(path.join(top, rel), 'utf8');

/** The table's commands: enum name to wire name. */
function protocolTable() {
  const table = new Map();
  for (const m of read('src/remote/remote_protocol.cpp').matchAll(/\{C::(\w+),\s*"(\w+)"/g)) {
    table.set(m[1], m[2]);
  }
  return table;
}

/** Wire names the client says anywhere as a string: a command it sends,
 *  directly or through a variable. */
function clientNames() {
  const dir = 'src/remote/web/js';
  const names = new Set();
  for (const file of fs.readdirSync(path.join(top, dir))) {
    for (const m of read(path.join(dir, file)).matchAll(/'(\w+)'/g)) names.add(m[1]);
  }
  return names;
}

function testedCommands() {
  return new Set([...read('tests/test_session_remote_bridge.cpp')
    .matchAll(/Command::(\w+)/g)].map((m) => m[1]));
}

export function checkCommands() {
  const table = protocolTable();
  const sent = clientNames();
  const tested = testedCommands();
  const problems = [];
  if (!table.size) problems.push('no commands found in remote_protocol.cpp');
  for (const [command, wire] of table) {
    const isSent = sent.has(wire);
    if (!isSent && !tested.has(command)) {
      problems.push(`${wire}: neither sent by the client nor tested in test_session_remote_bridge.cpp`);
    }
  }
  return problems;
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  const problems = checkCommands();
  for (const p of problems) console.error(p);
  process.exit(problems.length ? 1 : 0);
}
