// Every remote command is answered for: each one the API has
// (fixtures/remote/schema.json, which a C++ test keeps as the program has
// it) is sent by the bundled client or held to what it does by a bridge test
// (tests/test_session_remote_bridge.cpp, by its enumerator: `SlideGoTo` for
// slide.goTo). What the client sends is a command the API has, with the
// arguments it takes, and one the web remote may send with them
// (fixtures/remote/pin_access.json, which a C++ test keeps as the program has
// it); and the web remote may send nothing the client does not. Every message
// type the client handles is one docs/API.md describes. lint.mjs runs it.
//
// The client names each command and its arguments where it sends them
// (`send('slide.goTo', { line })`, or `command(...)` in a well, which adds the
// side), so they can be read here.
//
//     node commands.mjs

import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const top = path.resolve(here, '..', '..');
const read = (rel) => fs.readFileSync(path.join(top, rel), 'utf8');

/** The API's commands: wire name to its arguments. */
function schemaCommands() {
  return new Map(JSON.parse(read('fixtures/remote/schema.json')).commands
    .map((command) => [command.name, command.args]));
}

/** What the web remote may do: each command it may send, to the arguments it
 *  may send it with. */
function pinCommands() {
  return new Map(Object.entries(JSON.parse(read('fixtures/remote/pin_access.json')).commands));
}

/** A command's enumerator in C++: slide.goTo is SlideGoTo. */
function enumerator(name) {
  return name.split('.').map((word) => word[0].toUpperCase() + word.slice(1)).join('');
}

/** The client's modules, without their comments. */
function clientModules() {
  const dir = 'src/remote/web/js';
  return fs.readdirSync(path.join(top, dir)).map((file) => ({
    file,
    js: read(path.join(dir, file))
      .replace(/\/\*[\s\S]*?\*\//g, (comment) => comment.replace(/[^\n]/g, ' '))
      .replace(/^\s*\/\/.*$/gm, ''),
  }));
}

/** The comma-separated parts of ``js`` from ``at`` (just inside a bracket) to
 *  the bracket that closes it. */
function parts(js, at) {
  const out = [''];
  let depth = 0;
  let quote = '';
  for (let i = at; i < js.length; i += 1) {
    const c = js[i];
    if (quote) {
      if (c === quote && js[i - 1] !== '\\') quote = '';
    } else if ('\'"`'.includes(c)) {
      quote = c;
    } else if ('([{'.includes(c)) {
      depth += 1;
    } else if (')]}'.includes(c)) {
      if (depth === 0) break;
      depth -= 1;
    } else if (c === ',' && depth === 0) {
      out.push('');
      continue;
    }
    out[out.length - 1] += c;
  }
  return out.map((part) => part.trim()).filter(Boolean);
}

// A command's name as the client writes it, in quotes.
const NAME = /'([a-z]\w*\.[a-z]\w*)'/g;

const namesIn = (js) => [...js.matchAll(NAME)].map((m) => m[1]);

/** Every command the client sends: ``{ file, names, args, more }``, the names
 *  one call may send, the arguments it gives, and whether it spreads others
 *  in. A call that passes on a name it was given is not one. */
function sentCommands({ file, js }) {
  const sent = [];
  for (const m of js.matchAll(/(?<!function )\b(send|command)\(/g)) {
    const [first = '', second = '{}'] = parts(js, m.index + m[0].length);
    const names = namesIn(first);
    if (!names.length) continue;
    const given = second.startsWith('{') ? parts(second, 1) : ['...'];
    const args = given.filter((arg) => !arg.startsWith('...')).map((arg) => arg.match(/^\w+/)[0]);
    if (m[1] === 'command') args.push('side');
    sent.push({ file, names, args, more: given.some((arg) => arg.startsWith('...')) });
  }
  return sent;
}

function testedCommands() {
  return new Set([...read('tests/test_session_remote_bridge.cpp')
    .matchAll(/Command::(\w+)/g)].map((m) => m[1]));
}

/** Message types the client handles (``msg.type === '...'``). */
function handledTypes(modules) {
  return new Set(modules.flatMap(({ js }) => [...js.matchAll(/msg\.type === '(\w+)'/g)]
    .map((m) => m[1])));
}

/** Message types docs/API.md shows (``{"type": "..."``). */
function documentedTypes() {
  return new Set([...read('docs/API.md').matchAll(/\{\s*"type":\s*"(\w+)"/g)].map((m) => m[1]));
}

export function checkCommands() {
  const commands = schemaCommands();
  const modules = clientModules();
  const calls = modules.flatMap(sentCommands);
  const sent = new Set(calls.flatMap((call) => call.names));
  const tested = testedCommands();
  const problems = [];
  if (!commands.size) problems.push('no commands found in fixtures/remote/schema.json');
  if (!calls.length) problems.push('no commands found in the client');

  for (const name of commands.keys()) {
    if (!sent.has(name) && !tested.has(enumerator(name))) {
      problems.push(`${name}: neither sent by the client nor tested in `
        + `test_session_remote_bridge.cpp (${enumerator(name)})`);
    }
  }

  for (const { file, js } of modules) {
    for (const name of new Set(namesIn(js))) {
      if (!sent.has(name)) {
        problems.push(`${file}: '${name}' is not sent where it is named, so what it is sent with `
          + 'cannot be read');
      }
    }
  }
  for (const { file, names, args, more } of calls) {
    for (const name of names) {
      const takes = commands.get(name);
      if (!takes) {
        problems.push(`${file}: sends ${name}, which is no command`);
        continue;
      }
      for (const arg of args) {
        if (!takes.some((a) => a.name === arg)) {
          problems.push(`${file}: sends ${name} with '${arg}', which it does not take`);
        }
      }
      for (const { name: arg, required } of takes) {
        if (required && !more && !args.includes(arg)) {
          problems.push(`${file}: sends ${name} without '${arg}', which it needs`);
        }
      }
    }
  }

  // The client and the web remote's list say the same: each command it
  // sends is on the list with each argument it sends it with, and each the
  // list has is sent so, but where the client spreads arguments in.
  const pin = pinCommands();
  if (!pin.size) problems.push('no commands found in fixtures/remote/pin_access.json');
  for (const { file, names, args } of calls) {
    for (const name of names) {
      const may = pin.get(name);
      if (!may) {
        problems.push(`${file}: sends ${name}, which the web remote may not (pin_access.json)`);
        continue;
      }
      for (const arg of args) {
        if (!may.includes(arg)) {
          problems.push(`${file}: sends ${name} with '${arg}', which the web remote may not `
            + 'send it with (pin_access.json)');
        }
      }
    }
  }
  for (const [name, may] of pin) {
    const sending = calls.filter((call) => call.names.includes(name));
    if (!sending.length) {
      problems.push(`pin_access.json: the web remote may send ${name}, which the client does not`);
      continue;
    }
    if (sending.some((call) => call.more)) continue;
    for (const arg of may) {
      if (!sending.some((call) => call.args.includes(arg))) {
        problems.push(`pin_access.json: the web remote may send ${name} with '${arg}', `
          + 'which the client does not');
      }
    }
  }

  const handled = handledTypes(modules);
  const documented = documentedTypes();
  if (!handled.size) problems.push('no message types found in the client');
  for (const type of handled) {
    if (!documented.has(type)) {
      problems.push(`message type "${type}": handled by the client, but API.md has no such message`);
    }
  }
  return problems;
}

if (process.argv[1] === fileURLToPath(import.meta.url)) {
  const problems = checkCommands();
  for (const p of problems) console.error(p);
  process.exit(problems.length ? 1 : 0);
}
