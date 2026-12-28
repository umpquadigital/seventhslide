# Coding guide

How the source is organized, and the conventions to follow when changing it.
For building and running the tests, see [BUILDING.md](BUILDING.md).

Many of these conventions are checked in CI by the scripts in `tools/`. When
one fails, the script's docstring explains the rule and any allow-list it
keeps.

## Source layout

```text
src/
  core/        domain library: models, parsing, layout, database, sync engine, session
  render/      output windows, painters and output sinks (NDI, Syphon, DeckLink, virtual camera, SRT, RTMP, recordings)
  audio/       the audio mixer: FFmpeg decoding, mixing, sound devices
  stream/      SRT and RTMP streaming, and recording to a file
  link/        sync connections between computers, over TLS
  remote/      the API: HTTP and WebSocket server, and its own client, the web remote
  server/      seventhslide --server
  signage/     seventhslide --signage
  app/         the Qt application: SessionFacade, controllers, list models
  ui/          the operator UI (QML)
tests/         Catch2 tests; tests/remote_web holds the browser tests
fixtures/      test inputs and golden outputs
tools/         CI checks and release scripts
packaging/     launcher, service files, installer resources and default outputs
third_party/   vendored code, fonts and Bibles
```

## Core

`src/core` is the UI-independent domain library. It uses Qt Core, Gui and Sql,
but must not use QML or Qt Quick. Only `crypto` uses OpenSSL.

Core's modules are layered. A module may include its own headers and those of
lower tiers; modules in the same tier don't include each other.
`tools/core_layers.py` reads the list below and enforces this.

1. `util`
2. `json`
3. `geom`, `platform`, `media`, `crypto`, `music`
4. `fonts`, `library`, `update`
5. `model`
6. `parse`
7. `canvas`
8. `layout`
9. `freeform`
10. `theme`, `db`
11. `build`, `exchange`, `sync`
12. `scene`
13. `session`
14. `signage`

### The session

A stack in `session::Session` has a Program side (what the outputs show) and,
when Preview is on, a Preview side. Each side is a `StackRuntime`.

- Code that decides what is on air looks at Programs only.
- Code that follows content wherever it is (rebuilds, edits, clears) uses
  `Session::for_every_side`.
- Content loaded on either side goes through `Session::arrive`, which says
  whether its video or sound starts.

### Database

- Statements go through `exec(db, sql, {binds...}, "description")` in
  `db/query.hpp`. A statement that runs once per row of a loop is prepared
  once, before the loop (`tools/db_loop_statements.py`).
- There are no migrations until the first stable release. When the schema
  changes, bump `k_schema_version` and regenerate
  `fixtures/schema/library.txt` by running the schema tests with
  `SEVENTHSLIDE_UPDATE_SCHEMA=1`.
- Every new table, and every new reference from one row to another, is added
  to `db/sync_tables.hpp`. Tests fail if one is missing.
- A sync can hold the library for seconds (`OpenLibrary::held`): then a save is
  refused at once, and what was typed stays (`AppDialog.saves`). What the app
  writes to the library by itself goes through `OpenLibrary::once_free`.
- Readers don't keep fallbacks for names that nothing writes any more
  (`tools/retired_names.py`).

### Untrusted input

Song files, Bibles, imported packages and anything received from another
computer can be malformed on purpose.

- Parsers must not recurse once per level of nesting, or rescan text they have
  already scanned. XML is walked iteratively or limited to `k_max_xml_depth`.
- Files are size-checked before they are read.
- JSON from the network or from another computer is parsed with
  `json::parse_limited`.
- Integers read from JSON or another program's output go through
  `json::int_or` or `util::int_from`, never a bare `static_cast`
  (`tools/owned_rules.py`).
- Add any new reader to `tests/test_hostile_text.cpp`.

### Files and media

- This computer's own settings files (`libraries.json`, `machine.json`, the
  sync key and so on) are read and written through `library::StoreFile` or
  `library::JsonStoreFile` (`tools/owned_rules.py`). A damaged file is never
  overwritten.
- Files enter a library through `MediaImporter::place_file`. A file that is
  still being written uses a name from `library::staging_path`.
- Media-kind differences belong in `db/media_kind.hpp`. Ask it rather than
  testing for a specific kind.

### Text

- Test ASCII characters with the helpers in `util/strings.hpp`, not
  `<cctype>`, which depends on the locale (`tools/owned_rules.py`).
- An enum that is stored or sent by name has a single `util::Named` table
  (`util/enum_names.hpp`). A canvas or theme enum's table stands directly after
  it, and `canvas::to_string` and `canvas::from_string` read it
  (`canvas/enum_names.hpp`).

## App

`SessionFacade` is the composition root and what QML sees as `session`. It
owns the open library and its shows. A show (`ShowEngine`, worked through a
`ShowConsole`) is one session with its own outputs, stacks and rundown: the
library's own show, plus a signage program when one is open.

