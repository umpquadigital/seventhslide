# The SeventhSlide API

Other programs on the local network can run a show and follow it through this
API: a button box, a lighting desk, a captioning tool, a script. It works the
library that is open on the computer running the show. This is version 1.

## Quick start

1. In Settings › Remote & API, turn on API and save.
2. Under API tokens, choose New token, switch on Control the show, and choose
   Make. Copy the token: it is shown only once.

The port is 1844 unless it was changed there. Send the token with every
request:

```bash
TOKEN=ss_ICcQdFQ0YvnpOAHKL9bbgsYTaYPPJemZvZAB8ea2rZI
API=http://192.168.1.20:1844/api/v1

# What is live
curl -H "Authorization: Bearer $TOKEN" $API/state/program

# Next slide
curl -H "Authorization: Bearer $TOKEN" -d '{}' $API/commands/slide.next

# Find a song, then play it
curl -H "Authorization: Bearer $TOKEN" "$API/library/songs?q=amazing+grace"
curl -H "Authorization: Bearer $TOKEN" \
  -d '{"song": "5f0c1d7e9a3b4c62810f2d4e6a7b8c9d"}' $API/commands/song.play
```

To follow the show, use the WebSocket. This Python script prints the words on
the primary output each time they change (`pip install websockets`, version 14
or later):

```python
import asyncio, json
import websockets

URL = "ws://192.168.1.20:1844/api/v1/ws"
TOKEN = "ss_ICcQdFQ0YvnpOAHKL9bbgsYTaYPPJemZvZAB8ea2rZI"

async def main():
    headers = {"Authorization": f"Bearer {TOKEN}"}
    async with websockets.connect(URL, additional_headers=headers) as ws:
        shown = None
        async for text in ws:
            message = json.loads(text)
            if message["type"] in ("snapshot", "patch"):
                program = message["sections"].get("program")
                if program and program["slideText"] != shown:
                    shown = program["slideText"]
                    print(shown["text"] if shown else "(no words)")

asyncio.run(main())
```

## Terms

| Term | Meaning |
|---|---|
| Output | A picture made for an audience: the main screens, the stage display. |
| Primary output | The first output that is on. |
| Destination | Where an output goes: a screen, a window, a sound device, NDI, Syphon, SRT, RTMP, a recording, a Blackmagic card or a virtual camera. |
| Stack | A layer that things play on. An output can show several, one over the other. |
| Live, or program | On the outputs. |
| Cued, or preview | Waiting in a stack's Preview. A *take* puts it live. Not every stack has a Preview. |
| Line | A step of the show. A slide has one or more; in a picture folder, each picture is one. |
| Service | A planned list of items. The open service's items are the rundown. |
| Console | The app's own window. |
| Tab | The stack that the console, or a WebSocket, is looking at. |

## Access

Each program should have its own token. A token lasts until it is revoked in
Settings, and its scopes can't be changed. `read` comes with every token:

| Scope | In Settings | Allows |
|---|---|---|
| `read` | | Reading the state, events, library lists and pictures |
| `control` | Control the show | Playing things, slides, blanks, takes, sound levels, opening a service, starting timers, stage messages |
| `rundown` | Edit services and timers | Changing services and their items, and timers. An item's actions can also change sound levels and an output's settings when it plays |
| `library` | Edit library items | Changing songs, web pages, media files and folders, sending files, renaming, moving and deleting Freeform items |
| `setup` | Turn outputs on and off | Switching outputs, destinations and Live |

The server accepts only connections from the local network, and speaks plain
HTTP: a token is sent unencrypted.

**From a web page.** A page from any `http://` site can use the API with
`fetch` and a token. An `https://` page can't: browsers block it. A browser
can't set headers on a WebSocket or an `<img>`, so send the token as the
socket's [first message](#messages-you-send), and fetch pictures with the
header and show them with `URL.createObjectURL`.

The web remote, the page a phone opens, uses this API too, with a PIN in place
of a token (`POST /api/v1/sign-in`). What the PIN allows can change with any
release, so programs should use a token.

### Limits

| What | Limit |
|---|---|
| HTTP connections | 16 from one address, 64 in all |
| WebSockets | 8 from one address, 32 in all |
| Time to send a request, or to leave a connection idle | 10 seconds |
| A request's body, or a WebSocket message | 64 KiB (1 MiB for a [part of a file](#sending-files)) |
| Reads of the state, and `resync` | 5 a second from one address |

## HTTP routes

