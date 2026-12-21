# Coding

This guide describes how the SeventhSlide source is organized and the rules
each part of it follows. Many of the rules are enforced by scripts in `tools/`
that CI runs, and each rule below names the check that enforces it. For
building, testing and CI, see `docs/BUILDING.md`.

## Source layout

```text
CMakeLists.txt
cmake/          # dependency helpers
src/
  core/         # domain library, no QML (seventhslide_core)
  render/       # audience windows, painters, output sinks (seventhslide_render)
  remote/       # LAN web remote: HTTP + WebSocket server and web client
  audio/        # the Audio Mixer's engine: FFmpeg decoding, mixing, Listen, sound devices and microphones (seventhslide_audio)
  stream/       # live streams sent over the network: SRT with FFmpeg (seventhslide_stream)
  link/         # sync connections between SeventhSlide computers, over TLS (seventhslide_link)
  server/       # `seventhslide --server`: holds synced libraries for computers that are not on at the same time (seventhslide_server)
  signage/      # `seventhslide --signage`: a signage machine, its sync and its own screens (seventhslide_signage)
  app/          # Qt application, SessionFacade, list models (seventhslide)
  ui/           # QML operator UI
  tools/        # layout_dump, render_smoke, render_song CLIs
  devsupport/   # code shared by the tests and tools, never linked by the app (seventhslide_devsupport)
tests/          # Catch2 (seventhslide_tests_*); tests/remote_web is the phone remote's browser suite
fixtures/       # golden inputs and outputs for the layout, theme, render and schema tests
tools/          # CI checks and helper scripts
docs/           # documentation
packaging/      # desktop launcher; the server's systemd unit, launchd plist and server.json; files the release packages need (macOS bundle, deb, Windows installer)
third_party/    # vendored code: DeckLink API headers, the QR code encoder, miniaudio, the shipped fonts and Bibles
```

## Core (`src/core`)

`seventhslide_core` is the UI-agnostic domain library.