- Controllers don't hold references to other controllers, apart from the
  exceptions listed in `ALLOWED` in `tools/controller_deps.py`. They signal
  changes instead, and `SessionFacade::wire_controllers` connects them.
- Classes in `src/app` belong to the GUI thread unless their header says
  otherwise.
- The window's thread also draws the outputs, so slow work (parsing, device
  enumeration, large database writes) runs through `run_off_gui`
  (`off_gui.hpp`). Mark functions that must never run on the GUI thread with
  `SEVENTHSLIDE_EXPECT_OFF_GUI`.
- Error messages shown to the operator or the remote are sentences written for
  people. Use `report_entry_error`, and keep `what()` for the log
  (`tools/entry_errors.py`).
- Convert a `std::string_view` with `QString::fromUtf8(view)`
  (`tools/owned_rules.py`).
- QML gets the session as required properties of `Main.qml`. Don't add
  context properties.
- Image provider URLs are built in C++. QML only binds to them.
- The process environment is only modified in `main`, before other threads
  start.

## UI (QML)

The UI is one QML module, `SeventhSlide`, with folders by area: `controls/`,
`dialogs/`, `operator/`, `editors/`, `settings/` and `js/`.

- Rules about content live in C++ and QML calls them. Don't copy a rule into
  QML or the web remote's JavaScript (`tools/owned_rules.py`). Values that a
  view shows come from C++ with their defaults filled in.
- Colors and font sizes come from `Style.qml` (`tools/colour_literals.py`).
  Icons come from `src/app/glyphs.cpp` through `Icons.url`.
- Build pages from the shared controls in `src/ui/controls`. Several checks
  keep views on them: windows are a `ModalWindow` with a `WindowShell`, footers
  are `FooterButtons`, text fields are `DialogField`, and an icon-only
  `AppButton` has a `hint`.
- Tab reaches the controls of the modal on top, never the operator window,
  whose plain keys work the live output (`Modals.tabReaches`). A click gives
  no control the focus; a `FocusRing` presses it from the keyboard.
- A `WellList` is one Tab stop; Up, Down, Home and End move between its
  rows, each through the `RowKeys` inside it. It makes no row ahead of sight
  (`cacheBuffer: 0`), so it is never made inside an asynchronous `Loader` or
  another view's delegate.
- A shared control that takes a click sets its `Accessible.role`
  (`tools/control_roles.py`).
- An editor's state lives in a `*State.qml` view model. Panels take it as
  `required property SomethingState dialog` (`tools/panel_refs.py`).
- Read model roles through the model's role enum, never `Qt.UserRole + n`.
- Delegates use `pragma ComponentBehavior: Bound` and declare the
  `required property` values they read: one not declared is a ReferenceError at
  run time. qmllint must report no warnings.
- A QML file stays under 800 lines (`tools/qml_size.py`). Split a larger one
  by job.
- Delete QML files, JS files and `Q_INVOKABLE`s that nothing uses
  (`tools/qml_unused.py`, `tools/qml_api_unused.py`).

### Wording

- UI text is in sentence case ("Import songs", "Check now"). Names of
  windows, pages, panels and tabs keep their title case ("Service Settings")
  (`tools/ui_wording.py`).
- Counts use `%n`: `qsTr("%n file(s)", "", n)`. The English forms are written
  in `src/i18n/seventhslide_en.ts`. After adding or changing a `%n` string, run
  the `seventhslide_lupdate` target, fill in the forms, and run it again
  (`tools/plural_forms.py`).

### Screenshot baselines

Before a UI refactor, take screenshots with the hidden `[.shots]` tests, then
compare them afterwards with `tools/ui_shots_compare.py`. Run the before and
after sets one at a time, with no other test run going.

## Remote

- `src/remote` never links `src/app`. It works through `IRemoteBridge`, which
  `SessionRemoteBridge` implements.
- Commands are listed in the command table (`remote_protocol.cpp`), and the
  state's sections in `remote_schema.cpp`. The bridge's `invoke_command`
  switches over `remote::Command`, so the compiler requires a handler for each
  command (`slide.goTo` is `SlideGoTo`).
- A record is named by its uid on the wire and by its row id in the
  controllers. Only the bridge turns one into the other (`WireIds`).
- The web client in `src/remote/web` is plain ES modules with no build step.
  Add new files to the resources in `src/remote/CMakeLists.txt`. Build DOM
  with `el()` from `dom.js`, never with markup strings. Colors come from
  `css/tokens.css`, which mirrors `Style.qml` (`tools/remote_tokens.py`).
- Keep `tests/remote_web` passing, and add a spec there for new client
  features.

### The API

The web remote is one client of the API that other programs use.
`docs/API.md` is its reference.

- Version 1 is a promise to programs we don't see. Commands, arguments, fields,
  routes and error codes may be added. Renaming or removing one, or changing
  what it means, makes version 2.
