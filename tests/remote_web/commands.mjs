// Every remote command is answered for: each one the API has
// (fixtures/remote/schema.json, which a C++ test keeps as the program has
// it) is sent by the bundled client or held to what it does by a bridge test
// (tests/test_session_remote_bridge.cpp, by its enumerator: `SlideGoTo` for
// slide.goTo). What the client sends is on the web remote's list, with those
// arguments (fixtures/remote/pin_access.json, which C++ tests keep as the
// program has it, and to the API's commands and arguments), and has the
// arguments the command needs; and the web remote may send nothing the client
// does not. lint.mjs runs it.
//
// The client names each command and its arguments where it sends them
// (`send('slide.goTo', { line })`, or `command(...)` in a well, which adds the
// side), so they can be read here.

import { clientFiles, read } from './tree.mjs';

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

// A command's name as the client writes it, in quotes.
const NAME = /'([a-z]\w*\.[a-z]\w*)'/g;

const namesIn = (js) => [...js.matchAll(NAME)].map((m) => m[1]);

/** Every command the client sends: ``{ file, names, args }``, the names one
 *  call may send and the arguments it gives. A call that passes on a name it
 *  was given is not one. The name may hold no call, and no value a comma or
 *  a brace. */
function sentCommands({ file, text }) {
  return [...text.matchAll(/\b(send|command)\(([^,)]*)(?:,\s*\{([^}]*)\})?/g)]
    .map(([, call, first, given = '']) => {
      const args = given.split(',').map((arg) => arg.match(/\w+/)?.[0]).filter(Boolean);
      return { file, names: namesIn(first), args: call === 'command' ? [...args, 'side'] : args };
    })
    .filter(({ names }) => names.length);
}

function testedCommands() {
  return new Set([...read('tests/test_session_remote_bridge.cpp')
    .matchAll(/Command::(\w+)/g)].map((m) => m[1]));
}

export function checkCommands() {
  const commands = schemaCommands();
  const modules = clientFiles('js');
  const calls = modules.flatMap(sentCommands);
  const sent = new Set(calls.flatMap((call) => call.names));
  const tested = testedCommands();
  const problems = [];
  if (!commands.size) problems.push('no commands found in fixtures/remote/schema.json');

  for (const name of commands.keys()) {
    if (!sent.has(name) && !tested.has(enumerator(name))) {
      problems.push(`${name}: neither sent by the client nor tested in `
        + `test_session_remote_bridge.cpp (${enumerator(name)})`);
    }
  }

  for (const { file, text } of modules) {
    for (const name of new Set(namesIn(text))) {
      if (!sent.has(name)) {
        problems.push(`${file}: '${name}' is not sent where it is named, so what it is sent with `
          + 'cannot be read');
      }
    }
  }
  // The client and the web remote's list say the same: each command it
  // sends is on the list with each argument it sends it with, and each the
  // list has is sent so.
  const pin = pinCommands();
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
      for (const { name: arg, required } of commands.get(name) ?? []) {
        if (required && !args.includes(arg)) {
          problems.push(`${file}: sends ${name} without '${arg}', which it needs`);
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
    for (const arg of may) {
      if (!sending.some((call) => call.args.includes(arg))) {
        problems.push(`pin_access.json: the web remote may send ${name} with '${arg}', `
          + 'which the client does not');
      }
    }
  }
  return problems;
}