- Core must not import QML or Qt Quick.
- Core uses Qt Core and Qt Gui only at the documented boundaries listed under
  [Qt and OpenSSL in core](#qt-and-openssl-in-core).
- Core contains no HTTP or remote-serving code.

### Module tiers

Core's modules are arranged in tiers, listed here lowest first. A module may
include its own headers and the headers of modules in lower tiers. Modules in
the same tier are independent of each other. `tools/core_layers.py` enforces
this in CI, so if you change the list, change it there and here together.

1. `util`: strings, files, errors and other helpers that every module may
   use. It includes no other module.
2. `json`, `geom`, `platform`, `media`, `crypto`, `music`: helpers with no
   project dependencies. `platform/paths` uses only `std::filesystem`.
   `crypto` is the only place that calls OpenSSL. It covers signing keys,
   SHA-256 (with `SHA2-256SUMS` files and a file's own digest), minisign
   signatures with BLAKE2b, and the passphrase-locked box. `music` reads chord names and keys,
   spells notes for a key, moves chords up or down and guesses a song's key;
   every rule about what a chord is lives there.
3. `fonts`, `library` and `update`. `fonts` reads font files and works out
   which file a family name refers to. `library` is the registry of
   libraries on disk, along with each library's output destinations and its
   audio mixer levels on this computer. `update` reads the app's releases on
   GitHub, checks a release's signed checksums, and decides which one to
   offer.
4. `model`: the data types and their JSON codecs (nlohmann/json, no Qt).
5. `parse`: parsing of lyrics, Bibles and song files (pugixml, no Qt). Every
   kind of song file comes in through `parse::read_song_file`
   (`song_import.hpp`), and Bibles come in through `parse::parse_bible_file`
   (`bible.hpp`).
6. `canvas`: the single canvas object type, `canvas::Object`, which holds an
   object's geometry, type, parts, stored form and the files it references.
   The module also provides the list operations on a stack of objects, hit
   testing and selection geometry, edit history, and `ObjectEditor`, which is
   the base class of both canvas editors.
7. `layout`: text measurement, wrapping, chords, styled text boxes and title
   overlays, slide grouping, background fills, and the editor's box HTML.
   `text_measurer` is the plain interface. `qt_text_measurer` and
   `qt_font_faces` are its Qt Gui adapters, which tests run on the offscreen
   QPA plugin. A line of a text box is measured, wrapped and painted in
   `make_font_style(box, line type)` (`box_font.hpp`), so layout and paint
   agree on its font.
8. `freeform`: Freeform documents (a canvas object plus its cue fields,
   slides, decks and cues), their editor built on `canvas::ObjectEditor`, and
   the compile step that turns them into what the scene paints.
9. `theme` and `db`. `theme` holds the theme cascade, the element model, the
   theme library and the theme designer's editor. `db` holds the Qt Sql
   (QSQLITE) repositories and the style-profile service built on them.
10. `build`, `exchange` and `sync`.
    - `build` turns resolved themes and content into laid-out slides for
      every output: song, Bible and title-slide layout, and `build_slides`.
      It also decides what a song's printed sheet holds (`song_sheet.hpp`).
    - `exchange` reads and writes Freeform files (`.ssff`, `.ssfb`) and
      service packages as `docs/FREEFORM_FILES.md` describes them
      (`bundle_io.hpp`). It also handles what a document becomes when it
      leaves one library and lands in another (`adapt.hpp`).
    - `sync` is the sync engine. It covers change files, snapshots
      (`snapshot.hpp`), the interface to where they are stored (`SyncStore`),
      and who may write. That last part includes the signed envelope that
      every stored file is, the member list, the admin key, and the gate a
      file must pass before it is stored.
11. `scene`: the `SceneFrame` paint contract and its builders, including the
    theme designer's preview frame and the Freeform snapshot of a build.
12. `session`: the live command API (stacks, the player, and frames per
    output).
13. `signage`: signage programs, as a show of their own: a program made
    new or duplicated, and the copy of a library item an entry plays
    (`copy_for_program`). The program itself is a model value
    (`model::SignageProgram`), so the repositories in `db` read and write it.
    How an entry plays (`schedule.hpp`: its pace, speeds and times, and the
    data its row plays with) and what it needs here (`needs.hpp`); the
    playback rules (`plan.hpp`), pure, on instants; and the `Runner`
    (`runner.hpp`), which carries the plan out on a show's session, its
    steps timed by the show's advance clock (`IStepTimer`). Its clock is an
    argument, so a test runs a week of schedule at once.

Nothing in `src/core` may depend on `src/devsupport`; `tools/core_layers.py`
checks this as well.

### Qt and OpenSSL in core

Only these parts of core use Qt:

- `db`
- `sync`, which is built on `db` and Qt Core
- the two `layout/qt_*` adapters
- `platform/computer_name`, which uses Qt Core's `QSysInfo`
- `platform/quit_on_signals`, which ends Qt Core's event loop when the
  system asks the program to stop

Only `crypto` includes OpenSSL.

### Enum names

An enum stored or sent by name has one table of `util::Named` rows
(`util/enum_names.hpp`), and its `to_string` and `..._from_string` read that
table (`name_of`, `value_of`, or `find_value` where an unknown name is
refused). The first row is what an unknown name reads as. A
`static_assert` beside the table checks it has a row for every enumerator.

### Reading text from outside

Song files, Bibles, lyrics and cue text that came from another computer,
and release notes are all written somewhere else, and any of them may be
made to be slow to read.

- A reader of such text never calls itself once for each bracket, directive
  or level of nesting in it. An XML tree is walked without recursion, or no
  deeper than `k_max_xml_depth` (`parse/xml_safe.hpp`).
- It never searches again a part of the text it has already searched. A
  search for what closes a bracket or a tag starts past the last one found,
  stops once none is left, or looks only a fixed distance ahead
  (`k_max_markup_tag_bytes`, `k_max_html_tag_bytes`). Chord marks are found
  with `music::for_each_chord_mark`.
- A file is refused before it is read when it is larger than any of its kind:
  64 MiB for a song file or a Bible.
- `tests/test_hostile_text.cpp` gives every reader text made to break these
  rules, and fails one that is slow to read it or crashes. A new reader is
  added there.

### ASCII text

Names, keys, tags, ids and the parts of addresses the code reads are ASCII,
and are tested a byte at a time with `util/strings.hpp`: `is_space`,
`is_alpha`, `is_alnum`, `is_digit`, `is_hex_digit`, `is_lower_hex_digit`,
`to_lower`, `to_upper`, `trim_view` and `fold_alnum`. A byte past ASCII is
none of these, so UTF-8 text passes through whole.

- Do not use `<cctype>`. Its tests follow the locale Qt sets from the
  environment: in a single-byte locale a UTF-8 continuation byte is a space
  or a letter, and in a Turkish one `std::tolower('I')` is not `'i'`.
- Do not write the tests out by hand (`c >= 'a' && c <= 'z'`) where a helper
  says it.
- `tools/cctype_calls.py`, which CI runs, fails on `<cctype>` and its
  functions in `src/`, called or passed by name (`::tolower`). The sync
  thread's own files (`src/core/sync`, `src/core/db/sync_*`, `src/link`) keep
  theirs, and the check names those that use `<cctype>`.

### This computer's own files

The files the app keeps for this computer in its data folder, outside every
library, are read and written through `library::JsonStoreFile`
(`library/store_file.hpp`), or `library::StoreFile` for one that is not JSON:
the library list (`libraries.json`), the output destinations
(`destinations.json`), the Preview stacks (`console.json`), the Audio Mixer's
levels (`audio_mixer.json`), this computer's settings and sync ids
(`machine.json`), its sync key (`computer_key.pem`), its sync settings
(`sync_settings.json`), the addresses it reaches other computers at
(`sync_addresses.json`) and, on a server, the libraries it holds
(`held.json`); and, on a signage machine, its library (`held.json`), its PIN
(`pin.json`) and how its updates are set (`updates.json`). `sync_heard.json` is
a cache, and what a signage machine was sent and what it plays is its
library's: written over whatever they hold.

- A file that is not there is a first run. One that is there but cannot be
  read, or is damaged, reads as nothing kept, and is never written over: a
  write is refused until a later read finds the file put right or moved
  aside. A store that reads once and writes often keeps refusing from the
  read that found the problem.
- A write replaces the whole file in one step and makes it readable by this
  computer's user alone.
- A refused library list stops the start, and the window says why
  (`databaseError`). The operator is told of any other refused file once,
  through `errorOccurred` (`app/store_problems.hpp`): at the start in one
  message, and otherwise at the first change that could not be saved. The
  file system's or the parser's own words go to the log.
- A refused sync key, `machine.json` or `sync_settings.json` turns sync off in
  the app, as this computer would be a stranger to the others or tell them
  what it was not set to. The Sync page says why (`app/sync_off.hpp`), and
  everything else works: the settings in a `machine.json` that can be parsed
  are read whatever is wrong with its ids, and a change to them lasts the run.
  No synced library takes the shipped fonts or Bibles then, one this computer
  only views opens read-only, and one still arriving does not open: by marks
  in the library's own sync folder, which the sync keeps while it is on, as
  neither its list nor who this computer is on it may be known. A server or a
  signage machine does not start with one of these files, or `held.json`,
  refused. Sync runs without a refused `sync_addresses.json`, and leaves it be.
- One running copy has the data folder: `main` takes its lock (`app.lock`,
  `util::FileLock`) before anything there is read, and holds it until
  everything that writes there has ended. A second copy waits
  (`app/already_running.hpp`), and may be opened anyway, with sync off. That
  one writes neither `libraries.json` nor `machine.json` (`hold`), and sweeps
  nothing from a library's media folder, except a theme's own files when it is
  saved, as a file no row names there may be the other copy's
  (`OpenLibrary::beside_another`). It stays so to its end. A server's data
  folder has a lock of its own (`server.lock`, `server::data_folder_lock`),
  held by the server running with it or by a change to its settings made while
  none runs. A second is refused at once, as is either when whether one holds
  it cannot be told (`server::hold_data_folder`).
- `tools/store_files.py`, which CI runs, fails when another file in
  `src/core/library` writes a file with one of the calls it lists
  (`util::write_file_atomically` and the like, `std::ofstream`).

### Database statements and schema

- Run a statement as a single call:
  `exec(db, sql, {binds...}, "what it does")` (see `db/query.hpp`). A
  statement that runs in a loop is `prepare`d once and `exec`uted once per
  row; a loop that adds rows to a list takes their numbers from one
  `NextOrder` (`db/list_order.hpp`). `tools/db_loop_statements.py`, which CI
  runs, fails on a statement prepared inside a loop's body in src/core/db
  (`prepare`, the one-statement `exec(db, ...)`, `next_order`), unless the
  loop is over tables or the check's `ALLOWED` names it. It sees only the
  calls written in the loop: a test of a loop's `statements_prepared()` count
  holds the rest.
- `schema.cpp` builds the whole schema in one step, at `k_schema_version`.
  The schema is checked in as `fixtures/schema/library.txt`, so any change to
  the schema also changes that file. To update it, run the schema tests with
  `SEVENTHSLIDE_UPDATE_SCHEMA=1` and review the diff.
- A repository whose rows are filed in folders of their own (Freeform items,
  web pages) derives from `FolderedRepository` (`db/foldered_rows.hpp`), which
  moves, orders and removes them. A flag the library keeps in `library_meta`
  is read and set with `library_flag` and `set_library_flag` (`db/schema.hpp`).
- There are no migrations or conversion scripts until a release that is not a
  beta has created a library. When the schema changes, `k_schema_version` goes
  up and a library at any other version is refused; libraries made by betas
  and development builds are updated by hand or made anew.

### Retired names and unused fixtures

- A reader keeps no fallback for a name that no build writes any more, such
  as a retired theme key, transition or table. `tools/retired_keys.py`, which
  CI runs, fails when src/, tests/ or fixtures/ write such a name.
- `tools/legacy_markers.py` keeps `k_legacy_` names out of src/, along with
  comments that justify code by what a previous version of the program did.
- Do not keep a fixture that nothing reads (`tools/fixture_refs.py`, which CI
  runs).

### Numbers read from outside

A stored or synced JSON value, or another program's output, can hold any
number. Casting a double that an integer type cannot hold to that type is
undefined behaviour.

- Read an integer from JSON with `json::int_or` (or `json::int_value` for an
  array's element), or `json::style_int` for a theme's flat style keys. A
  number that does not fit, or is not finite, reads as the fallback.
- Make any other double a whole number with `util::int_from`
  (`util/numbers.hpp`), which says when it does not fit.
- `tools/json_int_casts.py`, which CI runs, fails on a `static_cast` to an
  integer type of a double read from JSON (`get<double>()`, `num_or`) or from
  another program's output (`number_or`, `number_of`).

### Sync tables

- Add every new table, and every new reference from one row to another (a
  foreign key, or an id stored in JSON), to `db/sync_tables.hpp`, together
  with how it syncs. Tests fail if a table or foreign key is missing there.
- A table that syncs by record gets its `uid` from `index_uid`
  (`schema.cpp`).
- Every table that syncs marks the outbox through `mark_changes`
  (`schema.cpp`, `sync_outbox.hpp`).
- A write that replaces a row with an identical one is harmless. The outbox
  only records which records to compare with the copy that was last shared.

### Folders and media files

Every folder table (image, video, audio, Freeform and web page folders) is a
`FolderTree`, which its repository returns from `folders()`.

Each media kind has a file registry (`image_files`, `video_files`,
`audio_files`) that stores each file under an opaque name that never changes.
Renaming a file changes only its title. Every way a file comes into the
library (an import, a conversion, a download, a Freeform import) places it
through `MediaImporter::place_file` and announces it through
`announce_placed`: the size note, the thumbnails and the listing.

The differences between media kinds are defined in `db/media_kind.hpp`. Code
asks it (for example, `max_import_bytes(kind)`) rather than testing for a
particular kind.

A library file that a service, a signage program or a Freeform document still
names is not removed when it is deleted: it is hidden from the library and kept
for what uses it. Opening the library removes the hidden files that nothing
names any more (`MediaController::prune_hidden_files`).

A Freeform document's pictures and videos are its own, not the library's
(`freeform/own_media.hpp`). Each Freeform item has a folder,
`freeform_media/<item uid>/`, and its document names each file by URL,
`/static/freeform_media/<uid>/<name>`. No registry lists them, so the Images
and Videos tabs never show them. A file brought in from the editor goes
straight into the item's folder (`SlideEditSession::importMedia`), and so does
a background theme's picture or video. When an item is saved, created or
duplicated, any file its document names that is not already in its folder
(a library file, a theme's background, another item's file) is linked into
it (`take_own_media`). A file stays as long as any document names it: the item
itself, or a service's copy of it. Sync owns these files in the same way, by
the URLs in `freeform_items.document` and `service_items.data`
(`db::k_sync_files`). Files no document names are removed when the editor
closes the item, when the item is deleted, and when the library is opened
(`FreeformLibraryController::prune_own_media`).

A file still being written into a library (an import, a conversion, a
download, a Freeform file's pictures) goes under a staging name made by
`library::staging_path`, beside where it will go, and is renamed into place
once whole. The sweep after a crash removes what `library::is_staging_name`
recognises, and sync never sends one (`library::is_local_only`).
`tools/staging_names.py`, which CI runs, checks that no other code spells the
name out.

### Fonts

A library's fonts are one more registry, `font_files` (`db::FontRepository`),
which has no folders. It has one row per face, named by the face's content, so
the same font added on two computers becomes a single record.

- `fonts::read_font_file` checks a font file. Nothing in `db` or `sync` reads
  font files.
- `app::FontStore` adds fonts to the library. That includes the copy of the
  fonts the program ships (`third_party/fonts`), which each library takes
  once. A library that a test creates takes none
  (`FontController::set_takes_shipped_for_tests`), unless the test turns the copy on
  (`tests/shipped_fonts.hpp`). A test that needs the copy in what it draws
  waits for it with `took_shipped_fonts`.
- Slides use the library's fonts and no others. `fonts::FontRegistry` maps a
  family to its file, and `app::FontController` (`session.fonts`) fills the
  registry.
- A view that sets a font by name must go through `session.fonts.painted`.
  Otherwise Qt would find the system's font of that name.
- A change of font changes how text wraps, so nothing that lays text out
  again happens while something is live.
- A picture kept across runs (a Freeform library tile, a theme thumb) is named
  by what the families it may draw in are drawn with:
  `FontRegistry::drawn_with` of `thumb_font_families`
  (`media_thumb_cache.hpp`). That covers each family's faces, by file name,
  and whether each file is here and loads, so a font that comes or goes
  redraws only the pictures that name it. It is worked out on the GUI thread
  before the picture is laid out, and again once it is painted; a picture
  whose fonts changed meanwhile, or drawn while a face's file was not here,
  is not kept. The URL that serves one changes when the fonts reload: a
  Freeform tile's carries `FontRegistry::library_revision`, and a theme
  thumb's `ThemeController::libraryRevision`, which a font reload moves.

### Shipped Bibles

A library takes a copy of the shipped Bibles (`third_party/bibles`) in the
same way, through `BibleLibraryController::take_shipped_bibles`. The Bibles are
in the program's own resources, not in applib's, so a library that a test
creates takes none.

Several full Bibles take seconds to write, so the window's thread does not
write them. A worker reads them and writes them through a database
connection of its own (`take_shipped_bibles_into`), one Bible to a
transaction, like the sync's connection. The window's thread and the worker
share a `BibleWrite`, and every commit goes through it. The window's
thread closes it once the library may no longer take the Bibles: when the
library closes or switches, when it turns view only or joined here, and when
the app quits. After that the worker commits nothing more and soon lets go of
the file. A library that is held only in memory takes none.

A Bible the operator imports (`BibleLibraryController::importBible`) is read and
written the same way (`import_bible_into`), with a `BibleWrite` of its own,
closed when the library closes or switches, turns view only, or the app
quits. Into a library held only in memory it is read off the window's thread
and written on it.

Two things are left as they are:

- A Bible goes in whole or not at all, so a write from the window waits for
  the Bible being written, about half a second on a fast computer.
- Whether the library is view only or joined here is not looked up at each
  commit. The window's thread is told of a change by the sync
  (`SyncController::follow_open_library`), so one more Bible may go in
  before the copy stops.

### Stacks: Program and Preview

A stack in the session is a `session::Stack`. It has a Program, which is what
the outputs show, and a Preview beside it when Preview is on for that stack.
Each side is a `StackRuntime`, and a runtime does not know which side it is
on. A `Slot` names one side of one stack, and `Session::runtime` returns the
runtime for a slot.

- Code that decides what the outputs show, play and sound walks the Programs
  only.
- Code that follows content wherever it is (a rebuild, an edit of what a stack
  shows, a clear) walks every side with `Session::for_every_side`.
- Code that reaches into a stack names the side it means, for example
  `focused_stack().program`. That way a new loop cannot treat a Preview as
  live by accident.

Which stacks have a Preview is a choice made per computer. It is stored by
`library::ConsoleStore` and never synced.

Content sent to a stack lands in one of two ways:

- `Land::Cue` lands on the stack's Preview, if it has one.
  `Session::arrive_cued` is the only way into a Preview.
- `Land::Live` lands on the stack's Program.

`Session::transition` performs the take: the two runtimes swap with
`std::swap`, so each keeps its place. A blank travels with its side. A freeze
holds the outputs, not a side.

### Timed media

Timed media (video and audio) plays through `media::IMediaPlayer`. The session
hands out the players, and the app owns them.

- Each video or audio item that is loaded is a separate instance
  (`StackRuntime::media_instance`), and the session asks for a player by that
  instance (`Session::PlayerFor`).
- The app plays each instance on its own deck
  (`PlaybackController::MediaDeck`). On each sync, the app works out from the
  session what every deck should do.
- A deck, a Freeform video object's player (`ObjectVideos`) and anything
  else that plays a file with its sound is an `AvPlayer`: its picture, its
  sound and the mixer strip the sound is on (`AvPlayer::place`). A stopped
  video's last picture stays for its change through `HeldPictures`.
- The session never stops a player. A runtime releases its item's player when
  the item goes away, and the app notices at its next sync.
- `Session::attach_players` runs after each live change. A player is released
  only after it has been taken off its stack.
- All sound is heard through the Audio Mixer (see
  [Audio](#audio-srcaudio)). mpv draws only a video's picture.
- Audio is not a theme context, because it paints nothing.

A video's pictures reach the outputs the same way as every other picture drawn
outside the scene: as a source keyed by its item (`SceneVideoMedia::source`,
`scene::content_video_key`) in the `"content"` provider's `SourceFrames`. No
painter holds a player.

## Audio (`src/audio`)

`seventhslide_audio` is the Audio Mixer's engine. It is plain C++20 with no
Qt and depends only on core, so it can be tested headless. FFmpeg decodes
(`AudioDecoder`, which is private), miniaudio plays (`third_party/miniaudio`),
and PipeWire provides microphones in builds where CMake found it. `render`,
`stream` and `app` link the audio library, and it never includes them.

- All audio is 48 kHz, stereo, float, in blocks of 480 frames
  (`audio_format.hpp`).
- `AudioFilePlayer` is the `IMediaPlayer` for an audio item and for a video's
  sound. Its position is the number of frames the mixer has taken from it.
- `Mixer` sums each stack's sources and each output's stacks, with a fader, a
  meter, Mute and Listen on every strip, and pushes each output's mix to its
  `OutputAudioSink`s. The mixer and the player ring buffers are protected by
  short mutexes rather than lock-free structures, and the audio thread never
  waits for a plan to be built. `mixer.hpp` documents what runs under each
  lock.
- `AudioEngine` is the clock. It runs on the Listen device's callback, with a
  timer standing in when there is no device. Tests run it on miniaudio's null
  device or on the timer, and make no sound.
- One mixer is one show's. The engine's own mixer is the show on this
  computer's outputs; another show's (`Mixer::Feeds::ListenOnly`) keeps no
  sink, and the engine runs it on the same clock while it is added
  (`add_mixer`), summing every show's Listen before it clips.
- Every sink runs on its own clock, so it takes the mix through a
  `DriftBuffer` and keeps its place in the mixer with a `MixerLink`. A sink
  must leave the mixer before it releases the memory that `push` writes to.
- A video's picture follows its sound (`app/video_with_sound.hpp`).
- Every user of FFmpeg (audio, stream and the app) shares
  `seventhslide/audio/ffmpeg.hpp`: `quiet_ffmpeg`, which lowers FFmpeg's log
  level to errors once and keeps a quieter level already set,
  `av_error_text`, and an owner for each FFmpeg object (`FormatPtr`,
  `CodecPtr`, `FramePtr`, `PacketPtr`, `SwsPtr`, `SwrPtr`). It names
  FFmpeg's types without including FFmpeg's headers.
  `tools/ffmpeg_shared.py`, which CI runs, fails on a second log-level
  setter, error reader or FFmpeg deleter in `src/`.

In the app, `SessionFacade` owns the engine, and each show's `MixerController`
(`show.mixer`) its strips. After every change it passes the show's mixer the
current stacks and outputs (`sync`), and keeps the show's levels where its
setup keeps them (`IShowSetup::mix`): the library's on this computer
(`library::AudioMixStore`), a signage program's levels and mutes in the
program, and its Listen on this computer.

## Stream (`src/stream`)

`seventhslide_stream` sends live streams over the network. For an SRT
destination, it encodes the pictures and sound and sends them as MPEG-TS over
SRT. It is plain C++20 on FFmpeg, with no Qt, and depends on core and audio, so
it can be tested headless. `render` links it.

- `stream_settings.hpp` holds the rules that turn an operator's
  `StreamSettings` into SRT latency, keyframe interval and encoder settings,
  so the editor and the streamer agree.
- `usable_encoders` tries each candidate encoder once and remembers which
  ones opened. That a build includes an encoder says little about whether this
  computer can run it.
- `SrtStreamer` does all of its waiting on its own thread and reports its
  state through a listener. `render::SrtSink` turns those reports into
  `OffscreenSink::statusChanged`, which reaches the editor as the
  destinations' `statusChanged`.

## App (`src/app`)

### SessionFacade and the controllers

`SessionFacade` is the composition root and the QML entry point. It owns the
library context and the shows that play from it:

- **The library context.** `OpenLibrary` (the open library's database,
  settings, media folder, the registry and this computer's own stores), the
  library tabs (`session.library`, `session.media`, ...), the slide editor,
  the tools, the registry, profiles and sync. The Bibles are
  `BibleLibraryController` (`session.bibles`).
- **`PreviewResources`** (fonts, measurer, image cache and theme revision)
  and **`LibraryResources`**, the library's `IShowResources`
  (`show_resources.hpp`): what every show draws and plays with, which is no
  show's own.
- **The shows.** A show is one session with its own outputs, stacks, themes
  and rundown. The library show plays the library's services on this
  computer's outputs. While one is open, a second show runs beside it,
  previewed only and heard on Listen only (`open_show`, `close_show`): a
  signage program (`openProgram`, `closeProgram`). Either is shown
  (`shownShow`); the library's plays on behind a program's.
- **Signage programs** (`session.programs`, `ProgramsController`): the
  library's programs as Configure Programs lists and edits them. A program
  open as a show is set up by `SignageSetup` (`signage_setup.hpp`), over
  `db::SignageRepository`. Its rundown is its schedule, whose rows are its
  entries (`SignageEntryRows`), and its console makes and holds a
  `ScheduleController` (`show.schedule`, `ShowConsole::open_schedule`),
  telling it what happens in the show: each entry's stack, speed and times,
  what the schedule says of each, Run schedule, and the Freeform editor over
  an entry's copy. Times are read in the program's time zone
  (`signage_time.hpp`).

Each show is a `ShowEngine` worked through a `ShowConsole`:

- `ShowEngine` (`show_engine.hpp`) owns the `session::Session` and what
  follows what is live on it: `PlaybackController`, `WebSources`,
  `LiveSources`, the show's Audio Mixer strips (`MixerController`), its
  stacks' auto-advance (`AdvanceTimer`), and the present pass to its output
  host. It needs no operator.
- `ShowConsole` (`show_console.hpp`) is what QML binds a show's panels to:
  `live`, `stacks`, `rundown`, `themes`, `outputs`, `outputSettings`,
  `destinations`, `outputPreviews`, `mixer`, and the Controller's two
  `SideView`s. `after_mutation` is what follows any change within the show,
  and `run_in_view` runs the web remote's commands against its own stack
  tab.

The process has one `audio::AudioEngine`. The library show plays on its own
mixer, whose outputs feed their destinations. Another show's mixer is
`Mixer::Feeds::ListenOnly` and its output host `OutputWindowHost::Kind::
PreviewOnly`, so nothing of it reaches a screen, a device or a sound output.

The area controllers do not know about the facade or the console. They know
about each other only where `tools/controller_deps.py` (which CI runs) allows
it.

- Controllers borrow shared state by reference: a show's `session::Session`,
  `OpenLibrary` and `PreviewResources`. What a show's engine plays from (its
  media folder, the web and live source factories) it reaches through
  `IShowResources`, never through `OpenLibrary`. A console's controllers,
  which only an operator's computer has, may reach `OpenLibrary` for this
  computer's stores and the folder themes keep their pictures in.
- A show's setup is reached through `IShowSetup` (`show_setup.hpp`): its
  outputs and stacks are read and kept through it, its theme priority read,
  its Audio Mixer kept, and its `store_key` names what this computer's
  stores keep its destinations, outputs off and Preview stacks under. It
  names a new output's id, and says whether its stacks each have a Loop.
  `LibrarySetup` is the library's, `SignageSetup` a program's. The
  controllers that edit a show's outputs, themes and stacks
  (`ThemeController`, `OutputSettingsController`, `StackController`) go
  through it, never through the library's tables or settings.
- A rundown's rows are read and kept through `IRundownRows`
  (`rundown_rows.hpp`), which also says what the rundown is called and what
  it sets for every row (`header`). `ServiceRows` is a service's, which
  `LibraryController::service_rows` makes for the rundown that opens it;
  `SignageEntryRows` a program's schedule, whose rows are entries: no
  dividers and no Also play.
- Controllers announce changes with signals (`liveChanged`, `outputsEdited`,
  ...). A show's `ShowConsole` decides what follows within the show;
  `SessionFacade::wire_controllers` is the one place that decides what
  follows across the library and its shows.
- The library tabs touch no show and hold no writable `session::Session`
  (the Freeform library reads the library show's outputs). Each makes
  what a row or a live item of its content carries; a show's
  `RundownController` (`show.rundown`) adds the rows and its
  `LiveController` (`show.live`) plays them (`LibraryTabs`). What changes in
  the library that a show plays, or holds a copy of, the tab announces
  (`serviceChanged`, `audioFileFadesChanged`, `documentSaved`, ...), and
  `wire_controllers` passes it to every show that holds it.
- "Something is live" means two things. Sync waits while the library show
  has anything live (`SessionFacade::anything_live`), because that pause
  protects a running service. Fonts reload only while no show has anything
  live, because fonts are registered for the whole process.
- Where a controller needs an answer from the application, an interface
  stands in: `ILibrarySwitcher` (open another library),
  `IFreeformDocumentStore` (the Freeform editor's documents: the library's
  items, or a schedule's entries; faked in tests),
  `IShowSetup` (a show's setup; `MemoryShowSetup` in tests) and
  `IShowResources` (what a show plays from).
- A few controllers hold another controller because of what they are. The
  list of which ones, and why, is `ALLOWED` in `tools/controller_deps.py`.
  Add any new one there, with the reason. `SessionFacade`, `ShowEngine` and
  `ShowConsole` make the controllers, and are not checked.

### Live output

A show's `LiveController` (`show.live`) owns what goes live: every play
command, the service selection, and the outputs' blank and freeze. The
rundown's rows, and every edit of them, are its `RundownController`'s
(`show.rundown`).

What one well of the Controller shows of one side of the focused stack is a
`SideView`: `show.program`, and `show.preview` for a stack with Preview on.
The console wires both in the same way (`wire_side`), and the items that
draw a side take the view they draw: a `LiveFrameItem`'s `view`, whose
picture each kind takes in its own `take_frame`.

The take belongs to `StackController` (`show.stacks`).

Auto-advance has one timing path. Core's `session::AdvanceClock` keeps when
each advancing stack next steps, a slide's time counted from the end of its
transition, on a clock its driver reads: tests run hours of it at once. The
engine's `AdvanceTimer` wakes it at the soonest deadline. `StackController`
tells the timer of new settings and of takes, and follows its steps. Each
stack keeps the row of the open service it shows
(`Session::service_item_index_on`), so stacks running through one service
go on from their own rows.

### Library tabs and search

Every library tab (images, videos, audio, Freeform, web pages) is a
`FolderLibrary`. It gives QML the same folder calls (`setFolder`,
`createFolder`, `moveItems`, ...), written once over a `FolderBrowser`, which
tracks the folder shown and the search. Its `rebuild_browser` builds every
tab's browser the same way: the matching folders, then the library's own
`file_rows`. Each library still decides what a folder holds, how its rows are
keyed and what deleting a folder does to them.

Every library search, whether in the app, in QML (`SearchText`) or in the web
remote, matches with `db::SearchQuery` (`db/search_text.hpp`). Lists of names
sort with `db::name_collator()`.

### External tools

The app runs some programs alongside itself (ffmpeg, ffprobe, yt-dlp).
`platform/tools` finds them, and `ToolJobs` (`tool_jobs.hpp`) runs them.
`ToolsController` (`session.tools`) owns both and looks for nothing until it is
asked, so creating a session starts no process. A tool is looked for only in
folders named by their whole path: an empty or relative `PATH` entry is
skipped. A conversion or a download is written under a staging name and then
taken into the library through `MediaImporter::adopt_staged`.

PowerPoint is one more such tool, on Windows only, and never looked for on
`PATH`: where it is installed, the Images tab brings a presentation in as an
image folder (`PowerPointController`, `session.powerPoint`). The system's
PowerShell drives PowerPoint over COM (`powerpoint_export.hpp`), which draws
the slides into a staging folder; its pictures are adopted together with
their new folder in one transaction. SeventhSlide reads nothing of the
presentation itself, and nothing of it but the slides' pictures comes in.

The app's own yt-dlp (`YtdlpUpdater`) is updated from yt-dlp's latest release
and kept only when it matches the digest in that release's `SHA2-256SUMS`.
That digest comes from the same release, so it catches a damaged download,
not a release published by whoever controls yt-dlp's repository; yt-dlp's
own signature of the list is not checked.

Every file the app downloads to keep goes through `VerifiedDownload`
(`verified_download.hpp`): written to a part file as it arrives, hashed,
capped in size, given up after a while with nothing arriving, and put in
place only once its SHA-256 is the one expected. A write the disk refuses is
reported as such, never as a checksum that did not match.

### Updates

`AppUpdater` (`session.updates`) checks GitHub for a newer release of
SeventhSlide. It reads the repository's list of releases, and
`update/releases.hpp` in core decides which release to offer: the newest one
on the chosen channel (stable or beta) that is newer than the running version.
It checks a minute after the app starts and then once a day, but only after
`main` calls `start`, so a session made in a test never goes online. A check
that fails changes only its status line. Nothing opens by itself during a
service.

Only one check, download or install runs at a time. While one runs, the
channel cannot change, and the release being downloaded is recorded when the
download starts, so a later check cannot change it.

A release is offered only when its `SHA2-256SUMS` carries the release key's
signature (`update/signed_release.hpp`). The owner signs each release's
checksums offline with `tools/sign_release.py` before publishing it
(`docs/BUILDING.md`, "Signing a release"). The signature is minisign's
(`crypto/minisign.hpp`), and its trusted comment names the version, so one
release's checksums cannot be published again as another's. The key's public
half is compiled in (`update/release_key.hpp`). A build without it does not
check at all, and `tools/release_version.py` refuses to build a release
without it. A check reads the checksums and their signature for the newest
release on each channel that is newer than the running version. When the
newest on the chosen channel is not signed, the check says so and offers
nothing from it.

`SignedReleaseFetch` fetches a release's checksums and their signature and
checks them, for the app and for a signage machine, which also uses
`VerifiedDownload` (below).

A packaged build knows which file of each release is its own
(`package_file()`, from `SEVENTHSLIDE_PACKAGE_FILE`). The updater downloads
that file (`VerifiedDownload`) and keeps it only if its SHA-256 is the one the
signed checksums give it, never one GitHub reports. It checks the file again
just before installing it. On Windows and macOS it asks first, because
installing closes the app: it opens the installer or the disk image and asks
the window to close. On Linux, `/usr/bin/pkexec` runs
`/usr/libexec/seventhslide/install-update`
(`packaging/linux/seventhslide-install-update`, installed by the deb and the
rpm, which depend on pkexec). As root, the helper copies the package where no
user can change it, checks the copy against the digest, and installs that copy
with `/usr/bin/apt-get` or `/usr/bin/dnf`. Then the app offers to restart.
Every link it follows must point into the repository's releases on
github.com, and release notes are shown as plain text. A build configured
with `SEVENTHSLIDE_UPDATE_CHECK` off never checks.

What the signature does not cover:

- the release notes, title and pre-release flag, which come from GitHub's
  list and are shown as plain text;
- on Windows and macOS, the moment between the app's last check of the file
  and the system opening it;
- a program already running as the user, which can show a password prompt of
  its own;
- a release kept from the app: whoever controls the repository can leave the
  newest release out of GitHub's list, and the app then offers an older
  signed one or none.

The packages themselves are not code-signed for Windows or macOS.

A signage machine updates itself, with nobody there (`machine::MachineUpdater`,
`src/signage`):

- It updates from GitHub's releases by itself, whatever the computers that
  manage it run. A check reads the list of releases, as the app's does
  (`get_release_list`), soon after it starts, once a day, and when an editor
  asks; nothing else it fetches is from GitHub's API. It takes the newest
  release on its channel (`UpdateSettings::channel`, stable until an editor
  sets beta) that is newer than the version it runs, and never goes back. A
  release that does not list this build's package and signed checksums, or
  whose checksums are not signed for it, is left alone for the next newest.
- An editor's Install names a version, taken only from its own network, and
  only when it is newer and its checksums are signed for it, whatever its
  channel.
- What it found is fetched and installed by itself, or, where `UpdateSettings`
  turn that off, waits for Install. Its status says the version, the channel
  and how that stands; the app reads the notes of that release from GitHub
  itself (`ReleaseNotes`, `session.releaseNotes`).
- It fetches that release by its version, from GitHub and no other computer,
  with the one it runs beside it.
- It installs at once, or within its update hours (`update/update_settings.hpp`),
  and never while a program is arriving.
- How it installs is behind `IUpdateInstaller`. Linux has one
  (`unattended_install.hpp`): it stages both packages with their signed
  checksums (`update/staged_update.hpp`) and starts a system service, which
  runs `seventhslide --install-update` as root. That takes nothing staged at
  its word: it checks the signature for that version, that it is newer than
  itself, and the package against its digest on a copy (the app's own helper).
  A polkit rule lets the machine's user start that service, and none other but
  the one that says an update has run long enough. macOS and Windows have
  none, so a machine there says it must be updated by hand.
- The version replaced is kept until the new one has run ten minutes.
  `signage-trial`, run as root before each start, puts it back after three
  starts that did not. Going back is the script's alone, as it is what is
  there when the program is not.
- Installed, the program ends and its service starts the new one. A copy the
  program started itself would lose the service's compositor with it
  (`kept_running`).

### Work off the window's thread

The window's thread also draws the outputs, so nothing slow runs there: no
file parsing, no device listing, no database write of more than a few rows.
App code outside the sync does such work with `run_off_gui` (`off_gui.hpp`):
the work runs on a pool of the controller's own, and its result, or what it
threw, comes back on the window's thread, and only while the controller
lives. An `OffGuiLatest` lets only the latest request of a kind be told. No
other pairing of `QThreadPool` and `QMetaObject::invokeMethod` is added. The
link has its own `run_off_thread`, on the sync's side.

Work that must never run on the window's thread starts with
`SEVENTHSLIDE_EXPECT_OFF_GUI`. Run there, it warns once, and in the tests it
fails the test.

A thread the program never joins is waited for as `QCoreApplication` goes,
inside `main()`, through `render::wait_at_application_end`
(`application_end.hpp`): one Qt post routine waits for each kind of such work
in turn, five seconds at most for all of it, so none is inside a library
while the program's static objects and libraries are torn down. A wait that
runs out says so in the log. No other post routine is added for this. Such
work runs on a `util::SerialWorker` (`serial_worker.hpp`): a thread of its
own, never destroyed, that runs jobs one at a time in order, and whose
`finish` waits for them, at most a given time. The thread that makes mpv
cores (`render::MpvMediaPlayer`) is one: the post routine waits for every
core it is making or dropping. The thread that tries a stream's encoders
(`stream::SrtStreamer`) is another: a stream stopped while they are tried
leaves them to be tried there, and the post routine waits for them. Every
player and output goes before the application object: a core made or
dropped, or a probe started, after the post routine has run is not waited
for. A live input's reader stopped while blocked on a device that never
answers (`app::FfmpegLiveInput`) is let go of and not waited for, as waiting
cannot help.

### Export and import

Everything that leaves the library goes through `ExportController`
(`session.exporter`). Freeform files and packages come in through
`FreeformImportController` (`session.freeformImport`). Both read the library
on the GUI thread and do the slow work on a worker.

An export paints a slide the way it plays (`session::still_frames`,
`render::paint_still`) and writes archives with `util::ZipWriter`.
`parse::write_song_xml` writes what `parse::read_song_bytes` reads back. A
song sheet to print is `build::song_sheet`, painted as a PDF by
`song_sheet_pdf.hpp`, which places its chords as the slides do
(`layout::place_chord_items`).

A file or folder an export puts in a folder never replaces what is there. It
goes in under a name of its own with `util::place_at_free_name`, which
numbers it past any name it finds taken in the step that puts it there
(`util::write_new_file_atomically`, `util::move_new_file_durably`), so a
name in another case, or one taken while the export ran, is not written
over. Only a file the operator chose in a save dialog is replaced.

### Windowing system access

The object through which the app asks the windowing system for things
(`PointerConfinement`, `pointer_confinement.hpp`) is created by `main()` for
the platform the app runs on and handed to the session, in the same way as Qt
WebEngine's renderer factory. Tests hand in a fake, so no test asks the
desktop for anything.

### Strings and ids

- Convert a `std::string_view` (or `std::string`) to a `QString` with
  `QString::fromUtf8(view)`, which takes it as a `QByteArrayView`. Do not
  spell out `.data()` and `.size()`, and never pass `.data()` alone: that
  reads up to a NUL, which a view does not guarantee. `tools/qstring_views.py`,
  which CI runs, checks this.
- Convert a list of ids from QML to a `std::vector<std::string>` with
  `ids_from_list`, and a list of record ids to `std::int64_t`s with
  `parse_id_list` (both `qml_ids.hpp`).

### Exposing the session to QML

QML receives the session and the web remote as required properties of
`Main.qml`. `main()` sets them (and so do the UI tests) before the window
loads. Sync arrives as the `sync` property, which is null when sync is off and
in most UI tests. Do not add context properties.

A show reaches QML as a `ShowConsole`: `session.libraryShow`, and
`session.shownShow`, the show the operator works. `Main.qml` passes the
shown show to the panels that work a show (the Controller, the Service and
Library panels, Outputs, the Audio Mixer), each as a
`required property ShowConsole show`, and to the dialogs that edit outputs
and stacks (Settings' Outputs and Stacks pages, the Output window, which
closes when another show is shown). It passes the library show to the app
bar's Live switch and to global Blank and Freeze, so they always act on this
computer's screens. The theme designer takes the show whose theme is open
(`session.designedShow`): `slideEdit.openTheme` names its show's themes, and
a Freeform item is the library show's. The song editor takes the show whose
rundown row it edits, kept from when it opened, or the library show for a
song in the library. A dialog about services (Service Settings, Configure
Programs' Services page) takes the library show itself, since services open
only there; while a program is shown, the Service panel's picker opens
Configure Programs on its Signage page.

A C++ item that draws a show (the live pictures in the Controller's wells,
the output cards' previews) derives from `ShowBoundItem`
(`show_bound_item.hpp`). Its `show` property is a typed `ShowConsole`. An
item that draws from the library context (the editor stage's painted shapes,
pictures and text, the Live tab's thumbnails) derives from
`SessionBoundItem`, or from `SessionBoundPaintedItem` if it paints with
QPainter (`session_bound_item.hpp`), and takes a typed `session`. Either way
qmllint checks what is bound to it. The item connects to whatever it follows
in `connect_show` or `connect_session`, and the base class drops those
connections when what it holds changes.

Every `image://` scheme but the icons is a `FunctionImageProvider`
(`function_image_provider.hpp`), registered with its function in
`image_providers.cpp`. The provider reads the request's path (decoded) and
query once, paints the placeholder the scheme names where the function draws
nothing, in the colour of the Style well it sits in (`k_thumb_well`,
`k_thumb_well_dark`), and keeps an exception from Qt's pixmap reader. A
provider with a cache of its own derives from it. A picture cached at many
sizes is keyed by `sized_key` (`requested_size.hpp`).

An image provider URL that draws from a show names it with `show=` and the
show's `id` (`library` for the library show). The provider asks that show,
and draws nothing for one that has closed. C++ builds every image provider
URL (`mediaThumbUrl`, `slideThumbUrl`, `ThemeController.themeThumbUrl`,
`draftUrl`, `gridUrl`), and the views only bind to it; `tools/qml_rules.py`
fails on a provider scheme written in a view.

### Sync in the app

`SyncController` is the window's sync. `main()` creates it, rather than the
session, so a test that builds a session opens no port. It owns this
computer's `link::SyncNode`, which holds one `link::LibrarySync` per synced
library, each on its own thread with its own database connection.

- What a sync applied to the open library comes back through
  `SessionFacade::reload_after_sync`, by record (`sync::Changed`). Only the
  lists that show those records are read again.
- A viewer's library is read-only (`SessionFacade::set_read_only`). The
  controller answers `SessionFacade::set_read_only_check`, which is asked when
  a library opens, before anything is written to it.
- When the controller refuses a write, `report_entry_error` words the
  refusal.
- The Signage page's machines (`SignageMachinesController`) read the member
  list and the machines found on this network from the controller
  (`SignageMachinesController::set_network`), which refreshes them on
  `SyncNode::machines_changed`. A machine's destinations and sources are kept
  in the library, never in this computer's destinations. Whether each machine
  is up to date is worked out again when the open library changes: an edit
  here, a sync turn, a media file come (`library_changed`).
- A program goes to a signage machine as an edition
  (`signage/edition.hpp`) made from this computer's library as it stands,
  its files' digests worked out off the window's thread from the hashes the
  sync keeps (`sync::PieceHashes`); `SyncNode::send` sends it. Run
  schedule and a signage machine play a schedule with one `SchedulePlayer`.

## UI (`src/ui`)

### Module structure

The UI is a single QML module, `SeventhSlide`, organized in folders by area:
`controls/` (reusable widgets and helpers), `dialogs/`, `operator/` (the main
window's panels), `editors/{song,slide,output,shared}`, `settings/` and `js/`.
A control only one file uses lives in that file's folder; `controls/` holds
what several share.
`Main.qml` and the four QML singletons (`Style`, `Modals`, `ContentTypes`,
`TransitionKinds`) sit at the top level.

- A file's type name is its file name, wherever the file sits.
- Delete any QML file, JS file or C++ QML type that nothing but CMake refers
  to (`tools/qml_unused.py`, which CI runs).
- A QML file is at most 800 lines. One that does more than one job is split
  by job: a view-model (`*State.qml`), a pane or section of its own, or a
  layer it is built on (`MediaBrowser`). `tools/qml_size.py`, which CI runs,
  fails on a longer file; the longer files it lists at their length may
  shrink, and their entries are lowered with them, but not grow.

### Colors, glyphs and displayed values

- Colors and type sizes come from `Style.qml`: the type scale (`fontMicro`
  ... `fontHeading`) and the role tokens (`textStrong`, `menuHover`,
  `dialogBg`, ...). Ink roles that are meant to look alike refer to one
  shared step (`inkGrey54`, ...). The surface greys deliberately differ by one
  or two levels.
- A view writes no color of its own (`tools/colour_literals.py`, which CI
  runs). The only exceptions are the color picker's spectrum and the white it
  starts on.
- Every glyph is one row of `src/app/glyphs.cpp` and is drawn in QML with
  `Icons.url(name, ink, width)`. A stack's or an output's icon is a glyph name
  from its list (`model::k_stack_icons`, `model::k_output_icons`).
- A kind of content (what a stack receives, a Library tab, a rundown row) is
  named and drawn from `ContentTypes.qml`, which has one row per entry in
  `model::k_stack_type_keys`.
- The values a view shows come from C++, as they will be painted. The
  editors' object maps carry `freeform::painted_type` (with a kind's defaults
  filled in). A new object's values when nothing is selected come from
  `slideEdit.objects.selection`, and a theme's settings come through
  `slideEdit.theme.settings`. QML adds no `|| default` of its own
  (`tools/qml_defaults.py`, which CI runs).

### Editor state

- An editor's state is a `*State.qml` view-model: `SongEditState`,
  `SlideEditState`, `OutputEditState` with its `OutputDestinationsState`, and
  the `Settings*State`s. The state owns the data and every edit.
- The dialog is the sheet around the state. It keeps what only a view has:
  pickers, confirmations, file choosers, focus and keys. The state asks for
  those through signals named `...Asked` or `...Requested`. The dialog binds
  the view facts the state needs (a stage's size, a drag in progress) into it.
- Save is enabled only while there is something to save: what Save would
  write differs from what the editor opened with, or typing that Save keeps
  is under way (a slide's text box, a name or cell open, a topic typed). A
  page that keeps each change as it is made has a lone Close instead.
- Panels take their state as `required property SomethingState dialog`.
  `tools/panel_refs.py`, which CI runs, checks that every `dialog.X` they use
  exists.

### Content rules in C++

- Rules about content live in C++, and QML calls them. For example, `SongText`
  (over `parse::`) decides how lyrics split into verses and which code a
  verse label plays as. There is no JavaScript copy of those rules, in QML or
  in the web remote.
- The rule goes in a plain C++ function with unit tests, in core or beside
  the controller that uses it, exposed through a controller's `Q_INVOKABLE`
  or a `*Text` singleton (`SongText`, `ConvertText`), and through the remote
  protocol where the web remote needs it too. The view only calls it. For
  example, which part of a typed Bible reference is the book, and how a
  picked book takes its place, is `src/app/bible_reference.hpp`, which
  `BibleLibraryController.suggestBibleBooks` / `withBibleBook` and the
  remote's `suggestBibleBooks` call.
- The song editor's play order is a `SongPlayOrder` (`song_play_order.hpp`):
  its chips, the chip picked and the verse it plays, the theme change open,
  and each theme change's map, kept on their chips as chips are added, taken
  out and moved. The editor's state keeps only the drags and the verses.
- A date or time typed into a field is read by `DateText`: the order of the
  date's fields, a date from them (`dateOf`), a time as the locale or people
  write one (`parseTime`), and a time's example in the locale's words.
- Ctrl+B, Ctrl+I and Ctrl+U are read from a key event by `js/TextKeys.js`
  (`styleFlag`), in every editor that types words: a slide's text box and a
  song's verse.
- `tools/qml_rules.py`, which CI runs, fails on a pattern that only a copy of
  a rule that has moved would write, in src/ui and the web remote. A rule
  moved into C++ adds its pattern there.
- A file chooser offers picture, video or sound files with
  `session.media.mediaFilePatterns(kind)`, not with a list of its own
  (`tools/file_filters.py`, which CI runs).

### Commands and error messages

- A command that a view calls (`Q_INVOKABLE QString`) returns the reason it
  refused, or an empty string, which QML receives as `""`. The view shows that
  string unchanged and tests it with `err.length`. A command that returns a
  map (`renameMediaFile`) leaves out its `error` key on success.
- Everything the operator, or a phone on the remote, is shown for a failure is
  written for people. The wording of a database, of JSON or of the file system
  is not. `report_entry_error` (`message_for_operator`, or
  `util::message_for_people` outside the app) logs `what()` and shows a plain
  sentence instead.
- An exception whose message comes from a library's own wording derives from
  `util::InternalError`, which also carries a sentence for people, as
  `db::DatabaseError` does.
- A refusal is a `tr()` sentence at the place that refuses, or a function in
  `src/app/refusals.hpp` when many commands give the same refusal. A refusal
  that core words itself (an `EditResult`'s error) is shown exactly as core
  words it.
- How an entry point hands back a failure depends on what it returns
  (`src/app/entry_error.hpp`).
- `tools/entry_errors.py`, which CI runs, fails on `what()` used outside a log
  in `src/app` and `src/remote`, on `what()` given straight to a reply's error
  in `src/link`, `src/server` and `src/signage`, and on a refusal written as a
  literal in `src/app`.

### Errors in editors

- Every editor (the song, slide and output editors, and the slide editor's
  Fields card) shows why its last edit or Save was refused in its footer:
  WindowShell's, the slide editor's own bar, the foot of the Fields card. The
  error stays until an edit goes through. No timer clears it, and an editor
  opens without one.
- The editor's `EditorError` (`editors/shared/EditorError.qml`) holds it,
  and the state names it `errorText` with an alias. An edit that answers (a
  command's `""` or its refusal) goes through `report`. An editor whose edits
  are its own until Save (the song editor, the output's General page) binds
  `form` to what Save would write, so that an edit changing it clears the
  error. The form is compared once the edit is done (`Qt.callLater`), so a
  pick that moves it and back is no edit.
- The slide editor also shows what its session refuses on its own
  (`errorOccurred`). A theme-wide edit answers only a refusal, so it goes
  through `SlideEditState.themeEdit`, which clears the error when the
  document moves on.
- Picking something, or showing another page, is no edit: the error stays.
- News that is no error, such as what Copy put on the clipboard, is the slide
  editor's `statusMessage`, shown for a moment while there is no error.
- `tools/qml_rules.py` fails on an `errorText` written or declared in
  `src/ui/editors`, and on a timer that clears an error.

### Wording

- What the app says is in sentence case: a button, a menu item, a card's
  title, a heading, a placeholder and a file chooser's filter start with a
  capital and go on in lower case ("Check now", "Import songs", "Search
  images…"). So do the web remote and the names the app gives what it makes
  ("Virtual camera 1", "Default library").
- A window, a Settings page, a panel, a tab or a theme tier is a name,
  written as it is titled ("Service Settings", "Libraries & Profiles",
  "Output Default"), as are the app's states (Live, Preview, Blank) and a
  control named in a sentence ("Use New to make one.").
- `tools/ui_wording.py`, which CI runs, fails on a capitalised word after a
  `qsTr()` string's first, or the first of the web remote's page text, its
  labels, placeholders and titles, and its scripts' strings that read as
  words, that is not a name, a proper noun or an acronym it lists.

- A count is written once, with `%n` (`%Ln` for thousands grouped), and
  given to `qsTr()` or `tr()`: `qsTr("%n file(s)", "", n)`,
  `tr("%n file(s)", nullptr, n)`; a string kept for later is marked with
  `QT_TRANSLATE_N_NOOP()` and given its count where it is translated. Its
  English forms ("1 file", "3 files", and the words that agree with the
  count: "a file that is", "files that are") are written by hand in
  `src/i18n/seventhslide_en.ts`, which the build puts inside the program and
  `EnglishPlurals` (`src/app/plurals.hpp`) loads at start-up. A message
  worded otherwise for one ("Convert video", not "Convert 1 video") stays a
  string of its own, chosen beside the counted one. After a `%n` string is added or changed, the
  `seventhslide_lupdate` target brings the file up to date, its new forms are
  written in, and the target is run again so the file is as lupdate writes
  it (CI's lupdate, Qt 6.8.3's, is the reference). `tools/plural_forms.py`,
  which CI runs, fails on a plural made by hand ("(s)" with no `%n`,
  `qsTr("%1 files").arg(n)`, or `n === 1 ? qsTr("1 file")`), a count not
  given, and a form missing or left with "(s)"; CI also runs the target and
  fails on any change to the file. The sync's `sync_controller.cpp` and
  Settings pages word their own counts and are left out of the file. The web remote has no Qt
  translations: it writes each count's form itself, and the check refuses
  "(s)" in its strings.

### Models

- A view reads a model's rows by the model's role enum
  (`ServiceItemModel.ItemIdRole`), never by `Qt.UserRole + n`, so a role added
  to the enum cannot shift what a view reads.
- A model that QML reads this way is `QML_ELEMENT` + `QML_UNCREATABLE` with
  `Q_ENUM(Roles)`.
- A list model's rows become new ones through `RowSteps::replace`
  (`src/app/list_model_replace.hpp`), keyed by what the model names, never by
  a diff of its own. Rows come and go by key and those that stay change in
  place, so a view keeps its delegates and where it is scrolled; keys that
  repeat, or a list with nothing in common, are a reset. The model says what a
  row that changed places is (`Reordered`): read in place, gone and come back,
  or moved.
- A list an editor edits one row at a time (a song's authors, its songbooks)
  is a `PickedRowsModel`: it holds the row picked, drops a row let go of with
  nothing in it, and keeps the pick on its row as rows go and move.

### Shared interaction

- `ListSelection` (click, Ctrl, Shift and marquee over keyed rows) handles
  selection in every multi-select list, and `ListMarqueeArea` is the empty
  space a marquee starts in.
- `js/Reorder.js` decides where a dragged row lands.
- `ReorderDrag` is every drag-to-reorder list's drag: the row held, the slot
  it would drop into and where its ghost goes. Rows that differ in height
  give it their `view`. `ReorderMouseArea` is the press on a row of a list of
  equal rows.
- `MultiSelect.autoScrollView` handles edge scrolling.
- A list the operator picks rows in takes the keys when a row or its empty
  space is pressed, answers them only while it shows, and gives them up to
  the library panel when the Controller is worked (pressed, or stepped
  through its slides). Its keys are
  `js/ListKeys.js`'s, one map for each kind of list:
  - A library tab (`LibraryTab.listKeys`): Return (Shift: live) is a
    double-click on the current row (`activateSelected`); Delete or
    Ctrl+Backspace (Command+Backspace) asks to delete, as the Delete button
    does; F2 edits or renames. A media tab also goes up a folder with
    Backspace, Alt+Up or Ctrl+Up.
  - The rundown: Return is a double-click on the current entry and F2 edits
    it. Delete is not a key there, since an entry taken out cannot be put
    back.
  - Insert, or Ctrl+Return where there is no Insert key, adds the library's
    selection to the service from a library tab, the library's search field
    or the rundown (`Main.qml`).

  `tools/qml_rules.py` fails on another test of those keys in an operator
  panel.
- A press becomes a drag once the pointer has moved `Style.dragStart`; a
  library row needs twice that (`LibraryTab.dragThreshold`). No view writes a distance of its own
  (`tools/drag_threshold.py`, which CI runs).

### Shared controls

Build new pages from the shared controls in `src/ui/controls` (`ScrollPage`,
`GroupList` / `GroupRow`, `FormRow`, `ListWell`, `AppMenu`, `DropdownField`,
...).

- A grouped row that is a label and its control is a `SettingRow`, never a
  `GroupRow` holding a `FormRow` (`tools/setting_rows.py`, which CI runs). A
  list in a well is a `WellList`. The row a list's up and down arrows move is
  `Reorder.shownIndex`'s: the one picked, or the first.
- A menu keeps track of whether it is open. `AppMenu` closes on Escape and
  when the item it hangs from is hidden. A state keeps no menu's open flag,
  and does not keep what a menu is open for or hangs from either
  (`tools/menu_state.py`, which CI runs).
- A text field is a `DialogField`, or a kit control built on one, and several
  lines are a `DialogTextArea`. `tools/text_fields.py`, which CI runs, lists
  the few fields that a view defines itself, and why.
- Enter in a card's field does what the card's accept does: each field
  (`DialogField`, `NumberField`, `FadeRows` and those built on them) in an
  `AppDialog`, or a card built on one, has `onSubmitted: <card>.submit()`
  (`submit()` does nothing while the accept is off), or the step the field is
  for. In a card with no accept (`acknowledge: true`), `onCommitted` keeps
  what was typed. `tools/card_enter.py`, which CI runs, fails on a card's
  field that does neither.
- `AppPromptDialog` is the only name prompt.
- A length of time kept in milliseconds and typed in seconds is a
  `DurationField` (an audio fade's, a `FadeField`), and rows an import ticks
  are a `TickList` (`tools/kit_fields.py`, which CI runs).
- An audio fade set is typed in one place: `js/Fades.js` turns a stored set
  into what a form types and back, and `FadeRows` lays out its lengths
  (`tools/fade_keys.py`, which CI runs).
- A button says what it does in words. An `AppButton` with a glyph and no
  label gives a `hint`, which is the tip it shows while the pointer rests on
  it (`HintTip`) and its name for accessibility tools
  (`tools/button_hints.py`, which CI runs).
- Every window is a `ModalWindow` holding a `WindowShell`: a title bar, a
  rail of pages, the page area and a Cancel / Save bar. The `ModalWindow` is
  the scrim, the keys while it is open and their return when it closes, and
  the discard confirm; Escape, the scrim and Cancel are its `cancel()`. A
  window says what is unsaved (`hasChanges`), what it lets go of first
  (`dismissInner`: a picker, a drag) and how it closes (`close`). Only a
  `ModalWindow`, a card (`AppDialog`, the colour sheet), the slide editor
  and what is dragged cover the window from inside a panel
  (`tools/modal_windows.py`, which CI runs).
- A window's or a card's footer is `FooterButtons`: Cancel and the accept,
  each at least `Style.footerButtonW` wide. A card's accept is primary; one
  that destroys something (delete, remove, discard, turn off) sets
  `danger: true`, and none sets `danger: false`, the default
  (`tools/footer_buttons.py`, which CI runs).
- An editor's Save answers Ctrl+S (Command+S on macOS) wherever the keys are
  in the editor, a field being typed in included, and does nothing while
  Save is off or the keys are in a card or window over it. The editor gives
  its footer a `saveKeyScope`, itself (`WindowShell`'s for a window), and
  `FooterButtons` presses the accept; the button's tip names the key. An
  editor's footer with a Save has one (`tools/footer_buttons.py`), and no
  other shortcut or key handler reads Ctrl+S (`tools/qml_rules.py`).
- A window's size and a card's width are Style's: a window's own pair
  (`settingsWindowW`, `pickerWindowW`, …) and a card's `modalWidth`,
  `modalWideW` or `modalWidestW` (`tools/modal_windows.py`). A list's rows
  are `Style.listGap` apart and a well pads its list by `Style.wellPad`.
- A `ToggleSwitch` or `SegmentedControl` that is off fades itself, and its
  caller sets no opacity; inside something that is off, fading is that one's.
- Fields, and the buttons beside them, are `Style.controlH` high.
- A window, page or dialog is created the first time it is asked for, behind a
  `LazyLoader`, so the operator window starts with only what it shows.

### Main window

- The main window is a `DockArea` around the Controller. Its panels are
  `DockPanel`s, placed where `DockLayout` says. `DockLayout` is C++ and is
  stored per computer in QSettings. `DockState::layout` turns the layout into
  rectangles, so the view only places items.
- The Library panel's tabs (the one showing, their order, those hidden, how
  many the strip shows) are `LibraryTabLayout` (`session.libraryTabLayout`),
  stored per computer in QSettings, apart from the library's data.
- A Controller well shows slides and images in a `ControllerGallery`. How many
  stand side by side is `ControllerLayout` (`session.controllerLayout`), also
  stored per computer in QSettings, and `ControllerGallerySize` in the header
  sets it for both wells. An image shown larger than the usual thumbnail has a
  tier of its own (`k_image_large_tiers`), made the first time it is asked for.
- Windows that the bar or several panels open (Settings, Collaboration, the
  Output window) belong to `Main.qml`. A panel asks for one with a signal.
- Something dragged across panels draws its ghost on the window, not in the
  panel it left, because a panel clips its contents. A dragged row's ghost
  is a `DragGhost`, which puts itself there, with one face for the rundown
  and the library.
- A dialog with anything inside it that claims `focus: true` must be a
  `FocusScope`, so that a closed dialog cannot hold the window's keys.
- The library panel's tabs are `LibraryTab`s (`SongsTab`, `BiblesTab`,
  `LiveSourcesTab`, and `MediaBrowser` for the media tabs). Each tab owns its
  toolbar actions, search, selection, and create and export choices.
  `LibraryPanel` works only through that interface.
- `MediaBrowser` is built in layers, each a file on the one before:
  `MediaBrowserEntries` (the kind, its library and the selection),
  `MediaBrowserActions` (the toolbar's actions and their dialogs),
  `MediaBrowserMove` (moving entries) and `MediaBrowser` (the views). A
  layer uses only itself and the layers under it. Its rows, tiles and their
  presses take the browser as a `MediaBrowserMove`, the layer under the one
  that makes them, so qmllint checks what they use. What a media tab says
  for its kind is that kind's `browser` in `ContentTypes.qml`.
- A library row takes the mouse through `LibraryRowPress` (press, drag, a
  marquee widened, double-click). Its drag goes to the service by default;
  the media tabs move rows among their folders by replacing the tab's
  `rowDragMoved`, `rowReleased` and `rowCanceled`.
- A library tab names its `marqueeSelection`, and `LibraryTab` lays the one
  `ListMarqueeArea` over it, reaching into the panel's padding round the tab
  (its margins).
- The Songs, Bibles and Live tabs show their rows in a `LibraryList`: its
  spacing, scroll bar, marquee (`MarqueeRect`, given the selection, declared
  inside the view, in whose content the marquee's corners are) and the note
  an empty list shows. That note says what is missing ("No songs", "No
  live sources found"), with no full stop; a search that finds nothing says
  "Nothing matches your search."

### qmllint and delegates

- Every name must resolve statically. qmllint reports UnqualifiedAccess as a
  warning, and CI fails on warnings (`tools/check_qmllint.py`).
- Files with delegates use `pragma ComponentBehavior: Bound`. Delegates
  declare the model data they read (`required property var modelData`,
  `required property int index`, roles), and their children reach them by id.
  Under Bound, an undeclared `modelData` is a runtime ReferenceError.
- Inside a `transform` (which is not an item), qualify `width` and `parent`.
  A bare name there is looked up in the component's scope, not in the
  transformed item's.

### Screenshot baselines

Before a UI refactor, take a shots baseline (`[.shots]`,
`tools/ui_shots_compare.py`). The shots taken afterwards should be identical.
Runs at once each keep their own files in the temp folder and their own
remote port. A run that starts while another is going marks its paths and
moves its port, so the scenes that show one (the library's path, the media
tools', the remote's address) differ from a run alone: take before and after
one at a time, in a temp folder (`TMPDIR`, or `TMP` on Windows) no other run
uses.

## Slide editor

One window edits both a Freeform item's slides and a theme's canvas
(`editors/slide/`, `SlideEditorWindow` over `SlideEditState`).

### Layers

The editor is built in layers. From the document up:

- `canvas::Object` (`canvas/object.hpp`) is the single kind of placed thing.
  It has a frame, a kind and parts (`canvas/parts.hpp`). A part is left out of
  the stored form while it has its default value. `freeform::Object` adds the
  cue fields, and `theme::Element` wraps an object with a binding.
- `canvas::ObjectEditor` implements the editing that both share: selection,
  gestures and undo, geometry, properties by the ribbon's names, typed text,
  a whole box's run style and an object's transition. `freeform::Editor` and
  the theme's element editor derive from it, and the slide editor's canvas
  drives whichever is open through `CanvasCommands`.
  - An edit returns an `EditResult` and either commits in full or changes
    nothing.
  - An edit that would take the document past what a stored one may hold
    (`freeform/limits.hpp`; a theme's context holds at most
    `theme::k_max_elements`) is refused, through the editor's
    `within_limits`. A document the app made always loads again: a stored
    one past those limits is refused (`freeform::document_refusal`).
  - An edit of the current slide alone (or of a theme's context) goes through
    `commit_here`, so its undo step covers that slide, not the whole
    document. Anything that writes elsewhere uses `commit`.
  - The theme editor's document is the whole theme (`theme::Design`: its
    elements, style, name and tags), so every edit of a theme, of a setting
    or of an element, is a step of its one history. A background theme is
    edited the same way, with no elements.
- Each property is one row of one table (`freeform/object_properties.cpp`,
  which the theme's table builds on). A row has a name, a writer that refuses
  values it cannot take, and a reader that gives the value back as it paints;
  the values the editors read are built from the rows. For a number limited
  to a range, the row also has that range (`canvas::Range`). The writer
  clamps to it, and the editors' fields take their limits from it. A row of
  a common kind (a flag, a colour, a size, a number in a range, an enum's
  name) is made by that kind's maker from the path to its field; a lambda
  writes only a row that does more.
  - A theme element's body options (the lyrics' line types and chords, the
    verse numbers) are rows of their own table, `theme::body_fields()`
    (`theme/body_fields.hpp`). A row has the option's stored key, its name in
    the designer, the binding whose body stores it, its kind and range. Storing
    and reading an element, carrying it onto another canvas, the designer's
    properties and the boxes a resolved theme paints (`SongBox` and `BibleBox`
    are `BodyOptions`) all go through the rows, so a new option is one row.
    A test generated from the table takes every option through each of them.
  - One test writes back every value it reads, by name, and expects no
    change. Any value that can be read must therefore be writable.
  - Another test writes past each range's ends and expects the ends back.
  - A stored object (a document's or a theme's, perhaps from another
    computer) is read within the same ranges, the ones canvas states
    (`canvas::k_share_range`, `k_crop_range` and the like). A length (a font size, a blur,
    a margin) is the exception: it is scaled with its canvas when an output
    changes size, so it is read within `canvas::k_max_reach`, ten times the
    largest canvas, as places and sizes are. A test reads a stored object
    whose every number is far past its ends and checks each range.
- `SlideEditSession` (`session.slideEdit`) is the API that QML calls, split
  into parts: `objects`, `slides`, `cues`, `fields`, `animations`, `theme`.
- The window is a `RibbonBar` of `Ribbon*` tabs, a `SlideSidebar`, the
  `SlideStage` and the `SlideSorter`. A sidebar control (`SidebarNumber`,
  `SidebarToggle`, ...) is bound to a property by name. It reads the value,
  takes its limits and writes it back, so a row states only its label, the
  property name and how it is shown. Which sections are shown follows
  `theme::object_controls` (`slideEdit.objects.supports`).
- Each of the sidebar's sections is a file of its own built on
  `SidebarSection` (`SidebarFillSection.qml`, `SidebarLineType.qml`). It
  takes the sidebar as `required property var side // SlideSidebar` and reads
  the selection as `sec.side.<name>`. The Build and Notes tabs are
  `SidebarBuildPane.qml` and `SidebarNotesPane.qml`, each a
  `SidebarSlidePane` taking the `SlideEditState` alone.

### From document to screen

`freeform::compile` turns a deck into what the scene paints, once for each
output. `scene::build_scene_frame` picks a slide at a build step, and
`render::paint_scene_objects` paints its objects back to front.

The stage does not have a second painter. `FreeformShapeItem`,
`FreeformPictureItem` and `OverlayTextItem` paint through the same functions
(`shape_painter`, `picture_painter`, `text_painter`). A text box that the rich
text item cannot show (`drawsAsOutput`) is drawn the way the output draws it.
Tables are the exception: the stage draws them in QML, and the output draws
them with `table_painter`.

A theme's stage is one raster of the whole design that core paints
(`image://themepreview/draft`), with QML drawing only the chrome over it.
While a drag moves elements, the draft is split into three layers around
them (`scene::split_draft_layers`): what paints under them, the elements
themselves, and what paints over them. The stage moves the middle layer with
the pointer. Any other drag, or a move the split refuses (something stacked
between the moved elements, or one reaching past the canvas), repaints the
whole draft at most once a frame at the drag's geometry
(`slideEdit.theme.previewGeometries`). The drop repaints the whole draft as
edited.

A paragraph's own alignment, spacing, line height and indent are not a part.
They are stored as a `<p=...>` at the start of the paragraph's line of markup
(`model::LineFormat`), so they follow the line through every edit.

### Adding a part

A new part of an object touches these places, in this order:

1. `parts.hpp` and the part's stored form.
2. `object.cpp`'s `map_object`, and `map_object_json` when the part has
   lengths (a canvas change maps them).
3. The property table.
4. The painter.
5. The stage's item.
6. A sidebar section's rows (a new section is a file of its own).

A part that names a file is also one row of `canvas/media_refs.hpp`, with the
walk in `freeform/media_refs.hpp` beside it. A file that counts only while
another field says so (a fill's picture, while the fill is a picture) is
walked only then, in both walks, and is left out of the stored form
otherwise.

### Animations and video

A slide's animations become build steps (`freeform::plan_steps`). A video
object's player is found from the session (`Session::object_videos`), not
from the frames, so a blank does not stop it.

## Remote (`src/remote`)

`docs/REMOTE_PROTOCOL.md` defines what a client may send and receive, and what
the bundled client does. A change to a command, a section or a route must
update that document too.

### Server side

- The remote never links `src/app`. `IRemoteBridge` is all it may touch, and
  `SessionRemoteBridge` implements it.
- Every command is a `remote::Command`. The protocol table gives each command
  its wire name, its arguments and the sections it invalidates. The bridge's
  `invoke` switches over the enum, so the compiler requires a handler for
  every command.
- Sections built from the operator's list models name their wire fields
  (`WireField`) rather than forwarding QML role names.
- Every connected device has its own `remote::View` (the stack tab it shows).
  The server keeps the view with the client and passes it to the bridge with
  each section read and each command. The bridge keeps no per-device state.
- Every connection goes through `Listener` before QHttpServer reads any of
  it. It closes one from a network the remote does not serve, and bounds how
  many connections are open, how much each may send unanswered and for how
  long. What any device may cost is `RemoteServer::Limits`, one struct, which
  the tests lower. The routes check the peer again.
- JSON from the network is parsed with `json::parse_limited`
  (`json/parse.hpp`), so a value nested deeper than any request needs is
  refused before anything copies it.
- Every response gets its security headers in one place, the after-request
  handler `register_routes` adds (`add_security_headers`), not in its route.
- Every route under `/api/` and the socket's upgrade refuse a request another
  site's page made (`http::same_origin`): through `authorize`, or beside
  `peer_allowed` on a route that needs no token. The page and its files do
  not, so a link to the remote still opens it.

### Web client

The bundled client is plain ES modules in `src/remote/web/js` and stylesheets
in `src/remote/web/css`, with no build step.

- `main.js` starts the client and redraws the page from what the server
  sends.
- `connection.js` talks to the server and knows nothing about views.
- Each part of the page is a module that wires its own controls in a
  `wire...()` function, which `main.js` calls.
- `dom.js`'s `el()` and `glyph()` build rows. Never build markup with data in
  it.
- Add each new module or stylesheet to the resources in
  `src/remote/CMakeLists.txt`. The server serves each one from there at
  `/js/<name>` or `/css/<name>`.

The client looks like the app. `css/tokens.css` copies the Style.qml tokens it
uses, under the same names in kebab case, and no other stylesheet writes a
color. `tools/remote_tokens.py`, which CI runs, checks the copy against
Style.qml.

The client's glyphs are the ones in `glyphs.cpp`. The server puts the table's
sprite into index.html (`IRemoteBridge::glyph_sprite`), and the client draws
`#ic-<name>`. A stack's icon comes in its section as a `data:` URL
(`glyphs::data_url`), one for each ink.

A change to the client must keep `tests/remote_web` passing (the browser
tests and their lint; see its README). A new client feature gets a spec there.

## Link (`src/link`)

`seventhslide_link` carries sync's connections between SeventhSlide
computers, on top of core's sync engine, member list and crypto. It uses Qt
Network. It never uses Qt Quick and never links `src/app`.

- `Link` (`link.hpp`) listens (`Listener`) and connects out, and keeps one
  `Peer` per connection, one per computer.
- TLS 1.3 is mutual. Each side's certificate is made from its computer key
  (`tls.hpp`), and the member list decides whose key is accepted.
- Messages are length-framed JSON, with media sent in bytes frames between
  them (`frames.hpp`). Every file that arrives goes through the `Gate` before
  it is stored.
- JSON another computer sent, or that a store it wrote holds, is parsed by
  `json::parse_limited` (`json/parse.hpp`), which refuses it nested deeper
  than a bound: copying, comparing or dumping a value recurses once a level.
  What a message says is read whole where it comes, so nothing worked out
  from it later can throw on it (`Peer::Have`).
- `Fetches` and `routes.hpp` decide which connection fetches what.
- A store's listing throws `sync::StoreUnreadable` on any error but "not
  there"; it never answers an empty list for a folder it could not read.
  Everything outside a library's own thread reads the member list through
  `sync::member_list` (`sync/member_list.hpp`), whose comment states the rule:
  what decides goes by `now()`, which is none while the list cannot be read;
  what shows or dials goes by `known()`. What decides by the entries
  (`own_invite`, `joined_here`, ...) takes the `MemberList::Read` that only
  `now()` gives. Meanwhile the library's thread syncs nothing and tries again
  (`LibrarySync::listReadable`), a connection asks for and takes back nothing
  of it (`Peer::undecided_`), and its problem is shown. A folder of one
  library that will not list holds up that library on a connection, not the
  connection (`Peer::send_have`). Tests fail a store's calls through
  `test::FaultStore` (tests/fault_store.hpp), as a disk or a synced folder
  can, on every platform. Permissions are taken away (POSIX only, not as
  root) only by `FolderStore`'s own tests, the fault store's comparison with
  them, and three tests of the member list and the shared log kept as they
  were.
- No file sent between computers is larger than `sync::k_largest_store_file`
  (16 MiB). The largest record (`db::k_largest_record`) fits within that,
  along with what is sent with it.
- The link runs on the window's thread, so nothing in the link reads or writes
  a file on that thread. File work happens on the link's own threads
  (`PeerShared`, `run_off_thread`).
- The link moves files between stores. The app runs the engine when a store
  changes (`Link::store_changed`) and tells the link when the engine wrote
  something (`Link::library_changed`).
- `Discovery` announces this computer on the church network and listens for
  the others. `Reach` keeps a connection up to every member it can find.
- `SyncNode` combines all of these the way every computer runs them. The app
  and the server each own one, with the same settings (`SyncSettings`,
  `sync_settings.json`), and each adds only what is its own. Every sync
  setting or action exists in both, or the code says why it does not.
- Whether syncing may happen now is decided in one place,
  `SyncNode::follow_pause`. What a pause holds over a connection is decided
  in one place too, `Peer::halt`: the shared log, and a signage machine's
  editions, move whatever it says.
- A computer writes in each library under a machine id of its own there,
  made new each time it founds or joins the library, or moves to a new one
  there (`SyncNode::refresh`), so nothing it writes can take a number it
  wrote under before, even when the library was deleted here. `SyncNode`
  makes and keeps it (`hold_new`, in `machine.json`) and holds the library
  under it (`hold`); a library with none, whose list names that id with
  another key than this computer's, or whose list cannot be read, is not held
  (`not_held` says which; the app tries one that cannot be read again at
  Sync Now, with nothing live, and the server about once a minute).
  `SyncNode::identity(uid)` gives this computer as it writes in a library;
  `SyncNode::identity()` is the computer itself (its key, its hello), for
  what concerns no library.
- A library this computer is apart from the others in
  (`sync/housekeeping.hpp`: away so long that files it applied are gone from
  every store they reach) syncs no more until it is taken as they have it,
  under a new machine id (`SyncNode::refresh`), leaving behind what it holds
  that they never had. Its host decides how: the app asks the operator whether
  to keep a copy of the library first (never by itself while something is
  live); the server always keeps one. Edits made between the copy and taking
  the library are in neither.
- **The opening of a connection never changes.** From link protocol 13, the
  `hello` says `app` (the SeventhSlide version) and one `update_now` may
  follow it. Both keep their fields and meaning in every later protocol
  version, and each end reads them before it compares protocol versions, so
  a computer left behind still learns what the other runs, and may be told
  to update. A new protocol adds to what comes after them.
- What a computer may do in a library is asked of its role by name
  (`sync::holds_library`, `edits`, `writes_snapshots`, `may_hold_admin_key`,
  `may_send_to_signage`, `role_may_change`), never by comparing roles, so a
  role added later is weighed everywhere one is. Over a connection where
  either end is a signage machine, only the member list moves
  (`Peer::list_only`), and the newest Send for the machine, which any
  computer that holds the library hands on (`Peer::offer_send`).
- A signage machine says what it has and plays (`signage_status`) to every
  computer of its library it is connected to, sealed with its key and
  numbered, so each passes the newest on to the others that hold the library.
  An editor that hears one writes the hardware it names to the library's
  `signage_machines` (`LibrarySync::record_machine`). The machine's `SyncNode`
  runs in signage mode: it keeps its library's member list alone and writes
  nothing else.
- An editor sends a signage machine a program as an edition by writing a Send
  to the library (`SyncNode::send`). Any computer that holds the library
  hands the machine its newest Send, and the machine fetches the parts and
  files it lacks from them, parts as a snapshot's are and files as media is,
  keeps them by digest (`EditionsIn`), and says in its status what it plays. A
  transfer cut off goes on from where it stopped on the next connection.
- How a machine's updates are set (`update_settings`), and to check for one
  (`check_updates`), come from an editor connected to it; what a machine of
  another protocol runs comes from the opening of its connection alone
  (`SyncNode::hear_other_protocol`).
- Automatic sending (`AutoSender`) is every editor's node's, for the programs
  it is on for (`signage_programs.auto_send`) and the machines that play them,
  whether the library is open or not: it makes an edition on the library's
  own thread (`LibrarySync::make_edition`) a moment after an edit made here
  settles, and longer after a change from elsewhere, so the computer a change
  is made on sends it and the others stand in for it (`AutoSender::Waits`). It
  sends it only when the machine plays another, and nothing before this
  computer has caught up with the computers that hold the library
  (`Link::caught_up`). It has caught up no longer once none of them is
  connected (`AutoSender::connections_changed`). It sends each version once
  (`last_`), and not again one it found sent already.
- A process's commands reach it over a local socket in its data folder
  (`LocalControl`, `ask_local`): the server's and a signage machine's.
- Each library's shared log (`sync/shared_log.hpp`) holds the Collaboration
  window's messages and a note of each change file sent
  (`sync/change_notes.hpp`). The log changes nothing in the library, so it
  keeps moving while syncing is paused.

### Logging

`QT_LOGGING_RULES="seventhslide.link.debug=true"` traces every message. These
logging categories are available:

| Category                  | Traces                         |
| ------------------------- | ------------------------------ |
| `seventhslide.link`       | every message                  |
| `seventhslide.discovery`  | finding other computers        |
| `seventhslide.reach`      | finding other computers        |
| `seventhslide.sync`       | each library's sync            |

## Server (`src/server`)

`seventhslide --server` (`docs/SERVER.md`) runs SeventhSlide as a server.
`main` hands control to `server::run` before any of the interface exists.

- The server is built on core and the link, with Qt Network and Qt Sql. It
  never uses Qt Quick, never links `src/app`, and never creates a
  `QGuiApplication`. Qt Gui comes in only through core, and
  `tests/test_server.cpp` runs the program as a server where no window system
  can be loaded.
- `Server` owns a `link::SyncNode`, which holds one `link::LibrarySync` per
  library. Each library's database and engine live on that library's own
  thread and are touched only there. The link reads the store through a store
  object of its own.
- The commands (`join`, `status`, `sync`, `settings`, `admin`, `address`,
  `leave`) are clients of the running server over a local socket
  (`control.hpp`), so only one process writes a server's data.
- Admin work is `admin_work`, a plain function over a store, which is tested
  without threads.

### Configuration interface

`seventhslide --server config` is one more client of that socket.

- `ConfigModel` knows what can be done and the current state. It contains no
  screen code and is tested over the real socket.
- `ConfigUi` (FTXUI, which nothing else uses) draws the forms. Tests drive it
  by key.
- Settings go through `ask_settings` (`settings_edit.hpp`), and
  `data_folder.hpp` decides which folder is the server's.

## Signage machine (`src/signage`)

`seventhslide --signage` runs SeventhSlide as a signage
machine. `main` hands control to `machine::run` before any of the interface
exists, as it does to the server.

- `machine::Machine` is the machine without its screens: its data folder, its
  `link::SyncNode` in signage mode, the library it is linked to, its name, its
  PIN and its status. It is tested over real connections.
- `HardwareWatch` gathers what the machine has: its screens, sound outputs,
  capture and DeckLink devices, and the NDI sources it sees.
- Its screens are the `SeventhSlide.Signage` QML module (`src/signage/qml`):
  joining, black, and the status screen behind its PIN.
  `MachineController` is all the QML touches.
- `MachineUpdater` updates it from GitHub's releases on its channel, and
  `unattended_install.hpp` installs that on Linux (see "Updates").
  `docs/SIGNAGE_MACHINE.md` is how a computer is set up as one; what the
  packages install for it is in `packaging/linux/signage`.
- The commands (`join`, `status`, `leave`, `quit`) are clients of the running
  machine over its control socket, as the server's are.
- What it plays (`Player`, behind `IPlayer`) is one `app::ShowEngine` set up
  from the edition alone (read-only), its schedule played by
  `app::SchedulePlayer` as Run schedule plays it, its files laid out under
  the edition's own folder by their names in the library (hard links to the
  folder by digest).
- It uses the app's library (`seventhslide_applib`) only for what it plays and
  draws with: the show engine, the schedule player, its live inputs and its
  icons. It never uses `SessionFacade`, `ShowConsole` or a controller.

## Dev support (`src/devsupport`)

`seventhslide_devsupport` holds what the tests and the developer tools share.
The app never links it. It contains the flat style keys that the fixtures use
to describe looks (`flat_style`), and the layout dump that is compared against
`fixtures/oracle` (`scene_dump`). It is built only when tests or tools are
built. Nothing in `src/core` may depend on it.

## Platforms

CI's Windows job (`windows.yml`) builds the Windows code with MSYS2's GCC and
runs the tests on every pull request, as the release workflow
(`release.yml`) builds the installer. No CI job builds it with MSVC, so the
`MSVC` branches may not build. The Windows code is:

- `src/app/pointer_confinement_windows.cpp`
- `src/render/output_window_win.cpp`
- `cmake/SeventhSlideWindows.cmake`
- `packaging/windows`
- the `windows-msvc`, `windows-mingw`, `windows-ci` and `windows-exe` presets
- the `WIN32`, `MSVC` and `MINGW` branches of the CMake files
- the `_WIN32` and `Q_OS_WIN` branches of the sources
  (`grep -rln '_WIN32\|Q_OS_WIN' src`)

Build a change to any of this on Windows, either by hand or by running the
release workflow on its branch. If it was not built there, its commit message
must say so.

A library the app loads at run time is loaded by its whole path wherever the
loader would also search the current folder (Windows, macOS), and `main`
takes the current folder out of Windows' library search first thing
(`platform/library_search.hpp`).

The process environment is written only in `main`, before other threads
start: the C libraries the app uses read it without a lock. The one exception
is `NDI_CONFIG_DIR`, the NDI runtime's only way to find its configuration,
which `render/ndi_runtime` writes only when its value must change, just
before the runtime loads.

## Tests

What several test files need lives once, in a `tests/*_helpers.hpp` header,
and a test file uses it rather than defining its own copy:

- `memory_library()` (`tests/db_test_helpers.hpp`): a new library in memory,
  its schema made.
- `read_file` and `write_file` (`tests/file_test_helpers.hpp`): a file's
  bytes read back, and bytes written as a whole file, its folder made first;
  `write_filler_file` writes a file of a given size. Each fails the test when
  the file cannot be read or written. A test that reads a file which may be
  missing, or writes one without making its folder, uses `file_bytes` and
  `write_file_bytes` (`tests/store_file_helpers.hpp`), which check nothing.

### Test-only API

- A public function has a caller in the program. A function only a test
  calls is deleted, and the test goes through the API the program uses.
- A hook that only tests need on a class (a sound backend to swap, a count
  to read) goes in the class's public section under a
  `// ---- For tests ----` heading. The heading covers what follows it up to
  the next access specifier or heading, so put the hooks last or close them
  with another heading. A lone hook may instead begin its doc comment with
  "For tests:".
- A test that needs a module's own code (a reader behind a public entry
  point) includes that module's private header from `src/`
  (`../src/core/parse/song_readers.hpp`). No public header grows a function
  for a test.
- `tools/test_only_api.py` lists, on each CI run's summary page, the public
  functions and constants that only tests use, that nothing uses, or that
  only their own header and .cpp use, with the hooks marked for tests apart.
  It does not fail: read it when a change adds public API.

## CI and third-party code

- A workflow step names an action from outside this repository by the
  40-character commit it runs, with its version in a comment
  (`uses: actions/checkout@<commit> # v4.4.0`), in the workflows and in the
  local actions under `.github/actions` alike. A tag or branch can be moved
  to other code; a commit cannot. Find a version's commit with
  `git ls-remote --tags https://github.com/<owner>/<repo> <tag> '<tag>^{}'`
  (the `^{}` line, when there is one, is the commit).
- Every workflow has a top-level `permissions: contents: read`. A job that
  needs more (the release job writes the release) grants it on itself.
- CMake fetches a dependency (`FetchContent_Declare`) as one file and its
  SHA-256: `URL` with `URL_HASH SHA256=...`. Use the project's own release
  file where it publishes one; otherwise the archive of the tag's commit
  (`https://github.com/<owner>/<repo>/archive/<commit>.tar.gz`), with the
  version in a comment. A git fetch names the 40-character commit in
  `GIT_TAG`, without `GIT_SHALLOW`, which cannot fetch a commit.

`tools/actions_pinned.py` and `tools/fetch_pinned.py`, which CI runs, check
these.

Each platform's packages are written more than once: in docs/BUILDING.md
(all but MSYS2's), in the workflow or local action that installs them for CI,
and in release.yml where a release job installs its own. Change them
together: `tools/package_lists.py`, which CI runs, fails when one copy
names a package another lacks.

How CI runs the tests, how many at once and how long each may take, is the
test preset's (the hidden `ci` test preset in `CMakePresets.json`, which the
`-ci` and `linux-asan` presets inherit). A workflow runs
`ctest --preset <name>` and passes it nothing else.

A check in `tools/` walks the tree, blanks comments and reports through
`tools/_check.py` (`source_files`, `blank`, `line_of`, `report`), not code of
its own; `tests/tools/test_check.py` tests those helpers. CI compiles every
script in `tools/`, with macOS's own Python 3.9 too, so each one parses there.

## clang-tidy

CI runs clang-tidy (`docs/BUILDING.md`, "CI") with the two checks that
`.clang-tidy` names, and fails on either of them.

### `misc-use-internal-linkage`

- A function or variable used only in its own file goes in that file's
  anonymous namespace, alongside the file's other helpers.
- A function or variable that another file uses is declared in a header that
  both files include. For a module's own files, that header is an
  `_internal.hpp`.
- Write a `thread_local` inside a function as `static thread_local`. Without
  `static`, clang-tidy 20 treats it as a variable with linkage.

### `bugprone-unchecked-optional-access`

- Read an optional only where the function itself shows that it holds a
  value: `if (const auto x = f())`, an early return, `value_or`, or a
  comparison with the optional itself (`key != list.admin`).
- The check does not follow a test made in another function. Where the value
  is known from such a test (for example, a list already filtered to entries
  with an id), say so on the line:
  `// NOLINTNEXTLINE(bugprone-unchecked-optional-access): <why it holds one>`.
- The check does not run in `tests/` (`tests/.clang-tidy`). A test reads an
  optional after `REQUIRE(x)`, and the check cannot see that `REQUIRE` ends
  the test.

## Names

- Library slides are called Freeform: the tables `freeform_folders` and
  `freeform_items`, the type `FreeformRepository`, and the remote commands
  `playFreeform` and `addFreeformToService`.
- C++ functions are `snake_case` everywhere (core, render, app, remote).
- `camelCase` is only for names that QML or Qt sees: `Q_INVOKABLE`s, slots,
  signals, `Q_PROPERTY` accessors, and overrides of Qt's own functions
  (`rowCount`, `requestImage`).
- Names on the remote's wire (`currentTitle`, `playBibleRef`) belong to the
  protocol, not to C++, and keep their spelling.
- A `Q_INVOKABLE` or `Q_PROPERTY` exists because QML uses it. One that only
  C++ calls (the remote's bridge, another controller, a test) is a plain
  `snake_case` function, as `ThemeController`'s functions for the slide editor
  are. One that nothing calls is deleted. `tools/qml_api_unused.py`, which CI
  runs, enforces this. Its allow-list is for a test that must reach a name
  through the meta-object.