- A command is `noun.verb` (`stack.take`). An argument that names something is
  that thing's noun and takes its id (`song`, `stack`), and a thing's own id is
  `id`. A number with a unit says it (`durationMs`), positions count from 0,
  and what isn't there is `null`, never `-1` or `""`.
- A change to a command, a section or an event also changes
  `fixtures/remote/schema.json`. Regenerate it by running the remote protocol
  tests with `SEVENTHSLIDE_UPDATE_REMOTE_SCHEMA=1`, then run
  `python3 tools/api_docs.py --write` for the tables made from it. The markers
  around each table in `docs/API.md` say which commands it lists. The rest of
  that file is written by hand: keep it to what a caller needs to know.
- Events are raised in one place. `ShowEventFeed` (`src/app/show_events.hpp`)
  compares what the show was before and after each change of the session, so an
  event is the same whoever made the change. An event follows the patch that
  shows it.

### Access

- Who a request or a socket is, its `Access` (`remote_access.hpp`), is decided
  in one place: a token's, the web remote's, or no one's yet. A route doesn't
  test for itself.
- A token may do what its scopes grant. Each command's scope is in the command
  table, and every read is `read`.
- The web remote may do what its page does and no more. `pin_access()` lists
  the commands and arguments it sends and the sections it is sent, checked in
  as `fixtures/remote/pin_access.json`, so a command or section added later
  needs a token.
- A request with a token skips the checks on where it came from. They guard
  the web remote's cookie, which a browser sends by itself.
- A token's secret is never kept or logged. `api_tokens.json` has its SHA-256.

## Sync

`src/link` carries sync between computers. `SyncNode` is shared by the app
and the server.

- Nothing in the link reads or writes files on the GUI thread.
- Decide what a computer may do with the role helpers (`sync::edits`,
  `sync::holds_library` and so on), not by comparing roles.
- The opening `hello` message and `update_now` never change between protocol
  versions, so an older computer can always be told to update.

To trace sync, set `QT_LOGGING_RULES` with these categories:

| Category                 | Traces                  |
| ------------------------ | ----------------------- |
| `seventhslide.link`      | every message           |
| `seventhslide.discovery` | finding other computers |
| `seventhslide.reach`     | connecting to members   |
| `seventhslide.sync`      | each library's sync     |

`seventhslide.api` traces each command a token runs, by the token's name.

## Naming

- C++ functions are `snake_case`. `camelCase` is only for names that Qt or QML
  sees: `Q_INVOKABLE`s, slots, signals, `Q_PROPERTY` accessors and overrides
  of Qt functions.
- Only add a `Q_INVOKABLE` or `Q_PROPERTY` if QML uses it. Something only C++
  calls is a plain function.
- Library slides are called Freeform throughout (`freeform_items`,
  `FreeformRepository`, `playFreeform`).

## clang-tidy

CI runs clang-tidy with the two checks in `.clang-tidy`:

- `misc-use-internal-linkage`: put functions and variables used by one file in
  an anonymous namespace. Shared ones go in a header; a module's private header
  is named `*_internal.hpp`. Write `static thread_local`, not just
  `thread_local`.
- `bugprone-unchecked-optional-access`: check an optional in the same function
  that reads it. Where that isn't possible, add
  `// NOLINTNEXTLINE(bugprone-unchecked-optional-access): <reason>`. The check
  is off in `tests/`.

## Tests

- Shared test code lives in `tests/*_helpers.hpp`. Use it rather than writing
  your own copy.
- Wait for a condition (`wait_until`, `QTest::qWaitFor`), not a fixed time.
  The few deliberate fixed waits are budgeted per file in
  `tools/test_sleeps.py`.
- Don't add public API just for tests. Hooks that tests need go at the end of
  the class's public section under a `// ---- For tests ----` comment.

## Platforms

- Windows is built with MSYS2 only. If you change Windows-specific code
  (`_WIN32` and `Q_OS_WIN` branches, `packaging/windows`, the Windows CMake
  files), build it on Windows or run the release workflow on your branch. If
  you couldn't, say so in the commit message.
- Libraries loaded at run time are loaded by full path.

## CI and dependencies

- GitHub Actions from other repositories are pinned to a full commit SHA, with
  the version in a comment. Every workflow sets
  `permissions: contents: read` at the top (`tools/actions_pinned.py`).
- `FetchContent` dependencies are files pinned by `URL_HASH SHA256`
  (`tools/fetch_pinned.py`).
- Package lists appear in BUILDING.md, the CI workflows, `release.yml` and the
  deb's Depends (`cmake/SeventhSlidePackaging.cmake`). Change them together
  (`tools/package_lists.py`).
- New checks in `tools/` use the helpers in `tools/_check.py` and are named in
  `linux.yml`'s list. A pattern that only one place may write is a rule in
  `tools/owned_rules.py` instead.