| Route | What it does |
|---|---|
| `GET /api/v1/hello` | Returns the version and your token's scopes. Works without a token. |
| `GET /api/v1/schema` | Lists every command, section and event as JSON. |
| `GET /api/v1/state` | Returns the whole [state](#state), as `{"sections": {"show": {...}, ...}}`. |
| `GET /api/v1/state/<section>` | Returns one section, without its name around it. |
| `POST /api/v1/commands/<name>` | Runs a [command](#commands). The body is a JSON object of its arguments. |
| `GET /api/v1/library/<kind>` | Lists part of the [library](#library). |
| `POST /api/v1/uploads/<upload>` | Takes a [part of a file](#sending-files). |
| `GET /api/v1/thumbs/...` | Returns a [picture](#pictures). |
| `GET /api/v1/ws` | Opens the [WebSocket](#websocket). |

A command that ran returns `{"ok": true}`, with `data` when it returns
something. One that did not run returns an error:

```json
{"ok": false, "code": "refused", "error": "Nothing is live on that stack."}
```

## Errors

Test `code`. The text in `error` is for people: it can change, and may be in
the app's language.

| `code` | Status | Meaning |
|---|---|---|
| `invalid_args` | 400 | An argument is missing, unknown or wrong, or the body is not a JSON object. |
| `unauthorized` | 401 | There is no token, or it is wrong or revoked. |
| `forbidden` | 403 | The token doesn't have the scope. |
| `unknown_command` | 404 | No command has that name. |
| `not_found` | 404 | The song, stack, item, section or other thing you named isn't there. |
| `refused` | 409 | It can't be done now. `error` says why. |
| `too_large` | 413 | The body is over the limit. |
| `too_many` | 429 | You asked too often. |
| `failed` | 500 | Something went wrong in the app. |
| `busy` | 503 | The server has too much waiting. |

A 429 and a 503 say how many seconds to wait, in `retryAfterSec` and the
`Retry-After` header. A path that is not a route gets a 404 with no JSON.

## WebSocket

Connect to `ws://<address>:1844/api/v1/ws` with your token in the
`Authorization` header. Add `?tab=<stack>` to start on a stack of your choice.
Every message is a JSON object with a `type`.

### Messages you get

| `type` | When | Fields |
|---|---|---|
| `hello` | First | `version`, `scopes`, `tickSec`, and `boot`, which changes when the app restarts |
| `snapshot` | After `hello` and after a `resync` | `sections`: all of the [state](#state) |
| `patch` | When the state changes | `sections`: those that changed, each whole |
| `ack` | Once for each `cmd`, `subscribe` and `meters` | `id`, `ok`, and `data` or `error` and `code` |
| `event` | When something you subscribed to happens | `name`, `data` ([Events](#events)) |
| `meters` | Up to 15 times a second, while they are on | `stacks`, `outputs` ([Sound meters](#sound-meters)) |
| `tick` | Every `tickSec` seconds | |
| `error` | When the server can't read what you sent, or won't act on it | `code`, `error` |

The patch that shows what a command changed can come before or after its
`ack`.

### Messages you send

```json
{"type": "cmd", "id": "7", "name": "slide.next", "args": {"stack": "main"}}
{"type": "subscribe", "id": "8", "events": ["item.live", "slide.changed"]}
{"type": "meters", "id": "9", "on": true}
{"type": "resync"}
{"type": "auth", "token": "ss_..."}
```

- `id` is a string of your choice, which the `ack` repeats.
- `subscribe` replaces the events you named before.
- `auth` is for browsers. Send it first, within 5 seconds. You may get a
  `hello` before it takes effect: start from the one that has `scopes`. A
  wrong token closes the connection with code 1008.

### Staying connected

If nothing comes for two and a half ticks, the connection is lost. Connect
again and start from the new `snapshot`. Subscribe and turn on meters again;
events you missed are not sent. A command that had no `ack` may or may not
have run.

### Sound meters

While meters are on, the server sends the level of every strip of the Audio
Mixer. Nothing is sent while no meter moves.

```json
{
  "type": "meters",
  "stacks": {"main": {"levelDb": [-18.2, -17.6], "peakHoldDb": [-9.1, -8.8], "preview": null}},
  "outputs": {"b3d1c7e2": {"levelDb": [-18.2, -17.6], "peakHoldDb": [-9.1, -8.8]}}
}
```

Each pair is left and right, in dBFS; -96 is silence. `peakHoldDb` is the
highest peak of the last 20 seconds. `preview` is the meter of what is cued,
on a stack with a Preview. A muted strip still shows its level.

## Commands

In the tables, `?` marks an argument that can be left out. `null` counts as
left out, and an unknown argument is an error. An `int` has no fraction (`5`,
not `5.0`), and positions count from 0. A level, time or size out of range is
brought to the nearest end, not refused.

Take ids from the state and the library lists. Songs, services and other
library items keep their ids on every computer the library is synced to.

**Which stack.** Name `stack` when your program must always work the same one.
Without it, commands that work what is already playing use your WebSocket's
tab, or the console's tab over HTTP. Commands that play something use the
stack the console would.

**Preview.** On a stack with a Preview (`hasPreview` in `stacks`), what you
play is cued until `stack.take`. Send `"live": true` to skip that.

**On and off.** Send `on` for the state you want. Without it, a command
toggles.

### Slides and playback

<!-- commands slide.* playback.* webPage.back webPage.reload: made by tools/api_docs.py -->

Scope: `control`

| Command | Arguments | What it does |
| --- | --- | --- |
| `slide.next` | `stack?`, `side?` | Go to the next slide, or the next build on it. At the end, nothing happens. |
| `slide.previous` | `stack?`, `side?` | Go back one slide or build. At the start, nothing happens. |
| `slide.goTo` | `line`, `step?`, `stack?`, `side?` | Go to a line, or to a picture in a picture folder, or to a build on a line. |
| `slide.goToVerse` | `verse`, `stack?`, `side?` | Go to the first line of a verse. The library's settings say which one, when it is in the order more than once. When there is none, nothing happens. |
| `slide.nextVerse` | `stack?`, `side?` | Go to the first line of the next verse. At the end, nothing happens. |
| `slide.previousVerse` | `stack?`, `side?` | Go to the first line of the verse before. At the start, nothing happens. |
| `playback.play` | `stack?`, `side?` | Play the video or sound. |
| `playback.pause` | `stack?`, `side?` | Pause it. |
| `playback.seek` | `positionSec`, `stack?`, `side?` | Move to a time in it. |
| `playback.restart` | `stack?`, `side?` | Play it from the start. |
| `webPage.back` | `stack?` | Go back to the page before. |
| `webPage.reload` | `stack?` | Load the live page again. |

| Argument | Type | Meaning |
| --- | --- | --- |
| `stack` | string | The stack. Without it, the connection's tab, or the console's over HTTP. |
| `side` | `program`, `preview` | What is live (program, the default) or what is cued (preview). |
| `line` | int | The line, or the picture in a picture folder, counted from 0. |
| `step` | int | The build on the line, counted from 0, gone to at once. |
| `verse` | string | The verse, as V1, C2 or 3:16, or a type's letter alone for any of its numbers: V verse, C chorus, P pre-chorus, B bridge, I intro, E ending, O other, T title. |
| `positionSec` | number | The time to move to, in seconds. |

<!-- end -->

`slide.next`, `slide.previous`, `slide.goToVerse`, `slide.nextVerse` and
`slide.previousVerse` return the line then current, as `{"line": 4}`; `line` is
`null` when what is showing has no lines.

If "Autoplay videos when sent live" is off in Settings, a video waits for
`playback.play`.

### Playing from the library

<!-- commands song.play bible.* freeform.play image.play imageFolder.play video.play audio.play webPage.play liveSource.play: made by tools/api_docs.py -->

| Command | Arguments | What it does | Scope |
| --- | --- | --- | --- |
| `song.play` | `song`, `stack?`, `live?` | Play a song. | `control` |
| `bible.play` | `bible`, `book`, `chapter`, `verseStart`, `verseEnd`, `stack?`, `live?` | Play a Bible passage. | `control` |
| `freeform.play` | `freeform`, `stack?`, `live?` | Play a Freeform item. | `control` |
| `image.play` | `filename`, `stack?`, `live?` | Show an image. | `control` |
| `imageFolder.play` | `folder`, `line?`, `stack?`, `live?` | Show a folder of images. | `control` |
| `video.play` | `filename`, `loop?`, `stack?`, `live?` | Play a video. | `control` |
| `audio.play` | `filename`, `loop?`, `stack?`, `live?` | Play a sound. | `control` |
| `webPage.play` | `page`, `stack?`, `live?` | Show a web page. | `control` |
| `liveSource.play` | `source`, `stack?`, `live?` | Show a live source. | `control` |
| `bible.resolve` | `bible`, `reference` | Read a typed reference and return its passage. | `read` |
| `bible.suggestBooks` | `bible`, `reference` | Return the books a reference being typed could mean. | `read` |

| Argument | Type | Meaning |
| --- | --- | --- |
| `song` | string | The song's id. |
| `stack` | string | The stack to send to. Without it, where the console would send it. |
| `live` | bool | Go live at once. Without it, on a stack with a Preview it is cued. |
| `bible` | string | The Bible's id. |
| `book` | string | The book, as the Bible names it. |
| `chapter` | int | The chapter. |
| `verseStart` | int | The first verse. |
| `verseEnd` | int | The last verse. |
| `freeform` | string | The Freeform item's id. |
| `filename` | string | The file's name in the library. |
| `folder` | string | The folder's id. |
| `line` | int | The picture to start at, counted from 0. |
| `loop` | bool | Start again at the end. Off without it. |
| `page` | string | The web page's id. |
| `source` | string | The source's id, as the library lists it. |
| `reference` of `bible.resolve` | string | The reference, as typed. |
| `reference` of `bible.suggestBooks` | string | The reference, as typed so far. |

<!-- end -->

`bible.resolve` returns the passage, with the arguments `bible.play` takes. A
reference it can't find is not an error: it returns
`{"found": false, "message": "..."}`.

```json
{
  "found": true, "bible": "0f3a5c7e9b1d2f4a6c8e0b2d4f6a8c0e", "book": "John",
  "chapter": 3, "verseStart": 16, "verseEnd": 16, "reference": "John 3:16",
  "verses": [{"verse": 16, "text": "For God so loved the world..."}]
}
```

`bible.suggestBooks` returns up to 12 books, each with the reference completed:

```json
{"books": [{"name": "1 Corinthians", "reference": "1 Corinthians 13:4"}]}
```

### Stacks

<!-- commands stack.* tab.select: made by tools/api_docs.py -->

| Command | Arguments | What it does | Scope |
| --- | --- | --- | --- |
| `stack.blank` | `stack`, `side?`, `on?` | Blank one stack, or what is cued on it. | `control` |
| `stack.freeze` | `stack`, `on?` | Freeze one stack. | `control` |
| `stack.take` | `stack`, `transition?`, `durationMs?`, `direction?`, `easing?` | Take what is cued live. What was live goes back to the Preview. | `control` |
| `stack.clear` | `stack`, `side?` | Clear what is live on a stack, or what is cued. | `control` |
| `stack.setAutoAdvance` | `stack`, `enabled?`, `intervalSec?`, `loop?` | Change a stack's auto-advance. What is left out stays as it is. | `control` |
| `stack.setGain` | `stack`, `side?`, `gainDb` | Set the level of a stack's sound. | `control` |
| `stack.mute` | `stack`, `side?`, `on?` | Mute a stack's sound. | `control` |
| `stack.listen` | `stack`, `side?`, `on?` | Hear a stack's sound on this computer's Listen. | `control` |
| `tab.select` | `stack` | Choose the stack this connection follows. WebSocket only. | `read` |

| Argument | Type | Meaning |
| --- | --- | --- |
| `stack` | string | The stack's id. |
| `side` of `stack.setGain`, `stack.mute`, `stack.listen` | `program`, `preview` | The sound of what is live (program, the default) or of what is cued (preview). |
| `side` of `stack.blank` | `program`, `preview` | What is live (program, the default) or what is cued (preview). |
| `side` of `stack.clear` | `program`, `preview`, `either` | What is live (program, the default), what is cued (preview), or what is live and, with nothing live, what is cued (either). |
| `on` | bool | On or off. Without it, it changes to the other. |
| `transition` | `cut`, `fade`, `fade_through_black`, `push`, `wipe`, `split`, `zoom`, `cover`, `reveal` | How it comes in. Without it, the theme's way. |
| `durationMs` | int | How long transition takes, in milliseconds: 500 without it, at most 60000. |
| `direction` | `right`, `left`, `up`, `down` | Where transition comes from: right without it. |
| `easing` | `ease_in_out`, `linear` | How transition moves: ease_in_out without it. |
| `enabled` | bool | Whether it runs. |
| `intervalSec` | int | How long each slide stays, in seconds: 1 to 3600. |
| `loop` | bool | At the end, start again. |
| `gainDb` | number | The level, in decibels: 0 is the most, and -96 is silence. |

<!-- end -->

`stack.take` swaps the two sides: what was live goes back to the Preview. With
nothing cued, it empties the stack. `durationMs`, `direction` and `easing`
need a `transition`.

A WebSocket's tab also moves when something it plays lands on another stack.

### The show, outputs and destinations

<!-- commands show.* output.* destination.*: made by tools/api_docs.py -->

| Command | Arguments | What it does | Scope |
| --- | --- | --- | --- |
| `show.blank` | `on?` | Blank every output that is not exempt. | `control` |
| `show.freeze` | `on?` | Freeze every output that is not exempt. | `control` |
| `show.clearBlankFreeze` |  | Lift every blank and freeze, on outputs and stacks. | `control` |
| `show.clear` |  | Clear every stack. | `control` |
| `show.setTakeFade` | `durationMs` | Set how long this computer's Fade takes. | `control` |
| `show.setLive` | `on` | Turn the console's Live button on or off. Off, no destination sends but those that ignore it. | `setup` |
| `output.blank` | `output`, `on?` | Blank one output. | `control` |
| `output.freeze` | `output`, `on?` | Freeze one output. | `control` |
| `output.setGain` | `output`, `gainDb` | Set the level of an output's sound. | `control` |
| `output.mute` | `output`, `on?` | Mute an output's sound. | `control` |
| `output.listen` | `output`, `on?` | Hear an output's sound on this computer's Listen. | `control` |
| `output.setOn` | `output`, `on` | Switch an output on or off on this computer. One output is always on. | `setup` |
| `destination.setOn` | `destination`, `on` | Switch a destination on or off. On, it takes its screen or device from any other destination. | `setup` |

| Argument | Type | Meaning |
| --- | --- | --- |
| `on` | bool | On or off. Without it, it changes to the other. |
| `on` of `show.setLive`, `output.setOn`, `destination.setOn` | bool | On or off. |
| `durationMs` | int | The length, in milliseconds. |
| `output` | string | The output's id. |
| `gainDb` | number | The level, in decibels: 0 is the most, and -96 is silence. |
| `destination` | string | The destination's id. |

<!-- end -->

An output that is off can't be blanked, frozen or mixed.

`destination.setOn` is refused, with the reason, when the destination can't
start. A stream or a sound device can be switched on and still not run, so
read its `state` in `destinations` afterwards, and `problem` with it:

| `state` | Meaning |
|---|---|
| `off` | It is switched off. |
| `held` | It is on, but its output or Live is off. |
| `sending` | It is working. |
| `closed` | Its window was closed. |
| `missing` | Its screen, device or driver isn't there, or none is chosen. |
| `waiting`, `connecting`, `retrying` | A stream isn't connected, and keeps trying. |
| `failed` | A stream or a recording can't run, and has stopped trying. |
| `stopped` | It should be sending, and isn't. |

### Songs

<!-- commands song.get song.create song.update song.delete rundown.getSong rundown.updateSong: made by tools/api_docs.py -->

| Command | Arguments | What it does | Scope |
| --- | --- | --- | --- |
| `song.get` | `song` | Return a song, words and all. | `read` |
| `song.create` | `title`, `lyrics`, `verseOrder`, `authors?`, `songbooks?`, `copyright?`, `ccliSongNumber?`, `showCopyright?`, `key?`, `transpose?`, `capo?`, `playSpelling?`, `meter?`, `topics?`, `comments?` | Add a song to the library. | `library` |
| `song.update` | `song`, `title?`, `lyrics?`, `verseOrder?`, `authors?`, `songbooks?`, `copyright?`, `ccliSongNumber?`, `showCopyright?`, `key?`, `transpose?`, `capo?`, `playSpelling?`, `meter?`, `topics?`, `comments?` | Change a song of the library. What is left out stays as it is. | `library` |
| `song.delete` | `song` | Delete a song from the library. | `library` |
| `rundown.getSong` | `item` | Return a song item's own copy of its song. | `read` |
| `rundown.updateSong` | `item`, `title?`, `lyrics?`, `verseOrder?`, `transpose?`, `capo?`, `playSpelling?` | Change a song item's own copy of its song. What is left out stays as it is. | `rundown` |

| Argument | Type | Meaning |
| --- | --- | --- |
| `song` | string | The song's id. |
| `title` | string | Its title. |
| `lyrics` | string | Its words, with a header before each verse, or a blank line between them. |
| `verseOrder` | string | The verses in the order they play: V1 C1 V2 C1. |
| `authors` | object[] | Who is credited, all of them. |
| `authors[].name` | string | Their name. |
| `authors[].roles?` | object[] | What for. |
| `authors[].roles[].type` | `words`, `music`, `translation`, `arrangement`, `other` | The credit. |
| `authors[].roles[].lang?` | string | A translation's language. |
| `songbooks` | object[] | The songbooks it is in, all of them. |
| `songbooks[].name?` | string | The book. |
| `songbooks[].entry?` | string | Its number in the book, as printed. |
| `songbooks[].tune?` | string | The tune the book sets it to. |
| `copyright` | string | Its copyright line. |
| `ccliSongNumber` | string | Its CCLI song number. |
| `showCopyright` | bool | Whether its copyright shows on its slides. |
| `key` | string | The key its chords are written in. |
| `transpose` | int | How many semitones up its chords are played from how they are written; down when negative. |
| `capo` | int | The fret of the capo, 0 to 11; 0 for none. |
| `playSpelling` | `auto`, `sharps`, `flats` | How the key it is played in is named, when it is transposed to one with two names. |
| `meter` | string | Its hymn meter. |
| `topics` | string[] | Words that group songs, all of them. |
| `comments` | string | Notes on it, never shown on an output. |
| `item` | string | The item's id, in the open service. |

<!-- end -->

A service holds its own copy of each song. `song.*` changes the library's
song and no service; `rundown.updateSong` changes the copy in the open
service, at once if it is live. Deleting can't be undone.

When you update a song, `""` clears a text and `[]` clears a list. A list is
replaced whole.

`song.create` returns `{"song": "<id>"}`. `song.get` returns the song in the
form `song.update` takes. `rundown.getSong` returns the same, with `item` in
place of `song`:

```json
{
  "song": "5f0c1d7e9a3b4c62810f2d4e6a7b8c9d",
  "title": "Amazing Grace",
  "lyrics": "---[Verse:1]---\nAmazing grace, how sweet the sound",
  "verseOrder": "V1",
  "authors": [{"name": "John Newton", "roles": [{"type": "words", "lang": null}]}],
  "songbooks": [{"name": "Hymnal", "entry": "108", "tune": "New Britain"}],
  "copyright": "Public domain",
  "ccliSongNumber": "22025",
  "showCopyright": false,
  "key": "G",
  "transpose": 0,
  "capo": 0,
  "playSpelling": "auto",
  "meter": "8.6.8.6",
  "topics": ["Grace"],
  "comments": null
}
```

**Lyrics** are one text. Each verse has a header, and a blank line comes
between verses but never inside one. Chords go in square brackets before their
syllable:

```
---[Verse:1]---
[G]Amazing grace, how [C]sweet the [G]sound
That saved a wretch like me

---[Chorus:1]---
My chains are gone, I've been set free
```

The kinds are `Verse`, `Chorus`, `Pre-Chorus`, `Bridge`, `Intro`, `Ending` and
`Other`, numbered from 1 to 99. Lyrics with no headers are split into verses
at the blank lines.

**`verseOrder`** names verses by the first letter of their kind and their
number: `V1 C1 V2 C1`. It can't name a verse the lyrics don't have, so send
both when you remove one. Keep any `T1` (a title slide) or `TH1` (a change of
theme) you find in it.

### Web pages

<!-- commands webPage.get webPage.create webPage.update webPage.move webPage.delete: made by tools/api_docs.py -->

| Command | Arguments | What it does | Scope |
| --- | --- | --- | --- |
| `webPage.get` | `page` | Return a web page's details. | `read` |
| `webPage.create` | `url`, `name?`, `width?`, `height?`, `zoom?`, `folder?` | Add a web page to the library. | `library` |
| `webPage.update` | `page`, `url?`, `name?`, `width?`, `height?`, `zoom?` | Change a web page of the library. What is left out stays as it is. | `library` |
| `webPage.move` | `page`, `folder?`, `index?` | Move a web page into a folder. | `library` |
| `webPage.delete` | `page` | Delete a web page from the library. | `library` |

| Argument | Type | Meaning |
| --- | --- | --- |
| `page` | string | The web page's id. |
| `url` | string | Its address, http or https. |
| `name` | string | Its name. Empty for its site's. |
| `width` | int | How wide it is drawn, in pixels, 160 to 7680. |
| `height` | int | How high it is drawn, in pixels, 160 to 7680. |
| `zoom` | number | How large what is on it is drawn, 0.25 to 5; 1 is as it is. |
| `folder` | string | The folder's id. Without it, the top level. |
| `index` | int | Its place, counted from 0. Without it, the end. |

<!-- end -->

`webPage.create` returns `{"page": "<id>"}`, and `webPage.get` returns `page`,
`name`, `url`, `width`, `height` and `zoom`. Services and stacks hold their own
copy of a page, which these commands don't change. Deleting can't be undone.

### Media files

<!-- commands image.rename image.move image.delete video.rename video.move video.delete audio.rename audio.move audio.delete: made by tools/api_docs.py -->

Scope: `library`

| Command | Arguments | What it does |
| --- | --- | --- |
| `image.rename` | `filename`, `name` | Rename an image. |
| `image.move` | `filename`, `folder?`, `index?` | Move an image into a folder. |
| `image.delete` | `filename` | Delete an image from the library. |
| `video.rename` | `filename`, `name` | Rename a video. |
| `video.move` | `filename`, `folder?`, `index?` | Move a video into a folder. |
| `video.delete` | `filename` | Delete a video from the library. |
| `audio.rename` | `filename`, `name` | Rename a sound. |
| `audio.move` | `filename`, `folder?`, `index?` | Move a sound into a folder. |
| `audio.delete` | `filename` | Delete a sound from the library. |

| Argument | Type | Meaning |
| --- | --- | --- |
| `filename` | string | The file's name in the library. |
| `name` | string | Its new title. The file's extension stays. |
| `folder` | string | The folder's id. Without it, the top level. |
| `index` | int | Its place, counted from 0. Without it, the end. |

<!-- end -->

A file's `filename` stays when it is renamed, and items already in a service
keep the old title.

A file moved leaves every folder it was in. The exception is a move with an
`index` to a folder that already holds it: that only reorders it there, and it
stays in its other folders. Files in no folder are listed by title, so there
`index` is refused.

Deleting can't be undone, and reaches every computer the library is synced to.
A file that a service, a signage program or a Freeform item uses leaves the
library's lists but still plays there. What is live can be deleted: its stack
is not cleared, but it may not show or play again.

### Freeform items

<!-- commands freeform.rename freeform.move freeform.delete: made by tools/api_docs.py -->

Scope: `library`

| Command | Arguments | What it does |
| --- | --- | --- |
| `freeform.rename` | `freeform`, `name` | Rename a Freeform item. |
| `freeform.move` | `freeform`, `folder?`, `index?` | Move a Freeform item into a folder. |
| `freeform.delete` | `freeform` | Delete a Freeform item from the library. |

| Argument | Type | Meaning |
| --- | --- | --- |
| `freeform` | string | The Freeform item's id. |
| `name` | string | Its new name. |
| `folder` | string | The folder's id. Without it, the top level. |
| `index` | int | Its place, counted from 0. Without it, the end. |

<!-- end -->

Services, signage programs and stacks hold their own copy of an item, which
renaming or deleting it doesn't change. Neither is allowed while the item is
open in the slide editor on the computer. Deleting can't be undone.

### Folders

<!-- commands folder.*: made by tools/api_docs.py -->

Scope: `library`

| Command | Arguments | What it does |
| --- | --- | --- |
| `folder.create` | `kind`, `name`, `folder?` | Add a folder to the library. |
| `folder.rename` | `kind`, `folder`, `name` | Rename a folder. |
| `folder.move` | `kind`, `folder`, `into?`, `index?` | Move a folder, with all that is in it. |
| `folder.delete` | `kind`, `folder` | Delete a folder from the library, with all that is in it. |

| Argument | Type | Meaning |
| --- | --- | --- |
| `kind` | `images`, `videos`, `audio`, `freeform`, `web-pages` | The library list the folder is in. |
| `name` | string | The folder's name. |
| `folder` of `folder.rename`, `folder.move`, `folder.delete` | string | The folder's id. |
| `folder` of `folder.create` | string | The folder to make it in. Without it, the top level. |
| `into` | string | The folder to move it into. Without it, the top level. |
| `index` | int | Its place, counted from 0. Without it, the end. |

<!-- end -->

`folder.create` returns `{"folder": "<id>"}`. Deleting a folder deletes what is
in it as that kind's own command does, and is refused if one of its Freeform
items is open in the slide editor.

**`index`**, here and in an item's own `.move`, is its place after the move.
Folders are counted among folders and items among items, though a library list
has both, folders first. To reorder a folder, move what is in it to the same
folder. An `index` past the end means last.

### Services

<!-- commands service.*: made by tools/api_docs.py -->

| Command | Arguments | What it does | Scope |
| --- | --- | --- | --- |
| `service.open` | `service` | Open a service. | `control` |
| `service.close` |  | Close the open service. | `control` |
| `service.create` | `name` | Make an empty service, dated now. It does not open. | `rundown` |
| `service.duplicate` | `service`, `name` | Copy a service with all its items. The copy is dated now, and does not open. | `rundown` |
| `service.rename` | `service`, `name` | Rename a service. | `rundown` |
| `service.setDate` | `service`, `serviceAt` | Set when a service is held. | `rundown` |
| `service.setTags` | `service`, `tags` | Set a service's tags. | `rundown` |
| `service.delete` | `service` | Delete a service. | `rundown` |

| Argument | Type | Meaning |
| --- | --- | --- |
| `service` | string | The service's id. |
| `name` of `service.create` | string | Its name. |
| `name` of `service.duplicate` | string | The copy's name. |
| `name` of `service.rename` | string | Its new name. |
| `serviceAt` | string | When it is held, as 2026-12-24T19:00:00, in this computer's time. Empty for no date. |
| `tags` | string[] | Every tag it is to have; empty for none. |

<!-- end -->

Opening or closing a service clears every stack. Deleting one can't be undone.
`service.create` and `service.duplicate` return `{"service": "<id>"}`.

### Playing the rundown

These need an open service.

<!-- commands rundown.play rundown.next rundown.previous section.*: made by tools/api_docs.py -->

Scope: `control`

| Command | Arguments | What it does |
| --- | --- | --- |
| `section.play` | `item` | Play the items under a divider, one after another. They go live at once, past a stack's Preview. A section that plays already plays on. |
| `section.stop` | `item` | Stop playing the items under a divider. What is live stays. |
| `rundown.play` | `item`, `line?`, `stack?`, `live?` | Play an item. A divider is refused. |
| `rundown.next` | `stack?`, `live?` | Play the item after the one live on a stack: the next one in the rundown that plays there, past dividers. Refused when there is none, or when nothing of the service is live there. |
| `rundown.previous` | `stack?`, `live?` | Play the item before the one live on a stack: the one before it in the rundown that plays there, past dividers. Refused when there is none, or when nothing of the service is live there. |

| Argument | Type | Meaning |
| --- | --- | --- |
| `item` of `section.play`, `section.stop` | string | The divider's id, in the open service. |
| `item` of `rundown.play` | string | The item's id, in the open service. |
| `line` | int | The line to start at, counted from 0. |
| `stack` of `rundown.next`, `rundown.previous` | string | The stack. Without it, the connection's tab, or the console's over HTTP. |
| `stack` of `rundown.play` | string | The stack to send to. Without it, where the console would send it. |
| `live` | bool | Go live at once. Without it, on a stack with a Preview it is cued. |

<!-- end -->

`rundown.next` and `rundown.previous` move between items; `slide.next` moves
within one. On a stack with a Preview, sending `rundown.next` again cues the
same item until it is taken.

If you play an item on a stack that isn't its own, neither its actions nor its
section's run, the rundown doesn't mark it live, and `rundown.next` doesn't go on
from it.

A section is the items under a divider, up to the next one. While it plays,
each slide stays for the divider's `intervalSec`, and a video or sound that
doesn't loop plays to its end. Clearing its stack, playing something else
there or setting that stack's auto-advance stops it.

### Editing the rundown

These need an open service.

<!-- commands rundown.add* rundown.setDivider rundown.remove rundown.move rundown.reorder rundown.setStack rundown.setActions: made by tools/api_docs.py -->

Scope: `rundown`

| Command | Arguments | What it does |
| --- | --- | --- |
| `rundown.addSong` | `song`, `index?` | Add a song. |
| `rundown.addBible` | `bible`, `book`, `chapter`, `verseStart`, `verseEnd`, `index?` | Add a Bible passage. |
| `rundown.addFreeform` | `freeform`, `index?` | Add a Freeform item. |
| `rundown.addFreeformFolder` | `folder`, `index?` | Add a Freeform folder. |
| `rundown.addImage` | `filename`, `index?` | Add an image. |
| `rundown.addImageFolder` | `folder`, `index?` | Add an image folder. |
| `rundown.addVideo` | `filename`, `index?` | Add a video. |
| `rundown.addVideoFolder` | `folder`, `index?` | Add a video folder. |
| `rundown.addAudio` | `filename`, `index?` | Add a sound. |
| `rundown.addAudioFolder` | `folder`, `index?` | Add an audio folder. |
| `rundown.addWebPage` | `page`, `index?` | Add a web page. |
| `rundown.addWebPageFolder` | `folder`, `index?` | Add a folder of web pages. |
| `rundown.addLiveSource` | `source`, `index?` | Add a live source. |
| `rundown.addDivider` | `title?`, `intervalSec?`, `loop?`, `playNext?`, `index?` | Add a divider. |
| `rundown.setDivider` | `item`, `title?`, `intervalSec?`, `loop?`, `playNext?` | Change a divider. What is left out stays as it is. |
| `rundown.remove` | `item` | Remove an item. |
| `rundown.move` | `item`, `index` | Move an item to a place. |
| `rundown.reorder` | `items` | Put every item in this order. |
| `rundown.setStack` | `item`, `stack` | Choose the stack an item plays on. |
| `rundown.setActions` | `item`, `actions` | Set what else happens when an item is played or a section starts. |

| Argument | Type | Meaning |
| --- | --- | --- |
| `song` | string | The song's id. |
| `index` | int | Its place, counted from 0. Without it, the end. |
| `index` of `rundown.move` | int | Its new place, counted from 0. |
| `bible` | string | The Bible's id. |
| `book` | string | The book, as the Bible names it. |
| `chapter` | int | The chapter. |
| `verseStart` | int | The first verse. |
| `verseEnd` | int | The last verse. |
| `freeform` | string | The Freeform item's id. |
| `folder` | string | The folder's id. |
| `filename` | string | The file's name in the library. |
| `page` | string | The web page's id. |
| `source` | string | The source's id, as the library lists it. |
| `title` | string | What the divider says. |
| `intervalSec` | int | How long each slide of its section stays when the section is played, in seconds: 1 to 3600. |
| `loop` | bool | Its section starts again after its last item. |
| `playNext` | bool | After its section's last item, the next section plays. Ignored while `loop` is on. |
| `item` | string | The item's id, in the open service. |
| `item` of `rundown.setDivider` | string | The divider's id, in the open service. |
| `items` | string[] | Every item's id, in the new order. |
| `stack` | string | The stack's id. Empty for the one its type plays on. |
| `actions` | object[] | Its actions, in order, at most 100. Each does one thing. |
| `actions[].play?` | string | The id of the item to play. A divider plays its section, which starts after the other actions. |
| `actions[].clear?` | string | The id of the stack to clear. |
| `actions[].startTimer?` | string | The id of the timer to start. |
| `actions[].pauseTimer?` | string | The id of the timer to pause. |
| `actions[].resetTimer?` | string | The id of the timer to reset. |
| `actions[].blank?` | bool | true to blank, false to lift it: the `output` or `stack` named, or every output that is on, except those that ignore a global blank. |
| `actions[].freeze?` | bool | The same, to freeze. |
| `actions[].gainDb?` | number | The level to set in the Audio Mixer, for the `output` or `stack` named, in decibels: 0 is the most, and -96 is silence. It stays set. |
| `actions[].mute?` | bool | true to mute the `output` or `stack` named, false to unmute it. |
| `actions[].output?` | string | The id of the output to blank, freeze or change. |
| `actions[].stack?` | string | The id of the stack to blank, freeze, mute or set the level of. |
| `actions[].sendMessage?` | string | The stage message to put up, at most 500 characters. |
| `actions[].clearMessage?` | bool | true to take the stage message down. |
| `actions[].playMedia?` | string | The id of the stack whose video or audio to play. |
| `actions[].pauseMedia?` | string | The id of the stack whose video or audio to pause. |
| `actions[].restartMedia?` | string | The id of the stack whose video or audio to play from its start. |
| `actions[].seekMedia?` | string | The id of the stack whose video or audio to move to `seconds`. |
| `actions[].skipMedia?` | string | The id of the stack whose video or audio to move by `seconds`. |
| `actions[].seconds?` | int | Where `seekMedia` goes, or how far `skipMedia` does: below 0 goes back. |
| `actions[].showStack?` | string | The id of a stack `output` is to show from now on. |
| `actions[].hideStack?` | string | The id of a stack `output` is to leave out from now on. |
| `actions[].showContent?` | `song`, `bible`, `freeform`, `image`, `video`, `audio`, `web`, `live` | A content type `output` is to show from now on. |
| `actions[].hideContent?` | `song`, `bible`, `freeform`, `image`, `video`, `audio`, `web`, `live` | A content type `output` is to leave out from now on. |
| `actions[].headerOnly?` | bool | A divider's only. true to run it when the section's header is used or the section is played, and not when an item starts the section. |

<!-- end -->

Each `rundown.add...` returns the ids it made, as `{"items": ["<id>"]}`. A
folder of anything but images makes one item for each thing in it.

An item's actions run each time it goes live. They can't play an item on its own
stack, or clear or freeze that stack. A level, a mute, and a stack or content type
turned on or off on an output are set before the item goes live, and stay as if
set by hand.

A divider's actions run when its section starts: its header is double-clicked in
the app, it is played as a whole or gone on to (`playNext`), or an item in it
goes live after one of another section, just before that item's own. The next
items of the section don't run them again, and a track of a section whose music
is still on its stack doesn't start it. What `headerOnly` marks is left out when
an item starts the section. An action that would play on, clear or freeze the
stack the item takes is skipped, and a section that an action plays starts after
everything else.

A timer they start that is running already, or past its time, goes on as it was:
to start one over, reset it and then start it. The timer is the library's or the
open service's, and not a `countdown_to`.

`blank` and `freeze` set, and never toggle. Those that freeze go before the item
does, wherever they are in the list, so what was showing is what is held.
Clearing a stack lifts its blank and its freeze. An output that is off is not
blanked or frozen, nor is a stack with nothing on it: put a blank after what
plays there.

### Timers

<!-- commands timer.*: made by tools/api_docs.py -->

| Command | Arguments | What it does | Scope |
| --- | --- | --- | --- |
| `timer.create` | `name`, `kind`, `service?`, `lengthSec?`, `limitSec?`, `timeOfDaySec?` | Add a timer, last in its list. | `rundown` |
| `timer.update` | `timer`, `name?`, `kind?`, `lengthSec?`, `limitSec?`, `timeOfDaySec?` | Change a timer. What is left out stays as it is. It runs on, unless its kind changes. | `rundown` |
| `timer.move` | `timer`, `index` | Move a timer to a place. | `rundown` |
| `timer.delete` | `timer` | Delete a timer. | `rundown` |
| `timer.start` | `timer` | Start a timer, or go on from where it was paused. | `control` |
| `timer.pause` | `timer` | Pause a timer. | `control` |
| `timer.reset` | `timer` | Put a timer back to not started. | `control` |

| Argument | Type | Meaning |
| --- | --- | --- |
| `name` | string | Its name, which no other in its list may have. |
| `kind` | `countdown`, `countdown_to`, `elapsed` | What it counts: down from a length (countdown), down to a time of day (countdown_to), or up (elapsed). |
| `service` | string | The id of the service it is for. Without it, it is the library's, for any service. |
| `lengthSec` | int | What a countdown counts down from, in seconds: 1 to 359999, 300 in a new one. |
| `limitSec` | int | What an elapsed timer counts up to, in seconds, at most 359999; 0 for no limit, as in a new one. |
| `timeOfDaySec` | int | The time a countdown_to counts to, on this computer's clock, in seconds from midnight: 36000 (10:00) in a new one. |
| `timer` | string | The timer's id. |
| `index` | int | Its new place in its list, counted from 0. |

<!-- end -->

`timer.create` returns `{"timer": "<id>"}`.

A clock on an output or a slide finds its timer by name. Renaming or deleting
that timer leaves the clock with nothing to show.

Starting a timer that runs, or pausing or resetting one that doesn't need it,
does nothing. All three are refused for a `countdown_to`, which runs by itself.
How a timer runs isn't synced to other computers.

What each timer reads is in [`timers`](#timers-1). It is sent again whenever
one of the times shown changes, so a client doesn't need to count. The countdown
to the service's start, which the Timers panel lists first, isn't in it.

### Stage message

<!-- commands message.*: made by tools/api_docs.py -->

Scope: `control`

| Command | Arguments | What it does |
| --- | --- | --- |
| `message.send` | `text` | Put a stage message up, in place of the one that is. |
| `message.clear` |  | Take the stage message down. |

| Argument | Type | Meaning |
| --- | --- | --- |
| `text` | string | The message, at most 500 characters. Line breaks become spaces. |

<!-- end -->

The message shows wherever the theme or the Freeform slide that is live has
`{alert-message}`. The one that is up is `message` in [`show`](#show).

## State

The state is what a `snapshot` or `GET /api/v1/state` holds, in the sections
below. `program`, `preview` and their lines and images are of one stack: your
WebSocket's tab, or over HTTP the console's tab or `?stack=<id>`. So are the
`live` and `cued` of `rundown`'s items. While nothing is live or cued on your
tab, they show the frontmost stack that holds something. `program.stack` says
which it is.

Stacks are listed from back to front. Outputs that are off are only in
`destinations`.

For captions, use `slideText` and `nextSlideText` in `program`. They stay while
the output is blank, so check `blank` in `outputs` and `stacks` too.

In the tables, `list[].id` is the `id` of each entry of `list`, and
`stacks.<id>.loop` is the `loop` of each entry of `stacks`, whose keys are ids.

<!-- sections *: made by tools/api_docs.py -->

### `show`

What is true of the whole show.

| Field | Type | Meaning |
| --- | --- | --- |
| `blank` | bool | Every output that is not exempt is blank. |
| `frozen` | bool | Every output that is not exempt is frozen. |
| `takeFadeMs` | int | How long this computer's Fade takes. |
| `message` | string or null | The stage message that is up. |
| `libraryRevision` | int | Moves when another library opens. |

### `stacks`

Every stack, and what it holds.

| Field | Type | Meaning |
| --- | --- | --- |
| `list` | object[] | The stacks, in order. |
| `list[].id` | string | The stack's id. |
| `list[].name` | string | Its name. |
| `list[].icon` | string | Its icon's name. |
| `list[].iconUrl` | string | Its icon, as an SVG data URL. |
| `list[].iconUrlIdle` | string | Its icon, drawn for an unselected tab. |
| `list[].iconUrlActive` | string | Its icon, drawn for the selected tab. |
| `list[].hasPreview` | bool | What is sent to it waits in a Preview until it is taken. |
| `list[].live` | bool | Something is live on it. |
| `list[].cued` | bool | Something is cued in its Preview. |
| `list[].blank` | bool | It is blank. |
| `list[].frozen` | bool | It is frozen. |
| `list[].previewBlank` | bool | What is cued will go live blank. |

### `outputs`

The outputs that are on.

| Field | Type | Meaning |
| --- | --- | --- |
| `primary` | string or null | The primary output's id: the first output that is on, or the first output when none is. |
| `list` | object[] | The outputs, in order. |
| `list[].id` | string | The output's id. |
| `list[].name` | string | Its name. |
| `list[].blank` | bool | It is blank. |
| `list[].frozen` | bool | It is frozen. |

### `destinations`

Where each output of this computer goes: its destinations, those of the outputs that are off too.

| Field | Type | Meaning |
| --- | --- | --- |
| `live` | bool | The console's Live button is on: destinations that are on send. |
| `outputs` | object[] | Every output, in order. |
| `outputs[].id` | string | The output's id. |
| `outputs[].name` | string | Its name. |
| `outputs[].on` | bool | It is switched on, on this computer. |
| `outputs[].destinations` | object[] | Its destinations, in order. |
| `outputs[].destinations[].id` | string | The destination's id. |
| `outputs[].destinations[].name` | string | Its name. |
| `outputs[].destinations[].type` | string | What it is: display (a full screen), window, audio (a sound device), ndi, syphon, srt, rtmp, record (a recording), bmd (Blackmagic) or vcam (a virtual camera). |
| `outputs[].destinations[].target` | string or null | The screen, device, NDI or Syphon name, or stream's address it sends to, or the name of its recordings; null for a window, and where none is chosen. |
| `outputs[].destinations[].on` | bool | It is switched on. |
| `outputs[].destinations[].ignoreLive` | bool | It sends whether Live is on or off. |
| `outputs[].destinations[].state` | string | Its state: off, closed, missing, held, waiting, connecting, sending, retrying, failed or stopped. |
| `outputs[].destinations[].problem` | string or null | What is wrong, in words, where the stream or the card says. |

### `rundown`

The open service and its items.

| Field | Type | Meaning |
| --- | --- | --- |
| `service` | object or null | The open service. |
| `service.id` | string | The service's id. |
| `service.name` | string | Its name. |
| `items` | object[] | The items, in order. |
| `items[].id` | string or null | The item's id. |
| `items[].title` | string | Its title. |
| `items[].type` | string | What it is: song, bible, freeform, image, video, audio, web, live or divider. |
| `items[].number` | int or null | Its number as shown, counted from 1; null for a divider. |
| `items[].live` | bool | It is live on the tab. |
| `items[].cued` | bool | It is cued on the tab. |
| `items[].stack` | string or null | The stack chosen for it; null when it goes by its type. |
| `items[].actions` | object[] | What else happens when it is played, or its section starts, in order. Each does one thing, and what it does not do is null. One that cannot run is left out: its stack, item, timer or output is gone, it now plays on, clears, freezes or works the media of the item's own stack, or its timer now counts to a time of day. |
| `items[].actions[].play` | string or null | The id of the item it plays. A divider plays its section. |
| `items[].actions[].clear` | string or null | The id of the stack it clears. |
| `items[].actions[].startTimer` | string or null | The id of the timer it starts. |
| `items[].actions[].pauseTimer` | string or null | The id of the timer it pauses. |
| `items[].actions[].resetTimer` | string or null | The id of the timer it resets. |
| `items[].actions[].blank` | bool or null | It blanks (true) or lifts a blank (false): every output, or the one `output` or `stack` names. |
| `items[].actions[].freeze` | bool or null | The same, for a freeze. |
| `items[].actions[].gainDb` | number or null | The level it sets in the Audio Mixer, for the `output` or `stack` named, in decibels: 0 is the most, and -96 is silence. |
| `items[].actions[].mute` | bool or null | It mutes (true) or unmutes (false) the `output` or `stack` named. |
| `items[].actions[].output` | string or null | The id of the output it blanks, freezes or changes. |
| `items[].actions[].stack` | string or null | The id of the stack it blanks, freezes, mutes or sets the level of. |
| `items[].actions[].sendMessage` | string or null | The stage message it puts up. |
| `items[].actions[].clearMessage` | bool or null | true when it takes the stage message down. |
| `items[].actions[].playMedia` | string or null | The id of the stack whose video or audio it plays. |
| `items[].actions[].pauseMedia` | string or null | The id of the stack whose video or audio it pauses. |
| `items[].actions[].restartMedia` | string or null | The id of the stack whose video or audio it plays from its start. |
| `items[].actions[].seekMedia` | string or null | The id of the stack whose video or audio it moves to `seconds`. |
| `items[].actions[].skipMedia` | string or null | The id of the stack whose video or audio it moves by `seconds`. |
| `items[].actions[].seconds` | int or null | Where `seekMedia` goes, or how far `skipMedia` does: below 0 goes back. |
| `items[].actions[].showStack` | string or null | The id of a stack it has `output` show from then on. |
| `items[].actions[].hideStack` | string or null | The id of a stack it has `output` leave out from then on. |
| `items[].actions[].showContent` | string or null | A content type it has `output` show from then on: an item's `type`. |
| `items[].actions[].hideContent` | string or null | A content type it has `output` leave out from then on: an item's `type`. |
| `items[].actions[].headerOnly` | bool or null | An item that starts the section does not run it; null for an item that is not a divider. |
| `items[].filename` | string or null | An image's file. |
| `items[].section` | object or null | A divider's section, the items under it; null for any other item. |
| `items[].section.playing` | bool | It is being played as a whole. |
| `items[].section.intervalSec` | int | How long each slide stays when it is, in seconds. |
| `items[].section.loop` | bool | It then starts again after its last item. |
| `items[].section.playNext` | bool | After its last item, the next section plays, unless `loop` is on. |

### `autoAdvance`

Each stack's auto-advance.

| Field | Type | Meaning |
| --- | --- | --- |
| `stacks` | map of object | The settings, by the stack's id. |
| `stacks.<id>.enabled` | bool | It is running. |
| `stacks.<id>.intervalSec` | int | How long each slide stays, in seconds. |
| `stacks.<id>.loop` | bool | At the end, it starts again. |

### `mixer`

The Audio Mixer: the sound of each stack, and of each output that is on.

| Field | Type | Meaning |
| --- | --- | --- |
| `stacks` | map of object | Each stack's sound, by the stack's id. |
| `stacks.<id>.gainDb` | number | Its level, in decibels: 0 is the most, and -96 is silence. |
| `stacks.<id>.muted` | bool | It is muted. |
| `stacks.<id>.listen` | bool | It is heard on this computer's Listen. |
| `stacks.<id>.preview` | object or null | The sound of what is cued in its Preview; null for a stack with no Preview. |
| `stacks.<id>.preview.gainDb` | number | Its level, in decibels: 0 is the most, and -96 is silence. |
| `stacks.<id>.preview.muted` | bool | It is muted. |
| `stacks.<id>.preview.listen` | bool | It is heard on this computer's Listen. |
| `outputs` | map of object | Each output's sound, by the output's id. |
| `outputs.<id>.gainDb` | number | Its level, in decibels: 0 is the most, and -96 is silence. |
| `outputs.<id>.muted` | bool | It is muted. |
| `outputs.<id>.listen` | bool | It is heard on this computer's Listen. |

### `timers`

The timers, and what each reads now.

| Field | Type | Meaning |
| --- | --- | --- |
| `library` | object[] | The library's own, in order. |
| `library[].id` | string | The timer's id. |
| `library[].name` | string | Its name. |
| `library[].kind` | string | What it counts: down from a length (countdown), down to a time of day (countdown_to), or up (elapsed). |
| `library[].lengthSec` | int | What a countdown counts down from, in seconds. |
| `library[].limitSec` | int or null | What an elapsed timer counts up to, in seconds; null for no limit. |
| `library[].timeOfDaySec` | int | The time a countdown_to counts to, in seconds from midnight. |
| `library[].state` | string | Its state: idle (not started), running or paused. A countdown_to always runs. |
| `library[].text` | string | What it reads, as 4:05; a countdown past its end, as -0:45. |
| `library[].shownSec` | int | The same, in seconds. |
| `service` | object[] | The open service's, in order. |
| `service[].id` | string | The timer's id. |
| `service[].name` | string | Its name. |
| `service[].kind` | string | What it counts: down from a length (countdown), down to a time of day (countdown_to), or up (elapsed). |
| `service[].lengthSec` | int | What a countdown counts down from, in seconds. |
| `service[].limitSec` | int or null | What an elapsed timer counts up to, in seconds; null for no limit. |
| `service[].timeOfDaySec` | int | The time a countdown_to counts to, in seconds from midnight. |
| `service[].state` | string | Its state: idle (not started), running or paused. A countdown_to always runs. |
| `service[].text` | string | What it reads, as 4:05; a countdown past its end, as -0:45. |
| `service[].shownSec` | int | The same, in seconds. |

### `program`

What is live on the tab.

| Field | Type | Meaning |
| --- | --- | --- |
| `stack` | string | The stack this is. |
| `content` | string or null | What it holds: song, bible, freeform, image, video, audio, web or live; null for nothing. |
| `title` | string or null | Its title. |
| `item` | string or null | The item of the open service it came from. |
| `gallery` | bool | A Freeform item shown as a gallery: each line is a slide. |
| `line` | int or null | The current line, or picture of a picture folder. |
| `lineCount` | int | How many there are. |
| `step` | int | The slide's current build, counted from 0. |
| `stepCount` | int | How many builds the slide has: 1 for none. |
| `slides` | map of int | The slide each output shows, by the output's id. |
| `slideText` | object or null | The words of the slide the primary output shows, whether or not it is blank. Null for what has no lines of words, or none on that output. |
| `slideText.text` | string | The slide's lines, a newline between them. |
| `slideText.label` | string or null | The first line's label, as v1, c2 or 3:16. |
| `nextSlideText` | object or null | The next slide's, in the same way; null on the last. |
| `nextSlideText.text` | string | The slide's lines, a newline between them. |
| `nextSlideText.label` | string or null | The first line's label, as v1, c2 or 3:16. |
| `filename` | string or null | The picture showing. |
| `playback` | object or null | The video or sound. |
| `playback.playing` | bool | It is playing, not paused. |
| `playback.positionSec` | number | Where it is, in seconds. Sent at most four times a second. |
| `playback.durationSec` | number | Its length, in seconds; 0 until it is known. |
| `web` | object or null | The web page. |
| `web.url` | string or null | The address it is on now. |
| `web.loading` | bool | It is still loading. |
| `web.problem` | string or null | Why it does not show. |
| `web.canGoBack` | bool | There is a page before this one. |
| `liveSource` | object or null | The live source. |
| `liveSource.problem` | string or null | Why it does not show. |
| `liveSource.lost` | bool | Its picture stopped coming. |

### `programLines`

The lines of what is live.

| Field | Type | Meaning |
| --- | --- | --- |
| `stack` | string | The stack whose lines these are. |
| `build` | int | Changes whenever the slides do. |
| `lines` | object[] | The lines, in order. |
| `lines[].text` | string | The line's words; empty for an empty line. |
| `lines[].label` | string or null | Its label, as v1, c2 or 3:16. |
| `lines[].verse` | string or null | The verse that starts on this line, as v1, c2 or 3:16; null when none does. |
| `slides` | map of int[] | For each output, by its id, the slide each line is on. |
| `next` | (int or null)[] | For each line, the line slide.next goes to; null at the end. |
| `previous` | (int or null)[] | For each line, the line slide.previous goes to; null at the start. |

### `programImages`

The picture folder that is live.

| Field | Type | Meaning |
| --- | --- | --- |
| `folderName` | string or null | The folder's name; null for a single image. |
| `filenames` | string[] | The pictures, in order. |
| `index` | int or null | The picture showing; null when there are none. |

### `preview`

What is cued on the tab. Its fields are those of [`program`](#program).

### `previewLines`

The lines of what is cued. Its fields are those of [`programLines`](#programlines).

### `previewImages`

The picture folder that is cued. Its fields are those of [`programImages`](#programimages).

<!-- end -->

## Events

Events come over the WebSocket, to a connection that asked for them with
`subscribe`.

<!-- events *: made by tools/api_docs.py -->

| Event | Data | When |
| --- | --- | --- |
| `item.live` | `stack`, `content`, `title`, `item` | Something new is live on a stack: sent there, taken from its Preview, or sent again. |
| `item.cued` | `stack`, `content`, `title`, `item` | Something new is cued in a stack's Preview: sent there, or sent back there by a take. |
| `slide.changed` | `stack`, `line`, `step`, `label` | What is live on a stack went to another line, or another build of its slide. |
| `media.ended` | `stack`, `content`, `title`, `item` | A video or sound live on a stack played to its end. Never while it loops. |
| `stack.cleared` | `stack`, `side` | A side of a stack that held something holds nothing. |
| `stack.blanked` | `stack`, `blank` | A stack's blank went on or off. |
| `stack.frozen` | `stack`, `frozen` | A stack's freeze went on or off. |
| `output.blanked` | `output`, `blank` | An output's blank went on or off. |
| `output.frozen` | `output`, `frozen` | An output's freeze went on or off. |
| `service.opened` | `service`, `name` | Another service is open, or none. |
| `rundown.changed` | `service` | The open service's items changed: added, removed, moved or edited, here or on another computer. |

| Field | Type | Meaning |
| --- | --- | --- |
| `stack` | string | The stack's id. |
| `content` | string | What it is: song, bible, freeform, image, video, audio, web or live. |
| `title` | string or null | Its title. |
| `item` | string or null | The item of the open service it came from; null for one played from the library. |
| `line` | int | The line, or the picture in a picture folder, counted from 0. |
| `step` | int | The slide's build, counted from 0. |
| `label` | string or null | The line's label, as v1, c2 or 3:16. |
| `side` | string | Which side: program (what was live) or preview (what was cued). |
| `blank` | bool | It is blank now. |
| `frozen` | bool | It is frozen now. |
| `output` | string | The output's id. |
| `service` of `service.opened` | string or null | The service's id; null when none is open. |
| `service` of `rundown.changed` | string | The open service's id. |
| `name` | string or null | Its name; null when none is open. |

<!-- end -->

An event comes after the patch that shows the change. A command raises events
only for where it left the show: `rundown.play` with a `line` raises
`item.live`, and no `slide.changed`.

Play, pause and seek raise none, and neither do timers, the stage message or
changes to tabs, settings or which outputs are on. Follow the state for those.

## Library

`GET /api/v1/library/<kind>` lists a page of the library. All kinds take
`offset` and `limit` (50 unless sent, 200 at most):

```bash
curl -H "Authorization: Bearer $TOKEN" "$API/library/songs?q=grace&limit=2"
```

```json
{
  "total": 14,
  "offset": 0,
  "rows": [
    {"type": "item", "id": "5f0c1d7e9a3b4c62810f2d4e6a7b8c9d", "title": "Amazing Grace", "authors": "John Newton", "matchedLine": null},
    {"type": "item", "id": "a17c3e5092b84d6f8e0a1c2b3d4e5f60", "title": "Come Thou Fount", "authors": null, "matchedLine": "Streams of mercy, never ceasing, call for songs of grace"}
  ]
}
```

| Kind | Parameters | Fields of a row |
|---|---|---|
| `songs` | `q` | `id`, `title`, `authors`, `matchedLine` |
| `freeform` | `folder`, `q` | `id`, `name`, `revision` |
| `bibles` | `q` | `id`, `name` |
| `bible-books` | `bible`, `q` | `book` |
| `bible-chapters` | `bible`, `book` | `chapter` |
| `bible-verses` | `bible`, `book`, `chapter` | `verse`, `text` |
| `images`, `videos`, `audio` | `folder`, `q` | `filename`, `title` |
| `web-pages` | `folder`, `q` | `id`, `name`, `url`, `revision` |
| `live-sources` | `q` | `id`, `kind`, `kindLabel`, `name`, `detail`, `signal`, `live`, `url`, `revision` |
| `services` | `tag`, `q` | `id`, `name`, `serviceAt`, `createdAt`, `tags`, `open` |
| `service-tags` | `q` | `name`, `count` |

- A row's `type` is `item` or `folder`. A folder has only `id` and `name`; send
  its id as `folder` to list it. Without `folder` you get the top level.
- `q` searches the folder listed, not those inside it. For songs, it searches
  the lyrics too, and `matchedLine` is the line that matched.
- A media file's `filename` is its id. It doesn't change when the file is
  renamed.
- `live-sources` are the cameras, inputs and NDI sources found now, and the
  saved streams. The app starts looking when you ask, so the first answer can
  be short: ask again within 5 seconds. `kind` is `ndi`, `device`, `decklink`
  or `stream`, and `signal` is `ok`, `lost` or null.
- `services` come newest first. Times are the computer's local time, and
  `serviceAt` can be null.

## Sending files

1. `upload.start` says what is coming, and returns an id and the most that one
   part may hold: `{"upload": "7d0f3b1c...", "partBytes": 1048576}`.
2. `POST /api/v1/uploads/<upload>?offset=<n>` sends a part. The body is the
   bytes, and `offset` is how many came before them. Send one part at a time.
3. Each answer says how much is `received`: send the next part from there.
   After the last part, `filename` is the file's id in the library.

```bash
curl -H "Authorization: Bearer $TOKEN" \
  -d '{"kind": "images", "name": "beach.jpg", "bytes": 1500000}' \
  $API/commands/upload.start

head -c 1048576 beach.jpg | curl -H "Authorization: Bearer $TOKEN" \
  --data-binary @- "$API/uploads/7d0f3b1c9e5a4f6288b1c0d2e3f4a596?offset=0"
# {"received": 1048576, "filename": null}

tail -c +1048577 beach.jpg | curl -H "Authorization: Bearer $TOKEN" \
  --data-binary @- "$API/uploads/7d0f3b1c9e5a4f6288b1c0d2e3f4a596?offset=1048576"
# {"received": 1500000, "filename": "3f9a1c5be27d48f09b6a7c8d9e0f1a2b.jpg"}
```

<!-- commands upload.*: made by tools/api_docs.py -->

Scope: `library`

| Command | Arguments | What it does |
| --- | --- | --- |
| `upload.start` | `kind`, `name`, `bytes`, `folder?` | Start sending a picture, video or sound to the library. |
| `upload.cancel` | `upload` | Stop sending a file, and drop what was sent of it. |

| Argument | Type | Meaning |
| --- | --- | --- |
| `kind` | `images`, `videos`, `audio` | The library list it is for. |
| `name` | string | The file's name, with its extension. The library shows it without that, as the title. |
| `bytes` | number | The file's size, in bytes: a whole number. |
| `folder` | string | The folder's id. Without it, the top level. |
| `upload` | string | The upload's id. |

<!-- end -->

If an answer doesn't come, send the same part again. After `busy`, wait a
second and send it again. After `invalid_args`, `too_large` or a token error,
correct the request. Any other error ends the upload, and so do 30 minutes
without a part.

A part must arrive within 10 seconds, so send smaller ones on a slow network.

| `kind` | Extensions | Largest file |
|---|---|---|
| `images` | `.jpg`, `.jpeg`, `.png`, `.gif`, `.webp`, `.bmp` | 50 MiB |
| `videos` | `.mp4`, `.webm`, `.ogg`, `.mov`, `.avi`, `.mkv` | 8 GiB |
| `audio` | `.mp3`, `.wav`, `.m4a`, `.aac`, `.flac`, `.ogg`, `.oga`, `.opus`, `.aif`, `.aiff` | 2 GiB |

## Pictures

| Route | Picture |
|---|---|
| `/api/v1/thumbs/output/<output>` | What an output shows now, or one slide (PNG) |
| `/api/v1/thumbs/media/images/<filename>` | An image (JPEG) |
| `/api/v1/thumbs/media/videos/<filename>` | A frame of a video (JPEG) |
| `/api/v1/thumbs/freeform/<id>` | A Freeform item's first slide (PNG) |
| `/api/v1/thumbs/web-page/<id>` | A web page as it last looked (JPEG) |
| `/api/v1/thumbs/live-source/<id>` | A live source a moment ago (JPEG) |

A web page or a live source has no picture, and gets a 404, until the app has
made one.

Percent-encode the id. A live source's can hold slashes, so encode it twice:
`stream:srt://cam:9000` is `stream%253Asrt%253A%252F%252Fcam%253A9000`.

| Parameter | Meaning |
|---|---|
| `width` | 160, 320 (the default) or 640. |
| `revision` | Any text that changes when the picture does. |
| `slide` | Outputs only: the slide to draw, counted from 0. Without it, what the output shows now. |
| `stack` | Outputs only: the stack the slide is of. Without it, the console's tab. |
| `side` | Outputs only: `preview` for a slide of what is cued. |

The same URL can keep returning the same picture, so **send a new `revision`
when the picture may have changed**:

| Picture | What to send as `revision` |
|---|---|
| A slide | `build` of `programLines` or `previewLines` |
| What an output shows now | The time |
| A Freeform item, web page or live source | `revision` of its row in the library list |
| An image or a video | `libraryRevision` of `show` |

These numbers start again when the app restarts. If you keep pictures longer
than that, put the `boot` of the WebSocket's `hello` in front:

```
/api/v1/thumbs/output/0c9d2e71?stack=main&slide=2&width=640&revision=9c41f2ab77d0e615-41
```

## Versions

Within version 1, things are only added. Nothing in this document is renamed,
removed or given another meaning without a version 2. So ignore fields,
sections and message types you don't know, and allow for new values in fields
such as `content`, `type`, `state` and `code`.
