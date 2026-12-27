# The SeventhSlide API

SeventhSlide shows songs, Bible passages, slides, pictures, video and web
pages on the screens of a church or an event. One computer runs the show.
This API lets other software on the same network run and follow that show: a
button box, a lighting desk, a captioning tool, a script, or a web page of
your own. SeventhSlide's own web remote, the page a phone opens, is a client
of the same API.

With it, a program can:

- read the show's state: what is live, the current line, the open service,
  the outputs, the Audio Mixer;
- follow that state as it changes, over a WebSocket;
- follow the Audio Mixer's sound meters;
- hear what happens as it happens: an item going live, a slide changing,
  media ending;
- run commands: go to the next slide, play a song, blank an output, mute
  a stack, change the open service, switch an output on or off;
- make, change and delete services, songs and web pages;
- add pictures, videos and sound to the library;
- search the library;
- fetch pictures of slides and media.

It works the show of the library open on that computer. It does not reach
signage programs or signage machines. It cannot change the other things in
the library (Bibles, Freeform items, themes, the media files already there),
and it switches outputs and destinations but does not make them or set them
up.

This document describes version 1.

## Words used here

| Word | Meaning |
|---|---|
| Output | A picture the app makes for an audience: the main screens, the stage display. |
| Primary output | The first output that is on, which the console's own previews show, or the first output when none is on. `outputs.primary` is its id. |
| Stack | A place to play things. An output can show several stacks at once, one over the other: lyrics over a video, for example. |
| Live | On the outputs. The console's Live button is another thing: whether the destinations send. The API calls that `live` only in `destinations` and `show.setLive`. |
| Destination | Where an output goes: a screen, a window, a sound device, an NDI source, an SRT stream, a Blackmagic card or a virtual camera. An output can have several. |
| Preview, cued | A stack can have a Preview, set on the console. What is sent to such a stack waits there, *cued*, and no output shows it. A *take* puts it live. |
| Program | What is live on a stack, as opposed to its Preview. |
| Service, item | A service is a planned list of songs, passages, media and dividers. Each is an item. One service at a time is open, and the rundown is its items. |
| Line | A slide is made of lines, and the show steps through them. In a picture folder, each picture is a line. |
| Console | The app's own window, which the operator uses. |
| Tab | The stack a person or a client is looking at. The console has one, and so does each WebSocket. |
| Token | A secret that lets a program use the API, made in Settings on the Remote & API page. See [API tokens](#api-tokens). |

## Quick start

On the computer that runs the show, open Settings, then Remote & API. Turn
on API, and save. With the web remote on too, the page shows the address,
which programs use as well; with it off, use the computer's own IP address
and the port. Under API tokens, choose New token, name it for your program,
switch on Control the show, and choose Make. Copy the token: it is shown
only this once. The examples use `192.168.1.20`, the usual port 1844, and
this token:

```bash
TOKEN=ss_ICcQdFQ0YvnpOAHKL9bbgsYTaYPPJemZvZAB8ea2rZI
```

Send it with every request, in the `Authorization` header. Read what is live:

```bash
curl -H "Authorization: Bearer $TOKEN" http://192.168.1.20:1844/api/v1/state/program
```

Go to the next slide:

```bash
curl -H "Authorization: Bearer $TOKEN" -d '{}' \
  http://192.168.1.20:1844/api/v1/commands/slide.next
```

Find a song, then play it by its id:

```bash
curl -H "Authorization: Bearer $TOKEN" \
  'http://192.168.1.20:1844/api/v1/library/songs?q=amazing+grace'
curl -H "Authorization: Bearer $TOKEN" \
  -d '{"song": "5f0c1d7e9a3b4c62810f2d4e6a7b8c9d"}' \
  http://192.168.1.20:1844/api/v1/commands/song.play
```

To follow the show, open a WebSocket. This Python script goes on one slide,
and then prints the words on the primary output each time they change. It
needs the `websockets` package, version 14 or later.

```python
import asyncio, json
import websockets

HOST = "192.168.1.20:1844"
TOKEN = "ss_ICcQdFQ0YvnpOAHKL9bbgsYTaYPPJemZvZAB8ea2rZI"

async def main():
    async with websockets.connect(
            f"ws://{HOST}/api/v1/ws",
            additional_headers={"Authorization": f"Bearer {TOKEN}"}) as ws:
        await ws.send(json.dumps({"type": "cmd", "id": "1", "name": "slide.next"}))
        shown = None
        async for text in ws:
            message = json.loads(text)
            if message["type"] in ("snapshot", "patch"):
                program = message["sections"].get("program")
                if program and program["slideText"] != shown:
                    shown = program["slideText"]
                    print(shown["text"] if shown else "(no words)")
            elif message["type"] == "ack" and not message["ok"]:
                print("refused:", message["error"])

asyncio.run(main())
```

A library that cannot set a header on a WebSocket, such as a browser's, sends
the token in its first message instead:
[A token on the WebSocket](#a-token-on-the-websocket).

## Network and access

One port serves everything: the web remote's page, the HTTP routes under
`/api/v1/` and the WebSocket. The port is 1844 unless it was changed in
Settings. The API is on while its switch, API, is on in Settings, on the
Remote & API page.

The server speaks plain HTTP. A token and the PIN keep other people out;
they do not encrypt what is sent. A web page that came over `https://` cannot
call it: browsers block `http://` and `ws://` from such a page.

There are two ways in:

- **An API token**, for a program. The operator makes one for each program,
  and chooses what it may do. This document is about programs, and they use a
  token.
- **The web remote's PIN**, for a phone. A phone that opens the web remote's
  page signs in with the PIN, or needs nothing when no PIN is set. It may do
  what that page does, and no more.

### API tokens

The operator makes a token as in [Quick start](#quick-start). The computer
keeps only a digest of it, and cannot show it again. A token looks like
`ss_` and 43 letters, digits, `-` and `_`.

A token does not run out. Revoking it, on the Remote & API page in Settings,
ends it at once: its next request gets 401, and its WebSockets are closed with
close code 1008. Making and revoking a token take effect without Save. A
token's scopes cannot be changed: revoke it and make another. Tokens are this
computer's own, and are not synced to the library's other computers.

Send the token in the `Authorization` header:

```
Authorization: Bearer ss_ICcQdFQ0YvnpOAHKL9bbgsYTaYPPJemZvZAB8ea2rZI
```

A token is read from there, or from a WebSocket's `auth` message, and from
nowhere else: not from a cookie or the URL. A request with a token that is
wrong or revoked gets 401 `unauthorized`, however good its cookie. A wrong
token never makes anyone wait, as a wrong PIN does.

### Scopes

A token holds scopes, chosen when it is made. Each command has one, which
[Command reference](#command-reference) and the schema give.

| Scope | In Settings | Grants |
|---|---|---|
| `read` | Not shown | The schema, the state and the WebSocket's sections, the events, the sound meters, the library lists, pictures, and the commands that only answer a question or move your own tab (`tab.select`, `bible.resolve`, `bible.suggestBooks`, `song.get`, `webPage.get`, `rundown.getSong`). Every token has it. |
| `control` | Control the show | Running the show: slides, video and sound, blank and freeze, takes and clears, auto-advance, sound levels and mutes, playing anything from the library or the rundown, opening and closing a service. |
| `rundown` | Edit services | Changing services: making, copying, naming, dating, tagging and deleting them, and adding, moving, linking and removing the open one's items, and editing its copies of songs. |
| `library` | Edit library items | Making, editing and deleting the library's songs and web pages, and adding pictures, videos and sound. |
| `setup` | Turn outputs on and off | Turning outputs, their destinations and the console's Live button on and off. |

A request the token's scopes do not allow gets 403 `forbidden`, and its
`error` names the scope it needs ("This needs a token with the control
scope.").

`GET /api/v1/hello` with a token, and the WebSocket's `hello` on a
connection that has one, list its scopes:

```json
{"version": 1, "webRemote": true, "needsPin": true, "signedIn": true, "scopes": ["read", "control"]}
```

The computer logs each command a token sends, by the token's name.

### A token on the WebSocket

A program that can set headers on the upgrade sends `Authorization: Bearer
...` there, as the Python script in [Quick start](#quick-start) does. With a
good token, the connection is the token's from the start, and is sent
`hello` and the `snapshot`. With a wrong one, it is turned down
([Errors](#errors)).

A browser cannot set headers on a WebSocket. A page sends the token as its
first message instead:

```json
{"type": "auth", "token": "ss_ICcQdFQ0YvnpOAHKL9bbgsYTaYPPJemZvZAB8ea2rZI"}
```

```js
const ws = new WebSocket("ws://192.168.1.20:1844/api/v1/ws");
ws.onopen = () => ws.send(JSON.stringify({type: "auth", token: TOKEN}));
```

A connection with no token on its upgrade, which the web remote would not let
in (from another site's page, with a PIN set and no sign-in, or with the web
remote off), waits for its token. It is sent nothing until then.

- An `auth` with a good token within 5 seconds: the connection is sent
  `hello`, with `scopes`, and the `snapshot`, and goes on as any other.
- A wrong token, any other message first, or nothing in 5 seconds: it is
  closed with close code 1008.

A connection the web remote lets in, such as one with no PIN set, starts at
once, with what the web remote may do. An `auth` makes it the token's: it is
sent `hello` again, now with `scopes`, and a new `snapshot`. So a page can
always send `auth` first, and start from the `hello` that has `scopes`. A
wrong token closes it with 1008, as for a connection waiting for its token.
An `auth` on a connection that has a token is answered with an `error`
message, and changes nothing.

### The web remote's PIN

The web remote, the page a phone opens, signs in with the PIN through
`POST /api/v1/sign-in`, and gets a cookie. With no PIN set, it needs no
sign-in, and every device on the network may do what it does. It may do what
its page does and no more: anything else gets 403 `forbidden`. The list is
`fixtures/remote/pin_access.json` in SeventhSlide's source. It can change with
the page from one release to the next, so a program uses a token.

After a wrong PIN, that device has to wait before it can try again, longer
each time.

### The switches

The Remote & API page has two switches, which take effect when Settings is
saved.

- **API** runs the server. Off, nothing is answered: no API, no web remote.
- **Web remote** can be on only while API is. Off, its page is not served
  (404), its connections are closed, and a request without a token gets 403.
  Only `hello` still answers one, with
  `"webRemote": false, "needsPin": true, "signedIn": false`. Tokens keep
  working.

### Who is answered

- Only computers on the local network: loopback, link-local and private
  addresses (10.0.0.0/8, 172.16.0.0/12, 192.168.0.0/16, 100.64.0.0/10 and
  IPv6's fc00::/7). A connection from any other address is closed as it
  arrives. This holds for tokens too.
- A request without a token must have a `Host` that is an IP address,
  `localhost`, a name that ends in `.local`, or the computer's own host name.
  Any other gets 403.
- A request without a token under `/api/v1/`, or a WebSocket, that has an
  `Origin` header must come from the server's own address and port. One that
  has a `Sec-Fetch-Site` header must say `same-origin` or `none`. Any other
  gets 403, and such a WebSocket waits for its token
  ([A token on the WebSocket](#a-token-on-the-websocket)). `sign-in` must have
  `Content-Type: application/json`.
- A request with a token is not checked for `Host`, `Origin`,
  `Sec-Fetch-Site` or its `Content-Type`: a page cannot send a token it does
  not have. So a program may use any name or address for the computer, and a
  web page on another site, such as an overlay in OBS or a dashboard of your
  own, may use the API when it holds a token. Its body is read as JSON all
  the same, whatever `Content-Type` it is sent with.

So a web page on another site can use the API with `fetch` and an
`Authorization` header. It can read every answer, a 401 too, and its
`Retry-After`. It cannot use the web remote's cookie.

The browser asks the server first (CORS), and is allowed `GET` and `POST`
with the headers `Authorization` and `Content-Type`, and no others.

A picture needs the token too, so such a page cannot show one with
`<img src>`. Fetch it with the header, and show it through
`URL.createObjectURL`. No page can show the web remote in a frame.

### Limits

| What | Limit |
|---|---|
| HTTP connections open at once | 64, and 16 from one address |
| WebSockets open at once | 32, and 8 from one address |
| WebSockets waiting for their token, besides those | 8, and 2 from one IPv4 address or IPv6 /64 network |
| Time to send a whole request, from when the connection opens and from each answer | 10 seconds |
| A request's body, and a WebSocket message or frame | 64 KiB |
| One part of a file ([Sending files](#sending-files)) | 1 MiB |
| Reads of `/api/v1/state` and its sections, and `resync`, together | 5 a second from one IPv4 address or IPv6 /64 network |
| Phones signed in with the PIN at once | 64; one more ends the sign-in nearest its end |
| Rows in one library page | 200 |
| JSON nested in JSON | 200 levels |

A request over 1.25 MiB is not read to its end or answered, and its connection
is closed when its time runs out.

A connection over the limit is closed. When all 64 HTTP connections are
taken, a client with fewer than the one with the most takes the place of that
client's oldest. A connection left idle for 10 seconds is closed too, so be
ready to open another.

A WebSocket over the limit is closed as it opens, with close code 1008. One
that would wait for its token, over the limit of those, is turned down
([Errors](#errors)). One that sends a message over 64 KiB is closed with 1009.

## Ids

| What | Its id |
|---|---|
| A song, a Freeform item, a Bible, a web page, a service, a service's item, a folder | 32 lower-case hex digits. The same on every computer the library is synced to. It lasts as long as the record does: a song deleted and imported again has a new id. |
| A media file (`filename`) | The name the library stores it under. It never changes, even when the file is renamed or moved to another folder in the app, and it is the same on every computer. |
| A stack | A string, in the `stacks` section. The stack a library starts with is `main`. |
| An output | A string, in the `outputs` section, and with those that are off in `destinations`. |
| A destination | A string, in the `destinations` section. It is this computer's own, as the destination is. |
| A live source | A string, in the `live-sources` list. |

Take ids from the state and the library lists. Do not make them up, or read
anything into them.

An argument names a thing by its own noun: `song`, `service`, `item`,
`stack`. The state and the commands' answers use the same words. In a list, a
row's own id is `id`. An item's id names it only while its service is open.

## Stacks, tabs and sides

### `stack`

The state shows one stack at a time: the sections `program`, `preview` and
the four that go with them are of one stack. The items marked `live` and
`cued` in `rundown` are those of that stack too. Which stack it is depends on
how you ask:

| | Without `stack` | With `stack` |
|---|---|---|
| WebSocket | The connection's own tab. | There is no `stack` to send for the state: `tab.select` changes the tab. |
| `GET /api/v1/state` | The console's tab: the stack the operator is looking at. | That stack. |

For commands:

- `slide.*`, `playback.*`, `webPage.back`, `webPage.reload`,
  `rundown.next` and `rundown.previous` work the connection's tab on a
  WebSocket, and the console's tab over HTTP. With `stack`, they work that
  stack, and no tab moves.
- The commands that play something (`song.play`, `video.play` and so on) send
  it to `stack`. Without it, it goes where the console would send it: to the
  stack the operator chose in Send to, or else to the stack that kind of
  content plays on.
- `rundown.play` sends the item to `stack`. Without it, it goes to the stack
  chosen for the item, or else to the stack its type plays on.
- `section.play` sends each item of the section where `rundown.play` would,
  and no tab moves.
- `stack.*` must name its stack.

The operator can change the tab at any time. A program that must always work
the same stack should name it.

### A connection's tab

A WebSocket starts on the console's tab, or on the stack in `?tab=` when it
was opened with one. From then on its tab is its own: moving it moves nobody
else's, and the console's does not move it.

The tab moves when the connection sends `tab.select`, and when something it
plays lands on another stack. While nothing is live or cued on the tab's
stack, the state shows the frontmost stack that holds something. The next
command then works that stack, and the tab moves to it. `program.stack` always
says which stack is shown.

Over HTTP there is no tab to keep. `tab.select` is refused.

### `side`

A stack has two sides: `program`, what is live, and `preview`, what is cued.
Commands that take `side` work `program` without it. `preview` is refused on
a stack without a Preview.

What a play sends is cued on a stack with a Preview, and live on one without.
`stack.take` then puts it live. With `"live": true`, a play goes live at once,
past the Preview, and what was cued there stays. Read `hasPreview` in the
`stacks` section.

## HTTP routes

Every answer is JSON, except a picture. Every route but `hello` and `sign-in`
needs a token, or the web remote's sign-in for the routes it uses
([Network and access](#network-and-access)).

| Route | What it answers |
|---|---|
| `GET /api/v1/hello` | The version, the web remote's sign-in, and your token's scopes. |
| `POST /api/v1/sign-in` | The web remote's: takes the PIN and sets the cookie. See [The web remote's PIN](#the-web-remotes-pin). |
| `GET /api/v1/schema` | Every command, every section and every event, as data. |
| `GET /api/v1/state` | The whole state. |
| `GET /api/v1/state/<section>` | One section of it. |
| `POST /api/v1/commands/<name>` | Runs a command. |
| `POST /api/v1/uploads/<upload>` | Takes a part of a file. See [Sending files](#sending-files). |
| `GET /api/v1/library/<kind>` | A page of a library list. See [The library](#the-library). |
| `GET /api/v1/thumbs/...` | A picture. See [Pictures](#pictures). |
| `GET /api/v1/ws` | The WebSocket. See [The WebSocket](#the-websocket). |

### `GET /api/v1/hello`

```json
{"version": 1, "webRemote": true, "needsPin": true, "signedIn": false}
```

`hello` needs no token and no sign-in. Without a token it is held to the
checks of [Who is answered](#who-is-answered), as any request without one
is: one with another `Host`, or from another site's page, gets 403.
`webRemote` says whether the web remote is on. `needsPin` says that a phone
needs the PIN, and `signedIn` that this request may do what the web remote
may: it carried a good cookie, or no PIN is set. What it says with the web
remote off is in [The switches](#the-switches).

With a good token, `signedIn` is true and the answer also has `scopes`, the
token's scopes ([Scopes](#scopes)). With a wrong one, it is 401.

### `GET /api/v1/schema`

The commands with their arguments, the sections with their fields, and the
events with the fields of their data, with the types and descriptions that
[Commands](#commands), [Sections](#sections) and [Events](#events) below have.

```
{"version": 1,
 "commands": [{"name", "description", "scope", "args": [{"name", "type", "required", "description", "values", "fields"}]}],
 "sections": [{"name", "description", "fields": [{"name", "type", "nullable", "description", "fields"}]}],
 "events": [{"name", "description", "fields": [{"name", "type", "nullable", "description"}]}]}
```

An argument has `values` only when it must be one of a few strings, and
`fields` only when it is a list of objects: what each may hold, written as
arguments are. A field has `fields` only when its value is made of fields.

### `GET /api/v1/state`

```
{"sections": {"show": {...}, "stacks": {...}, ...}}
```

`GET /api/v1/state/<section>` answers the section itself, without its name
around it:

```bash
curl -H "Authorization: Bearer $TOKEN" http://192.168.1.20:1844/api/v1/state/show
```

```json
{"blank": false, "frozen": false, "takeFadeMs": 500}
```

`?stack=<id>` picks the stack, even one with nothing on it. An id that no
stack has gets 404.

Reads are limited ([Limits](#limits)).

### `POST /api/v1/commands/<name>`

The body is an object with the command's arguments. It may be left out when
there are none.

```bash
curl -H "Authorization: Bearer $TOKEN" \
  -d '{"stack": "main", "on": true}' \
  http://192.168.1.20:1844/api/v1/commands/stack.blank
```

A command that ran is answered `{"ok": true}`. One that answers a question
has its answer in `data`; see [What commands answer](#what-commands-answer).
One that did not run is answered with the error's status and

```json
{"ok": false, "code": "refused", "error": "Nothing is live on that stack."}
```

## Errors

Every error has a `code` for your program, and an `error` in words for a
person. The words can change, and may be in the language the app runs in.
Test the `code`.

| `code` | Status | Meaning |
|---|---|---|
| `invalid_args` | 400 | An argument is missing, unknown, of the wrong type or not one of those allowed; the body is not a JSON object; or `sign-in` was not sent as JSON. |
| `unauthorized` | 401 | The token is wrong or revoked; there is no token and no sign-in; or the PIN was wrong. |
| `forbidden` | 403 | The token's scopes, or the web remote's list, do not allow it; the web remote is off; or a request without a token came from an address, `Host` or `Origin` the server does not answer, or from another site's page. |
| `unknown_command` | 404 | No command has that name. |
| `not_found` | 404 | What you named is not there: a song, item, stack, output or file that a command names, an upload that is over, or a section, library list or picture. |
| `refused` | 409 | The command is right, but cannot be done now. `error` says why: no service is open, nothing is live there. |
| `too_large` | 413 | The body is over 64 KiB, or a part of a file over 1 MiB. |
| `too_many` | 429 | You asked again too soon: wrong PINs, reads of the state, or `resync`. |
| `failed` | 500 | Something went wrong in the app. |
| `busy` | 503 | Too many pictures are waiting to be drawn, or the part of a file before this one is still being written. |

Over HTTP, an error's body is `{"error": "...", "code": "..."}`. A command
that did not run also has `"ok": false`. A 429 and a 503 say how many seconds
to wait before you ask again, in `retryAfterSec` and in the `Retry-After`
header.

On the WebSocket, the `ack` of a command that did not run has `error` and
`code`, and so has an `error` message. The statuses are HTTP's alone.

A command is checked in this order. Over HTTP, first who sent it (401 or 403),
then its body (413, or 400 when it is not a JSON object). Then, on the
WebSocket too: its name (`unknown_command`), whether this caller may run it
(`forbidden`), its arguments (`invalid_args`), and whether what it names is
there (`not_found`).

A path that has no route, or a route asked with the wrong method, gets a bare
404 with no JSON. So does a WebSocket opened at any path but `/api/v1/ws`. A
WebSocket that is turned down, because of a wrong token on its upgrade, or
because too many wait for their tokens, gets a bare 403.

## The WebSocket

Connect to `ws://<address>:<port>/api/v1/ws`, with your token
([A token on the WebSocket](#a-token-on-the-websocket)). Add
`?tab=<stack>` to start on a stack of your choice; one that does not exist is
ignored. Every message, both ways, is a text message that holds one JSON
object with a `type`. Binary messages are not read.

### What the server sends

`hello`, first, and again when an `auth` gives the connection its token:

```json
{"type": "hello", "version": 1, "boot": "9c41f2ab77d0e615", "tickSec": 10.0}
```

| Field | Meaning |
|---|---|
| `version` | The API's version. |
| `boot` | Names this run of the server: another after a restart. See [Pictures](#pictures). |
| `tickSec` | How often a `tick` is sent, in seconds. |
| `scopes` | The scopes of this connection's token ([Scopes](#scopes)). Only on a connection that has one. |

`snapshot`, next, and after each `resync`: every section (for the web remote,
those it is sent).

```
{"type": "snapshot", "sections": {"show": {...}, "stacks": {...}, ...}}
```

`patch`, whenever something changes that this connection can see: the
sections that changed, each whole. Put each in place of the one you had.

```
{"type": "patch", "sections": {"program": {...}}}
```

Changes are gathered for up to 50 ms, so one patch can hold several.

`ack`, once for each `cmd`, `subscribe` and `meters`:

```json
{"type": "ack", "id": "7", "ok": true}
```

It has the `id` of the message it answers. It has `data` when the command
answers a question, and `error` and `code` when `ok` is false. The patch that
shows what a command changed can come before its `ack` or after it.

`event`, when something happens that the connection subscribed to
([Events](#events)):

```json
{"type": "event", "name": "item.live", "data": {"stack": "main", "content": "song", "title": "Amazing Grace", "item": "3f2a6c1e8b0d4f5a9c7e2b4d6f8a0c1e"}}
```

`meters`, up to 15 times a second while the connection has them on: how loud
each strip of the Audio Mixer is ([Sound meters](#sound-meters)).

`tick`, every `tickSec` seconds:

```json
{"type": "tick"}
```

`error`, when what you sent was not a message the server knows, a `resync`
too soon after others, or an `auth` on a connection that has a token. `code`
is one of those in [Errors](#errors):

```json
{"type": "error", "code": "invalid_args", "error": "malformed message"}
```

### What a client sends

`cmd` runs a command:

```json
{"type": "cmd", "id": "7", "name": "slide.next", "args": {"stack": "main"}}
```

`id` is a string of your choice, to know the `ack` by. A number is not read:
the `ack` then has an empty `id`. `args` may be left out when there are none.

`subscribe` says which events to send the connection, by name
([Events](#events)):

```json
{"type": "subscribe", "id": "8", "events": ["item.live", "slide.changed"]}
```

`events` is all the connection hears from then on, in place of what it named
before; `[]` stops them all. Every token may hear every event; a connection
without one is refused with `forbidden`. It is refused with `invalid_args`
when `events` is missing or not a list of strings ("events must be a list of
event names"), or names an event there is not (`No event is named
"item.lived".`). A refused `subscribe` changes nothing.

`meters` turns the Audio Mixer's meters on or off for the connection
([Sound meters](#sound-meters)):

```json
{"type": "meters", "id": "9", "on": true}
```

`resync` asks for a `snapshot`. It counts as a read of the state
([Limits](#limits)):

```json
{"type": "resync"}
```

`auth` gives the connection its token: see
[A token on the WebSocket](#a-token-on-the-websocket).

### Staying connected

With each `tick`, the server pings the connection. One that leaves two pings
in a row unanswered is closed. WebSocket libraries and browsers answer pings
by themselves.

When you have heard nothing for two and a half ticks, the connection is gone,
even if your library still says it is open. Connect again, with your token
and with `?tab=` to keep your tab, and start from the new `snapshot`.
Commands that had no `ack` may or may not have run. A new connection hears no
events until it subscribes again, and is not sent those it missed. Its meters
are off.

### Sound meters

A program that shows the Audio Mixer turns the meters on with `meters` while
they are in view, and off after. Any token may. The server then sends:

```json
{
  "type": "meters",
  "stacks": {
    "main": {
      "levelDb": [-18.2, -17.6],
      "peakHoldDb": [-9.1, -8.8],
      "preview": null
    }
  },
  "outputs": {
    "b3d1c7e2": {"levelDb": [-18.2, -17.6], "peakHoldDb": [-9.1, -8.8]}
  }
}
```

The strips are those of [`mixer`](#mixer), by the same ids. A stack with a
Preview has a second meter in `preview`, for what is cued.

| Field | Meaning |
|---|---|
| `levelDb` | How loud it is now, left then right, in dBFS. It rises to a peak at once and falls back at 23.5 dB a second. |
| `peakHoldDb` | Its highest peak, held for 20 seconds. |

-96 is silence, and a meter can go over 0. It reads after the strip's
level and before its mute, so a muted strip still shows what it would send.

Each message has every strip. None comes while no meter moves, so what was
sent last still holds, and turning the meters on always brings one. A strip
that comes or goes may do so here a moment before or after it does in `mixer`.

`on` that is missing, or not true or false, is refused with `invalid_args`,
and a connection without a token with `forbidden`. A version of SeventhSlide
from before the meters sends no `ack`: it answers with an `error` message.

## Commands

Read [Stacks, tabs and sides](#stacks-tabs-and-sides) first. It says what
`stack` and `side` mean, and what happens without them.

An argument sent as `null` counts as not sent. An argument the command does
not have is an error, so a typing mistake does not go unseen. Positions
(`line`, `index`) count from 0.

The types are `int` (a whole number from -2^31 to 2^31-1, with no fraction
or exponent: `5`, not `5.0`), `number`, `bool`, `string`, `string[]` (a list
of strings) and `object[]` (a list of objects). What an object may hold is
listed under it, by its path: `authors[].name`.

### Good to know

**Slides.** At either end, and where nothing is live, `slide.next` and
`slide.previous` still succeed. `slide.goTo` is refused for a line that is
not there. `slide.goTo` with `step` goes to that build of the line, at once,
as a click on the console's build marks does. It is refused for a build the
line does not have. A picture has no builds, but takes a `step` of 0, as the
state gives it.

**Next and previous item.** `rundown.next` and `rundown.previous` play the
item as `rundown.play` would, so on a stack with a Preview, without `live`,
it is cued, and until `stack.take` puts it live, sending the same again cues
the same item. Both are refused when no service is open, too. Start a service
with `rundown.play`. Neither moves between slides: that is `slide.next`.

**Blank and freeze.** An output's blank covers all of that output. A stack's
blank covers that stack on every output. Freeze works the same way, and holds
the picture. Blank wins over freeze, and media plays on under a blank. Send
`on` to say which you want; asking for what it already is succeeds.
`show.blank` and `show.freeze` work every output that is on, except those set
not to follow them. A stack with nothing live on it can be unblanked and
unfrozen, but not blanked or frozen. What `stack.blank` blanks with
`"side": "preview"` is still blank when it is taken live.

**Takes.** `stack.take` puts what is cued live, at the line it was cued at.
What was live goes back to the Preview, at the line it had reached. With
nothing cued, the stack is emptied and what was live waits in the Preview. It
is refused for a stack without a Preview, and for one with nothing on either
side. `durationMs`, `direction` and `easing` need a `transition`. A stack that
had nothing live, or that is left with nothing, cuts whatever `transition`
says.

**Video and sound.** `playback.*` works both, live or cued. Sound that is
cued is heard only on the console's Listen. With "Autoplay videos when sent
live" off in Settings, a video that goes live waits at its start for
`playback.play`. One that an action plays waits on its own stack, so name
that `stack`. A video already playing in the Preview plays on when it is taken.

**Sound levels.** The console's Audio Mixer has a strip for each stack and
for each output that is on, and `mixer` has them all. `stack.setGain` and
`output.setGain` set the level, which only takes sound away. A stack's sound
goes through the stack's strip, and then through the strip of each output
that carries it. Muting keeps the level. The strips stay as they are left,
with the library on this computer, from one service to the next.

`stack.listen` and `output.listen` choose what is heard on Listen, the sound
device the operator hears the show on. It hears a strip after its level and
its mute. With no sound device there, nothing is heard, and the command still
succeeds. A stack with a Preview has a second strip for what is cued, named
with `"side": "preview"`. It is heard on Listen alone.

An output that is switched off has no strip, so the commands for one are
refused.

**Outputs and destinations.** `destinations` has every output, those switched
off too, and the destinations of each. The destinations are this computer's
own, and so is which outputs are on. A destination is made and set up on the
console; `destination.setOn` switches it on and off.

`state` says how a destination is doing:

| `state` | Meaning |
|---|---|
| `off` | It is switched off. |
| `closed` | Its window was closed on this computer. |
| `missing` | Its screen or device is not there, none is chosen, or what it needs (NDI, the Blackmagic driver) is not installed. |
| `held` | It is on, and sends once its output and Live are on. |
| `waiting` | An SRT stream waits for a receiver. |
| `connecting` | An SRT stream is reaching its receiver. |
| `sending` | It sends. |
| `retrying` | An SRT stream was lost, or found no receiver, and tries again by itself. |
| `failed` | An SRT stream cannot run, and does not try again. |
| `stopped` | It should send and does not. |

Read `problem` as well: a Blackmagic card that is `sending` can have one.

`show.setLive` is the console's Live button. The console asks the operator
before it turns Live off; a program is not asked. On, the destinations that
are on start again. It succeeds even where one of them cannot start, so read
their states.

`output.setOn` switches a whole output on or off, on this computer. Off, it
is left out of the other sections, and its destinations that are on are
`held`. Switching off the last output that is on is refused.

A destination that loses its screen or device to another is switched off.
`destination.setOn` is refused, with the reason, when the destination cannot
start, and the destination is then off. One that is on already stays as it
is, unless it is `closed`, `stopped` or `failed`: then it is started again. A
display that was off, and whose screen is not connected, is put on another
screen if it can open now, as on the console. A stream or a sound device can
be switched on and still not run, so read its state after.

A Blackmagic card or a virtual camera plugged in or out, or a sound device
that stops while it is plugged in, can take until the next change of the show
to be seen. Every token can read what `target` says, a stream's address among
them, but never a stream's passphrase.

**Numbers out of range.** A level, a time, a size, a `zoom` or a `capo`
outside the range its argument gives is brought to the nearest end, not
refused. So is a length: `show.setTakeFade` takes 100 to 10000 ms. A song's
`transpose` goes round instead: 12 is a whole octave, so it is 0, and 13 is 1.

**Playing a source, or a place in an item.** A camera, input or NDI source
that is not there now is taken: it shows when it comes back. A stream must be
one of those saved in the library. `rundown.play` and `imageFolder.play` start
at the beginning when `line` is past the end.

**An item on another stack.** `rundown.play` with a `stack` that is not the
item's own plays it there alone. Its actions do not run, its
`live` stays false in `rundown`, and `rundown.next` does not go on from it.

**Sections.** The items under a divider, up to the next one, are its section.
In `section.play`, each slide stays for the divider's `intervalSec`, and a
video or sound plays to its end. One set to loop, or to wait for Play, stays
for `intervalSec` instead. A section's videos start by themselves even with
"Autoplay videos when sent live" off in Settings. Several sections can play at
the same time, on different stacks. `items[].section.playing` in `rundown` says
which do. When a section with `playNext` ends, the next one that has anything
to play starts. If that one already plays, it plays on from where it is.

While a section plays, `autoAdvance` has its time for the stack its item is
on. It is off there while a video or sound plays to its end, and `loop` is
false even when the section starts again at its end. Setting that stack's
auto-advance, or clearing it or playing something else on it, stops the
section.

**Services.** `service.open` and `service.close` clear every stack.
`service.delete` cannot be undone. `service.setDate` also takes a time with a
zone (`2026-12-24T19:00:00Z`), and keeps it as the computer's local time; `""`
leaves the service with no date. `service.setTags` tidies the tags: spaces
around them go, a tag given twice in any case is kept once, and a service has
at most 24, of 40 bytes each.

**Songs.** `song.create`, `song.update` and `song.delete` change the library's
songs, and `song.get` reads one whole. In `song.update`, to clear a text send
`""`, and to clear a list `[]`; `null` leaves either as it is. A list is sent
whole: `authors` with one author in it leaves the song that one. What
`song.get` answers can be sent back to `song.update`. `song.delete` cannot be
undone.

A service holds its own copy of each song in it, made when the song was
added. `song.update` and `song.delete` change no service, and nothing that is
live. `rundown.updateSong` changes the copy an item of the open service
holds, and leaves the library's song. If the item is live or cued, it is
shown again at once, at the line number it was at, so a verse added above
that line moves the words. `rundown.getSong` reads all of the copy, but
`rundown.updateSong` takes only its title, its words and how it is played.

`lyrics` is one text. Each verse has a header before it, and the verses have
a blank line between them:

```
---[Verse:1]---
[G]Amazing grace, how [C]sweet the [G]sound
That saved a wretch like me

---[Chorus:1]---
My chains are gone, I've been set free
```

The kinds are `Verse`, `Chorus`, `Pre-Chorus`, `Bridge`, `Intro`, `Ending`
and `Other`, numbered from 1 to 99. A chord goes in square brackets before
the syllable it falls on. Lyrics with no headers are read as verses with a
blank line between them. A verse with a header has no blank line inside it,
or it is refused.

`verseOrder` names the verses in the order they play, by the first letter of
their kind and their number: `V1 C1 V2 C1`. A song has lyrics and an order,
and is refused with either empty. With headers, an order that names a verse
the lyrics do not have is refused, so send both when you take a verse out.
Any change is refused while the song's own two do not agree, as the song
editor refuses to save it. An order you read can also hold `T1`, a title
slide, and `TH1`, a change of theme. Keep them where they are, or the song
loses them.

`playSpelling` counts only while `transpose` is not 0; at 0 it is `auto`. An
author has each type of role once, and only a translation keeps its `lang`.
A song has at most 24 topics, of 40 bytes each, tidied as tags are.
`comments` are the operator's own notes, which any token can read here.

When someone has the song open in the song editor on the console, their Save
writes over what you changed.

**Web pages.** `webPage.create`, `webPage.update` and `webPage.delete` change
the library's web pages, and `webPage.get` reads one. An address with neither
`http://` nor `https://` is given `https://`. A file on the computer is
refused, as any program could then read it from the page's picture; the
operator can add one on the console. This computer loads the page, with the
sign-ins that its other web pages have. `width` and `height` are the size the
page is drawn at, whatever size it is shown at, 1920 by 1080 unless sent.
`webPage.delete` cannot be undone.

A page added to a service is a copy, and so is one that is live: changing or
deleting the library's page changes neither. The app makes a new page's
picture when the console next shows the folder it is in.

**The rundown.** The `rundown.*` commands work the open service, so open one
first. An `index` past the end adds at the end, but `rundown.move` is refused
for one that is not in the rundown.

**Actions.** An item's actions run in order when it goes live: with Preview
on, at the take. A divider's run as its section begins. Sections start after
the other actions. What an action plays does not run its own actions. If it is
already live it carries on, and a video or sound that is paused or has ended
plays, unless it waits for `playback.play`. An item cannot play an item or section on its
own stack, or clear that stack. A divider can play any other item and clear any
stack, but an action on the stack its first item takes is passed over.

### What commands answer

These commands have `data` in their answer.

`service.create` and `service.duplicate` answer the id of the service they
made:

```json
{"service": "c41f0a9d7e2b4c5f8a6d3e1b0f9c8a7d"}
```

`song.create` answers the id of the song it made:

```json
{"song": "5f0c1d7e9a3b4c62810f2d4e6a7b8c9d"}
```

`song.get` answers the song. `rundown.getSong` answers the same for an item's
copy, with the item's id as `item` in place of `song`:

```json
{
  "song": "5f0c1d7e9a3b4c62810f2d4e6a7b8c9d",
  "title": "Amazing Grace",
  "lyrics": "---[Verse:1]---\nAmazing grace, how sweet the sound\nThat saved a wretch like me",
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

A text the song does not have is null, but `title` and `lyrics` are always
strings.

`webPage.create` answers the id of the page it made, and `webPage.get` the
page:

```json
{
  "page": "c41d7e2f9a0b4c8d8e5f6a7b1c2d3e4f",
  "name": "Countdown",
  "url": "https://example.com/countdown",
  "width": 1920,
  "height": 1080,
  "zoom": 1.0
}
```

`upload.start` answers the id of the upload, and the most that one part may
hold:

```json
{"upload": "7d0f3b1c9e5a4f6288b1c0d2e3f4a596", "partBytes": 1048576}
```

Each `rundown.add...` answers the ids of the items it made, in order. A folder
of videos, sounds, Freeform items or web pages makes one for each it holds:

```json
{"items": ["9e8d7c6b5a4f4e3d2c1b0a9f8e7d6c5b"]}
```

`bible.resolve`, for a reference it found:

```json
{
  "found": true,
  "bible": "0f3a5c7e9b1d2f4a6c8e0b2d4f6a8c0e",
  "book": "John",
  "chapter": 3,
  "verseStart": 16,
  "verseEnd": 16,
  "reference": "John 3:16",
  "verses": [{"verse": 16, "text": "For God so loved the world..."}]
}
```

For one it did not find, the command still succeeds. `data` is
`{"found": false, "message": "..."}`, with the reason in words.

`bible.suggestBooks`, for a reference being typed, at most 12 books:

```json
{"books": [{"name": "1 Corinthians", "reference": "1 Corinthians 13:4"}]}
```

`reference` is what was typed, with the book in place of the part that stood
for it. `books` is empty when nothing fits, or when the one book that fits is
already typed in full.

## Command reference

<!-- commands: made by tools/api_docs.py -->

### `slide.next`

Go to the next slide, or the next build on it. At the end, nothing happens. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `stack` | string | no | The stack. Without it, the connection's tab, or the console's over HTTP. |
| `side` | `program` or `preview` | no | What is live (program, the default) or what is cued (preview). |

### `slide.previous`

Go back one slide or build. At the start, nothing happens. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `stack` | string | no | The stack. Without it, the connection's tab, or the console's over HTTP. |
| `side` | `program` or `preview` | no | What is live (program, the default) or what is cued (preview). |

### `slide.goTo`

Go to a line, or to a picture in a picture folder, or to a build on a line. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `line` | int | yes | The line, or the picture in a picture folder, counted from 0. |
| `step` | int | no | The build on the line, counted from 0, gone to at once. |
| `stack` | string | no | The stack. Without it, the connection's tab, or the console's over HTTP. |
| `side` | `program` or `preview` | no | What is live (program, the default) or what is cued (preview). |

### `playback.play`

Play the video or sound. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `stack` | string | no | The stack. Without it, the connection's tab, or the console's over HTTP. |
| `side` | `program` or `preview` | no | What is live (program, the default) or what is cued (preview). |

### `playback.pause`

Pause it. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `stack` | string | no | The stack. Without it, the connection's tab, or the console's over HTTP. |
| `side` | `program` or `preview` | no | What is live (program, the default) or what is cued (preview). |

### `playback.seek`

Move to a time in it. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `positionSec` | number | yes | The time to move to, in seconds. |
| `stack` | string | no | The stack. Without it, the connection's tab, or the console's over HTTP. |
| `side` | `program` or `preview` | no | What is live (program, the default) or what is cued (preview). |

### `playback.restart`

Play it from the start. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `stack` | string | no | The stack. Without it, the connection's tab, or the console's over HTTP. |
| `side` | `program` or `preview` | no | What is live (program, the default) or what is cued (preview). |

### `webPage.back`

Go back to the page before. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `stack` | string | no | The stack. Without it, the connection's tab, or the console's over HTTP. |

### `webPage.reload`

Load the live page again. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `stack` | string | no | The stack. Without it, the connection's tab, or the console's over HTTP. |

### `show.blank`

Blank every output that is not exempt. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `on` | bool | no | On or off. Without it, it changes to the other. |

### `show.freeze`

Freeze every output that is not exempt. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `on` | bool | no | On or off. Without it, it changes to the other. |

### `show.clearBlankFreeze`

Lift every blank and freeze, on outputs and stacks. Scope: `control`.

### `show.clear`

Clear every stack. Scope: `control`.

### `show.setTakeFade`

Set how long this computer's Fade takes. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `durationMs` | int | yes | The length, in milliseconds. |

### `show.setLive`

Turn the console's Live button on or off. Off, no destination sends but those that ignore it. Scope: `setup`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `on` | bool | yes | On or off. |

### `output.blank`

Blank one output. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `output` | string | yes | The output's id. |
| `on` | bool | no | On or off. Without it, it changes to the other. |

### `output.freeze`

Freeze one output. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `output` | string | yes | The output's id. |
| `on` | bool | no | On or off. Without it, it changes to the other. |

### `output.setGain`

Set the level of an output's sound. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `output` | string | yes | The output's id. |
| `gainDb` | number | yes | The level, in decibels: 0 is the most, and -96 is silence. |

### `output.mute`

Mute an output's sound. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `output` | string | yes | The output's id. |
| `on` | bool | no | On or off. Without it, it changes to the other. |

### `output.listen`

Hear an output's sound on this computer's Listen. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `output` | string | yes | The output's id. |
| `on` | bool | no | On or off. Without it, it changes to the other. |

### `output.setOn`

Switch an output on or off on this computer. One output is always on. Scope: `setup`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `output` | string | yes | The output's id. |
| `on` | bool | yes | On or off. |

### `destination.setOn`

Switch a destination on or off. On, it takes its screen or device from any other destination. Scope: `setup`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `destination` | string | yes | The destination's id. |
| `on` | bool | yes | On or off. |

### `stack.blank`

Blank one stack, or what is cued on it. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `stack` | string | yes | The stack's id. |
| `side` | `program` or `preview` | no | What is live (program, the default) or what is cued (preview). |
| `on` | bool | no | On or off. Without it, it changes to the other. |

### `stack.freeze`

Freeze one stack. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `stack` | string | yes | The stack's id. |
| `on` | bool | no | On or off. Without it, it changes to the other. |

### `stack.take`

Take what is cued live. What was live goes back to the Preview. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `stack` | string | yes | The stack's id. |
| `transition` | `cut` or `fade` or `fade_through_black` or `push` or `wipe` or `split` or `zoom` or `cover` or `reveal` | no | How it comes in. Without it, the theme's way. |
| `durationMs` | int | no | How long transition takes, in milliseconds: 500 without it, at most 60000. |
| `direction` | `right` or `left` or `up` or `down` | no | Where transition comes from: right without it. |
| `easing` | `ease_in_out` or `linear` | no | How transition moves: ease_in_out without it. |

### `stack.clear`

Clear what is live on a stack, or what is cued. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `stack` | string | yes | The stack's id. |
| `side` | `program` or `preview` or `either` | no | What is live (program, the default), what is cued (preview), or what is live and, with nothing live, what is cued (either). |

### `stack.setAutoAdvance`

Change a stack's auto-advance. What is left out stays as it is. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `stack` | string | yes | The stack's id. |
| `enabled` | bool | no | Whether it runs. |
| `intervalSec` | int | no | How long each slide stays, in seconds: 1 to 3600. |
| `loop` | bool | no | At the end, start again. |

### `stack.setGain`

Set the level of a stack's sound. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `stack` | string | yes | The stack's id. |
| `side` | `program` or `preview` | no | The sound of what is live (program, the default) or of what is cued (preview). |
| `gainDb` | number | yes | The level, in decibels: 0 is the most, and -96 is silence. |

### `stack.mute`

Mute a stack's sound. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `stack` | string | yes | The stack's id. |
| `side` | `program` or `preview` | no | The sound of what is live (program, the default) or of what is cued (preview). |
| `on` | bool | no | On or off. Without it, it changes to the other. |

### `stack.listen`

Hear a stack's sound on this computer's Listen. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `stack` | string | yes | The stack's id. |
| `side` | `program` or `preview` | no | The sound of what is live (program, the default) or of what is cued (preview). |
| `on` | bool | no | On or off. Without it, it changes to the other. |

### `tab.select`

Choose the stack this connection follows. WebSocket only. Scope: `read`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `stack` | string | yes | The stack's id. |

### `song.play`

Play a song. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `song` | string | yes | The song's id. |
| `stack` | string | no | The stack to send to. Without it, where the console would send it. |
| `live` | bool | no | Go live at once. Without it, on a stack with a Preview it is cued. |

### `bible.play`

Play a Bible passage. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `bible` | string | yes | The Bible's id. |
| `book` | string | yes | The book, as the Bible names it. |
| `chapter` | int | yes | The chapter. |
| `verseStart` | int | yes | The first verse. |
| `verseEnd` | int | yes | The last verse. |
| `stack` | string | no | The stack to send to. Without it, where the console would send it. |
| `live` | bool | no | Go live at once. Without it, on a stack with a Preview it is cued. |

### `freeform.play`

Play a Freeform item. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `freeform` | string | yes | The Freeform item's id. |
| `stack` | string | no | The stack to send to. Without it, where the console would send it. |
| `live` | bool | no | Go live at once. Without it, on a stack with a Preview it is cued. |

### `image.play`

Show an image. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `filename` | string | yes | The file's name in the library. |
| `stack` | string | no | The stack to send to. Without it, where the console would send it. |
| `live` | bool | no | Go live at once. Without it, on a stack with a Preview it is cued. |

### `imageFolder.play`

Show a folder of images. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `folder` | string | yes | The folder's id. |
| `line` | int | no | The picture to start at, counted from 0. |
| `stack` | string | no | The stack to send to. Without it, where the console would send it. |
| `live` | bool | no | Go live at once. Without it, on a stack with a Preview it is cued. |

### `video.play`

Play a video. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `filename` | string | yes | The file's name in the library. |
| `loop` | bool | no | Start again at the end. Off without it. |
| `stack` | string | no | The stack to send to. Without it, where the console would send it. |
| `live` | bool | no | Go live at once. Without it, on a stack with a Preview it is cued. |

### `audio.play`

Play a sound. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `filename` | string | yes | The file's name in the library. |
| `loop` | bool | no | Start again at the end. Off without it. |
| `stack` | string | no | The stack to send to. Without it, where the console would send it. |
| `live` | bool | no | Go live at once. Without it, on a stack with a Preview it is cued. |

### `webPage.play`

Show a web page. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `page` | string | yes | The web page's id. |
| `stack` | string | no | The stack to send to. Without it, where the console would send it. |
| `live` | bool | no | Go live at once. Without it, on a stack with a Preview it is cued. |

### `liveSource.play`

Show a live source. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `source` | string | yes | The source's id, as the library lists it. |
| `stack` | string | no | The stack to send to. Without it, where the console would send it. |
| `live` | bool | no | Go live at once. Without it, on a stack with a Preview it is cued. |

### `bible.resolve`

Read a typed reference and return its passage. Scope: `read`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `bible` | string | yes | The Bible's id. |
| `reference` | string | yes | The reference, as typed. |

### `bible.suggestBooks`

Return the books a reference being typed could mean. Scope: `read`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `bible` | string | yes | The Bible's id. |
| `reference` | string | yes | The reference, as typed so far. |

### `song.get`

Return a song, words and all. Scope: `read`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `song` | string | yes | The song's id. |

### `song.create`

Add a song to the library. Scope: `library`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `title` | string | yes | Its title. |
| `lyrics` | string | yes | Its words, with a header before each verse, or a blank line between them. |
| `verseOrder` | string | yes | The verses in the order they play: V1 C1 V2 C1. |
| `authors` | object[] | no | Who is credited, all of them. |
| `authors[].name` | string | yes | Their name. |
| `authors[].roles` | object[] | no | What for. |
| `authors[].roles[].type` | `words` or `music` or `translation` or `arrangement` or `other` | yes | The credit. |
| `authors[].roles[].lang` | string | no | A translation's language. |
| `songbooks` | object[] | no | The songbooks it is in, all of them. |
| `songbooks[].name` | string | no | The book. |
| `songbooks[].entry` | string | no | Its number in the book, as printed. |
| `songbooks[].tune` | string | no | The tune the book sets it to. |
| `copyright` | string | no | Its copyright line. |
| `ccliSongNumber` | string | no | Its CCLI song number. |
| `showCopyright` | bool | no | Whether its copyright shows on its slides. |
| `key` | string | no | The key its chords are written in. |
| `transpose` | int | no | How many semitones up its chords are played from how they are written; down when negative. |
| `capo` | int | no | The fret of the capo, 0 to 11; 0 for none. |
| `playSpelling` | `auto` or `sharps` or `flats` | no | How the key it is played in is named, when it is transposed to one with two names. |
| `meter` | string | no | Its hymn meter. |
| `topics` | string[] | no | Words that group songs, all of them. |
| `comments` | string | no | Notes on it, never shown on an output. |

### `song.update`

Change a song of the library. What is left out stays as it is. Scope: `library`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `song` | string | yes | The song's id. |
| `title` | string | no | Its title. |
| `lyrics` | string | no | Its words, with a header before each verse, or a blank line between them. |
| `verseOrder` | string | no | The verses in the order they play: V1 C1 V2 C1. |
| `authors` | object[] | no | Who is credited, all of them. |
| `authors[].name` | string | yes | Their name. |
| `authors[].roles` | object[] | no | What for. |
| `authors[].roles[].type` | `words` or `music` or `translation` or `arrangement` or `other` | yes | The credit. |
| `authors[].roles[].lang` | string | no | A translation's language. |
| `songbooks` | object[] | no | The songbooks it is in, all of them. |
| `songbooks[].name` | string | no | The book. |
| `songbooks[].entry` | string | no | Its number in the book, as printed. |
| `songbooks[].tune` | string | no | The tune the book sets it to. |
| `copyright` | string | no | Its copyright line. |
| `ccliSongNumber` | string | no | Its CCLI song number. |
| `showCopyright` | bool | no | Whether its copyright shows on its slides. |
| `key` | string | no | The key its chords are written in. |
| `transpose` | int | no | How many semitones up its chords are played from how they are written; down when negative. |
| `capo` | int | no | The fret of the capo, 0 to 11; 0 for none. |
| `playSpelling` | `auto` or `sharps` or `flats` | no | How the key it is played in is named, when it is transposed to one with two names. |
| `meter` | string | no | Its hymn meter. |
| `topics` | string[] | no | Words that group songs, all of them. |
| `comments` | string | no | Notes on it, never shown on an output. |

### `song.delete`

Delete a song from the library. Scope: `library`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `song` | string | yes | The song's id. |

### `webPage.get`

Return a web page's details. Scope: `read`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `page` | string | yes | The web page's id. |

### `webPage.create`

Add a web page to the library. Scope: `library`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `url` | string | yes | Its address, http or https. |
| `name` | string | no | Its name. Empty for its site's. |
| `width` | int | no | How wide it is drawn, in pixels, 160 to 7680. |
| `height` | int | no | How high it is drawn, in pixels, 160 to 7680. |
| `zoom` | number | no | How large what is on it is drawn, 0.25 to 5; 1 is as it is. |
| `folder` | string | no | The folder's id. Without it, the top level. |

### `webPage.update`

Change a web page of the library. What is left out stays as it is. Scope: `library`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `page` | string | yes | The web page's id. |
| `url` | string | no | Its address, http or https. |
| `name` | string | no | Its name. Empty for its site's. |
| `width` | int | no | How wide it is drawn, in pixels, 160 to 7680. |
| `height` | int | no | How high it is drawn, in pixels, 160 to 7680. |
| `zoom` | number | no | How large what is on it is drawn, 0.25 to 5; 1 is as it is. |

### `webPage.delete`

Delete a web page from the library. Scope: `library`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `page` | string | yes | The web page's id. |

### `upload.start`

Start sending a picture, video or sound to the library. Scope: `library`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `kind` | `images` or `videos` or `audio` | yes | The library list it is for. |
| `name` | string | yes | The file's name, with its extension. The library shows it without that, as the title. |
| `bytes` | number | yes | The file's size, in bytes: a whole number. |
| `folder` | string | no | The folder's id. Without it, the top level. |

### `upload.cancel`

Stop sending a file, and drop what was sent of it. Scope: `library`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `upload` | string | yes | The upload's id. |

### `service.open`

Open a service. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `service` | string | yes | The service's id. |

### `service.close`

Close the open service. Scope: `control`.

### `service.create`

Make an empty service, dated now. It does not open. Scope: `rundown`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `name` | string | yes | Its name. |

### `service.duplicate`

Copy a service with all its items. The copy is dated now, and does not open. Scope: `rundown`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `service` | string | yes | The service's id. |
| `name` | string | yes | The copy's name. |

### `service.rename`

Rename a service. Scope: `rundown`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `service` | string | yes | The service's id. |
| `name` | string | yes | Its new name. |

### `service.setDate`

Set when a service is held. Scope: `rundown`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `service` | string | yes | The service's id. |
| `serviceAt` | string | yes | When it is held, as 2026-12-24T19:00:00, in this computer's time. Empty for no date. |

### `service.setTags`

Set a service's tags. Scope: `rundown`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `service` | string | yes | The service's id. |
| `tags` | string[] | yes | Every tag it is to have; empty for none. |

### `service.delete`

Delete a service. Scope: `rundown`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `service` | string | yes | The service's id. |

### `section.play`

Play the items under a divider, one after another. They go live at once, past a stack's Preview. A section that plays already plays on. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `item` | string | yes | The divider's id, in the open service. |

### `section.stop`

Stop playing the items under a divider. What is live stays. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `item` | string | yes | The divider's id, in the open service. |

### `rundown.play`

Play an item. A divider is refused. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `item` | string | yes | The item's id, in the open service. |
| `line` | int | no | The line to start at, counted from 0. |
| `stack` | string | no | The stack to send to. Without it, where the console would send it. |
| `live` | bool | no | Go live at once. Without it, on a stack with a Preview it is cued. |

### `rundown.next`

Play the item after the one live on a stack: the next one in the rundown that plays there, past dividers. Refused when there is none, or when nothing of the service is live there. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `stack` | string | no | The stack. Without it, the connection's tab, or the console's over HTTP. |
| `live` | bool | no | Go live at once. Without it, on a stack with a Preview it is cued. |

### `rundown.previous`

Play the item before the one live on a stack: the one before it in the rundown that plays there, past dividers. Refused when there is none, or when nothing of the service is live there. Scope: `control`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `stack` | string | no | The stack. Without it, the connection's tab, or the console's over HTTP. |
| `live` | bool | no | Go live at once. Without it, on a stack with a Preview it is cued. |

### `rundown.addSong`

Add a song. Scope: `rundown`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `song` | string | yes | The song's id. |
| `index` | int | no | Its place, counted from 0. Without it, the end. |

### `rundown.addBible`

Add a Bible passage. Scope: `rundown`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `bible` | string | yes | The Bible's id. |
| `book` | string | yes | The book, as the Bible names it. |
| `chapter` | int | yes | The chapter. |
| `verseStart` | int | yes | The first verse. |
| `verseEnd` | int | yes | The last verse. |
| `index` | int | no | Its place, counted from 0. Without it, the end. |

### `rundown.addFreeform`

Add a Freeform item. Scope: `rundown`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `freeform` | string | yes | The Freeform item's id. |
| `index` | int | no | Its place, counted from 0. Without it, the end. |

### `rundown.addFreeformFolder`

Add a Freeform folder. Scope: `rundown`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `folder` | string | yes | The folder's id. |
| `index` | int | no | Its place, counted from 0. Without it, the end. |

### `rundown.addImage`

Add an image. Scope: `rundown`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `filename` | string | yes | The file's name in the library. |
| `index` | int | no | Its place, counted from 0. Without it, the end. |

### `rundown.addImageFolder`

Add an image folder. Scope: `rundown`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `folder` | string | yes | The folder's id. |
| `index` | int | no | Its place, counted from 0. Without it, the end. |

### `rundown.addVideo`

Add a video. Scope: `rundown`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `filename` | string | yes | The file's name in the library. |
| `index` | int | no | Its place, counted from 0. Without it, the end. |

### `rundown.addVideoFolder`

Add a video folder. Scope: `rundown`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `folder` | string | yes | The folder's id. |
| `index` | int | no | Its place, counted from 0. Without it, the end. |

### `rundown.addAudio`

Add a sound. Scope: `rundown`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `filename` | string | yes | The file's name in the library. |
| `index` | int | no | Its place, counted from 0. Without it, the end. |

### `rundown.addAudioFolder`

Add an audio folder. Scope: `rundown`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `folder` | string | yes | The folder's id. |
| `index` | int | no | Its place, counted from 0. Without it, the end. |

### `rundown.addWebPage`

Add a web page. Scope: `rundown`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `page` | string | yes | The web page's id. |
| `index` | int | no | Its place, counted from 0. Without it, the end. |

### `rundown.addWebPageFolder`

Add a folder of web pages. Scope: `rundown`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `folder` | string | yes | The folder's id. |
| `index` | int | no | Its place, counted from 0. Without it, the end. |

### `rundown.addLiveSource`

Add a live source. Scope: `rundown`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `source` | string | yes | The source's id, as the library lists it. |
| `index` | int | no | Its place, counted from 0. Without it, the end. |

### `rundown.addDivider`

Add a divider. Scope: `rundown`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `title` | string | no | What the divider says. |
| `intervalSec` | int | no | How long each slide of its section stays when the section is played, in seconds: 1 to 3600. |
| `loop` | bool | no | Its section starts again after its last item. |
| `playNext` | bool | no | After its section's last item, the next section plays. Ignored while `loop` is on. |
| `index` | int | no | Its place, counted from 0. Without it, the end. |

### `rundown.setDivider`

Change a divider. What is left out stays as it is. Scope: `rundown`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `item` | string | yes | The divider's id, in the open service. |
| `title` | string | no | What the divider says. |
| `intervalSec` | int | no | How long each slide of its section stays when the section is played, in seconds: 1 to 3600. |
| `loop` | bool | no | Its section starts again after its last item. |
| `playNext` | bool | no | After its section's last item, the next section plays. Ignored while `loop` is on. |

### `rundown.getSong`

Return a song item's own copy of its song. Scope: `read`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `item` | string | yes | The item's id, in the open service. |

### `rundown.updateSong`

Change a song item's own copy of its song. What is left out stays as it is. Scope: `rundown`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `item` | string | yes | The item's id, in the open service. |
| `title` | string | no | Its title. |
| `lyrics` | string | no | Its words, with a header before each verse, or a blank line between them. |
| `verseOrder` | string | no | The verses in the order they play: V1 C1 V2 C1. |
| `transpose` | int | no | How many semitones up its chords are played from how they are written; down when negative. |
| `capo` | int | no | The fret of the capo, 0 to 11; 0 for none. |
| `playSpelling` | `auto` or `sharps` or `flats` | no | How the key it is played in is named, when it is transposed to one with two names. |

### `rundown.remove`

Remove an item. Scope: `rundown`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `item` | string | yes | The item's id, in the open service. |

### `rundown.move`

Move an item to a place. Scope: `rundown`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `item` | string | yes | The item's id, in the open service. |
| `index` | int | yes | Its new place, counted from 0. |

### `rundown.reorder`

Put every item in this order. Scope: `rundown`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `items` | string[] | yes | Every item's id, in the new order. |

### `rundown.setStack`

Choose the stack an item plays on. Scope: `rundown`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `item` | string | yes | The item's id, in the open service. |
| `stack` | string | yes | The stack's id. Empty for the one its type plays on. |

### `rundown.setActions`

Set what else happens when an item is played. Scope: `rundown`.

| Argument | Type | Required | Meaning |
| --- | --- | --- | --- |
| `item` | string | yes | The item's id, in the open service. |
| `actions` | object[] | yes | Its actions, in order, at most 100. Each has either `play` or `clear`. |
| `actions[].play` | string | no | The id of the item to play. A divider plays its section. |
| `actions[].clear` | string | no | The id of the stack to clear. |
<!-- end of commands -->

## Sections

The state is in sections, so that a small change is a small message.

Where there is none of something, the value is `null`, never -1. A field
whose type ends in `or null` can be `null`, as can each entry of an
`(int or null)[]`.
A `map of` something is an object whose keys are ids: of outputs, or of stacks
in `autoAdvance` and in `mixer`'s `stacks`. In the tables, `list[].id` is the
`id` of each entry of `list`, and `stacks.<id>.loop` the `loop` of each entry
of `stacks`.

Stacks are listed from the back to the front: the last is drawn over the
others. Outputs that are switched off are left out everywhere but in
`destinations`.

For a captioning tool, `program.slideText` and `program.nextSlideText` have
the words as the primary output divides them. They stay while the output is
blank. To hide them then, look at `blank` in `outputs` and in `stacks`.

To know what each output shows, go by `slides`: outputs can divide the same
lines into different slides. In `program`, it has the slide each output is on.
In `programLines`, it has the slide of each line.

<!-- sections: made by tools/api_docs.py -->

### `show`

What is true of the whole show.

| Field | Type | Meaning |
| --- | --- | --- |
| `blank` | bool | Every output that is not exempt is blank. |
| `frozen` | bool | Every output that is not exempt is frozen. |
| `takeFadeMs` | int | How long this computer's Fade takes. |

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
| `outputs[].destinations[].type` | string | What it is: display (a full screen), window, audio (a sound device), ndi, srt, bmd (Blackmagic) or vcam (a virtual camera). |
| `outputs[].destinations[].target` | string or null | The screen, device, NDI name or SRT address it sends to; null for a window, and where none is chosen. |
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
| `items[].actions` | object[] | What else happens when it is played, in order. In each, one of `play` and `clear` is set and the other is null. One that cannot run is left out: its stack or item is gone, or is now on the item's own stack. |
| `items[].actions[].play` | string or null | The id of the item it plays. A divider plays its section. |
| `items[].actions[].clear` | string or null | The id of the stack it clears. |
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
| `pictureRevision` | int or null | Changes with a moving picture (a video, a live source), at most four times a second; null for anything else. |

### `programLines`

The lines of what is live.

| Field | Type | Meaning |
| --- | --- | --- |
| `stack` | string | The stack whose lines these are. |
| `build` | int | Changes whenever the slides do. |
| `lines` | object[] | The lines, in order. |
| `lines[].text` | string | The line's words; empty for an empty line. |
| `lines[].label` | string or null | Its label, as v1, c2 or 3:16. |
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

What is cued on the tab.

Fields: those of [`program`](#program).

### `previewLines`

The lines of what is cued.

Fields: those of [`programLines`](#programlines).

### `previewImages`

The picture folder that is cued.

Fields: those of [`programImages`](#programimages).
<!-- end of sections -->

## Events

Events tell a program what happens in the show as it happens: an item going
live, a slide changing, a video ending. They are sent on the WebSocket, to a
connection that asks for them by name with `subscribe`
([What a client sends](#what-a-client-sends)). There is no wildcard: the list
below, and the schema's `events`, name them all. The web remote is sent none.

**After the state.** An event comes after the patch that shows what it
tells. When it arrives, the sections you hold show the show where the event
left it, or later, and so does a read of the state over HTTP.

**One change at a time.** An event says where a change left the show,
compared with where it was before. The steps of one command, or of one sync,
are not told apart: `rundown.play` with `line` raises `item.live` alone, and
the line is in `program`.

**Order.** Within one change, events come in this order: `service.opened`,
`rundown.changed`, then each stack, in the order of the `stacks` section
(what is live on it: `item.live`, `stack.cleared` or `slide.changed`; then
its Preview: `item.cued` or `stack.cleared`; then `stack.blanked` and
`stack.frozen`), then each output that is on (`output.blanked`, then
`output.frozen`). `media.ended` comes on its own.

| On the console, or through the API | Events |
|---|---|
| Next or previous slide, or the next build of one | `slide.changed` |
| Next at the end of a deck, where nothing moves | none |
| Auto-advance | `slide.changed` |
| A section played (`section.play`, or a divider's play button) | `slide.changed` within an item, and `item.live` for each item it goes on to |
| Anything sent to a stack without a Preview or with `live`, or sent again | `item.live` |
| The same, sent to a stack with a Preview without `live` | `item.cued` |
| `rundown.play` | `item.live`, or `item.cued` when it goes to a Preview, with its `item`. Live, its actions add `item.live` for each item they play that was not live already, and `stack.cleared` for each stack they clear. |
| `rundown.next`, `rundown.previous` | As `rundown.play`. When it is cued, its actions run at the take. |
| `stack.take` | `item.live` for what was cued, and what its actions add, as for `rundown.play`; `item.cued` for what went back to the Preview; `stack.blanked` when the two sides' blanks differ |
| `stack.take` with nothing cued | `stack.cleared` of the program, then `item.cued` |
| `stack.clear` | `stack.cleared` of that side; of the program, also `stack.blanked` and `stack.frozen` if they were on |
| `show.clear` | `stack.cleared` for each side that held something, and the stacks' blanks and freezes lifted |
| A stack's Preview switched off in Settings while something is cued | `stack.cleared` of the preview |
| The next picture of a picture folder | `slide.changed`, its `line` the picture |
| A video or sound played to its end | `media.ended`, never while it loops |
| `show.blank`, `show.freeze` | `output.blanked` or `output.frozen` for each output that changed |
| `output.blank`, `output.freeze`, `stack.blank`, `stack.freeze` | that event |
| `show.clearBlankFreeze` | one for each output and stack that changed |
| `service.open`, `service.close`, the open service deleted | `service.opened`, then `stack.cleared` for each side that held something, and the stacks' blanks and freezes lifted |
| `service.open` of the service already open | no `service.opened`, but the stacks are cleared all the same |
| The open service's items added, removed, moved or edited, on the console or through the API | `rundown.changed`; a live item edited in place may add `slide.changed` |
| A sync that changed any service, on another computer | `rundown.changed` if the open service's items differ, or `service.opened` if it was deleted and brought back; what is live or cued stays as it was sent |
| The library closed, or another opened | `service.opened`, then the clears |

These raise none: the open service renamed (`rundown` shows its name); the
rundown read again and found the same (its media files replaced); themes,
outputs, fonts or settings changed under what is live, unless a line had to
move; a tab chosen; play, pause and seek; a web page's own navigation; a stack
or an output added, removed, or switched on or off. A Preview's own blank
(`stack.blank` with `"side": "preview"`) raises nothing until a take makes it
the stack's blank.

<!-- events: made by tools/api_docs.py -->

### `item.live`

Something new is live on a stack: sent there, taken from its Preview, or sent again.

| Field | Type | Meaning |
| --- | --- | --- |
| `stack` | string | The stack's id. |
| `content` | string | What it is: song, bible, freeform, image, video, audio, web or live. |
| `title` | string or null | Its title. |
| `item` | string or null | The item of the open service it came from; null for one played from the library. |

### `item.cued`

Something new is cued in a stack's Preview: sent there, or sent back there by a take.

Fields: those of [`item.live`](#itemlive).

### `slide.changed`

What is live on a stack went to another line, or another build of its slide.

| Field | Type | Meaning |
| --- | --- | --- |
| `stack` | string | The stack's id. |
| `line` | int | The line, or the picture in a picture folder, counted from 0. |
| `step` | int | The slide's build, counted from 0. |
| `label` | string or null | The line's label, as v1, c2 or 3:16. |

### `media.ended`

A video or sound live on a stack played to its end. Never while it loops.

Fields: those of [`item.live`](#itemlive).

### `stack.cleared`

A side of a stack that held something holds nothing.

| Field | Type | Meaning |
| --- | --- | --- |
| `stack` | string | The stack's id. |
| `side` | string | Which side: program (what was live) or preview (what was cued). |

### `stack.blanked`

A stack's blank went on or off.

| Field | Type | Meaning |
| --- | --- | --- |
| `stack` | string | The stack's id. |
| `blank` | bool | It is blank now. |

### `stack.frozen`

A stack's freeze went on or off.

| Field | Type | Meaning |
| --- | --- | --- |
| `stack` | string | The stack's id. |
| `frozen` | bool | It is frozen now. |

### `output.blanked`

An output's blank went on or off.

| Field | Type | Meaning |
| --- | --- | --- |
| `output` | string | The output's id. |
| `blank` | bool | It is blank now. |

### `output.frozen`

An output's freeze went on or off.

| Field | Type | Meaning |
| --- | --- | --- |
| `output` | string | The output's id. |
| `frozen` | bool | It is frozen now. |

### `service.opened`

Another service is open, or none.

| Field | Type | Meaning |
| --- | --- | --- |
| `service` | string or null | The service's id; null when none is open. |
| `name` | string or null | Its name; null when none is open. |

### `rundown.changed`

The open service's items changed: added, removed, moved or edited, here or on another computer.

| Field | Type | Meaning |
| --- | --- | --- |
| `service` | string | The open service's id. |
<!-- end of events -->

## The library

`GET /api/v1/library/<kind>` answers one page of a list:

```bash
curl -H "Authorization: Bearer $TOKEN" \
  'http://192.168.1.20:1844/api/v1/library/songs?q=grace&limit=2'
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

Every kind takes `offset` (0 without it) and `limit` (1 to 200, 50 without
it). `total` counts every row that matches, not only those on the page. A
number that cannot be read counts as not sent. In the query, `+` is a space,
as in a web form; write a plus sign as `%2B`.

`q` searches the whole list, not only the page. In a list with folders, it
searches the folder listed and not those inside it.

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

Every row also has a `type`: `item`, or `folder` for a folder, which has only
`id` and `name`. Folders come first. `folder` names the folder to list; without
it, the top level is listed. A folder or a Bible that is not in the library
has an empty list. A kind that is not in the table gets 404.

- **`songs`** is searched as the console searches: by title, authors,
  songbooks, topics, key and lyrics, with the best matches first.
  `matchedLine` is the line of the lyrics that matched, for a song found by
  its lyrics alone. `authors` and `matchedLine` can be null.
- **`bibles`** leaves out those switched off in Settings. A Bible's books
  have the names that it gives them; send them back as they are.
- **`live-sources`** lists the cameras, inputs and NDI sources found now, and
  the saved streams. `kind` is `ndi`, `device`, `decklink` or `stream`, and
  `kindLabel` is the same in words. `detail` says the size and rate, when they
  are known. `signal` is `ok`, `lost`, or null when it is not known. `live`
  says that it is on a stack. `url` is a stream's address, and null for the
  others. The passphrase, password or key in it is not sent: `url` and `id`
  have `•••` in its place, and the `id` still plays the stream. An SRT
  `streamid` is sent as it is. The app looks for sources only while somebody
  wants the list, for 5 seconds after each read. The first read can be short:
  read again within that time.
- **`services`** has the newest first, by `serviceAt`, and those with no date
  last. `serviceAt` is when the service is held, and can be null. It and
  `createdAt` are the computer's local time, as `2026-12-20T10:00:00`. `tag`
  keeps the services with that tag, in any case. `q` searches names and tags.
  `open` marks the open service.
- **`service-tags`** lists each tag in use, by name, with how many services have
  it.

`revision` is for the row's picture; see below.

## Sending files

A picture, a video or a sound goes to the library in parts, with a token that
has the `library` scope.

1. `upload.start` says what is coming: the library list it is for, its name
   and its size. A name or a size that the library does not take is refused
   here, before anything is sent.
2. `POST /api/v1/uploads/<upload>?offset=<n>` sends a part. The body is the
   bytes themselves, whatever the `Content-Type`, and `offset` is how many
   come before them in the file. Send one part at a time.
3. Each answer says how much of the file is `received`: send the next part
   from there. With the last part the file is in the library, and `filename`,
   null until then, is its id.

```bash
curl -H "Authorization: Bearer $TOKEN" \
  -d '{"kind": "images", "name": "beach.jpg", "bytes": 1500000}' \
  http://192.168.1.20:1844/api/v1/commands/upload.start

head -c 1048576 beach.jpg | curl -H "Authorization: Bearer $TOKEN" \
  --data-binary @- \
  'http://192.168.1.20:1844/api/v1/uploads/7d0f3b1c9e5a4f6288b1c0d2e3f4a596?offset=0'

tail -c +1048577 beach.jpg | curl -H "Authorization: Bearer $TOKEN" \
  --data-binary @- \
  'http://192.168.1.20:1844/api/v1/uploads/7d0f3b1c9e5a4f6288b1c0d2e3f4a596?offset=1048576'
```

```json
{"received": 1048576, "filename": null}
{"received": 1500000, "filename": "3f9a1c5be27d48f09b6a7c8d9e0f1a2b.jpg"}
```

When an answer does not come, send the same part again. A part that is not
the next one is not written, and its answer says where to go on from, or the
`filename` when the file is already in the library. An empty part asks for that
alone. A part must arrive within 10 seconds, so send smaller ones when the
network is slow.

`busy` means that the part before is still being written: send this one again
in a second. After any other error to a part, except one about the request
itself (`invalid_args`, `too_large`) or the token, the upload is over: start
another. `upload.cancel` ends one you give up. An upload is also over when no
part of it comes for 30 minutes, and when the library is closed on the
computer or becomes view only.

| `kind` | Extensions | Largest file |
|---|---|---|
| `images` | `.jpg`, `.jpeg`, `.png`, `.gif`, `.webp`, `.bmp` | 50 MiB |
| `videos` | `.mp4`, `.webm`, `.ogg`, `.mov`, `.avi`, `.mkv` | 8 GiB |
| `audio` | `.mp3`, `.wav`, `.m4a`, `.aac`, `.flac`, `.ogg`, `.oga`, `.opus`, `.aif`, `.aiff` | 2 GiB |

Convert anything else first, such as a phone's `.heic` pictures. A picture is
looked at when it is whole, and refused when it is not in one of these
formats. SVG pictures are only imported on the computer itself. A video or a
sound is not looked at: one that is broken goes into the library and does not
play.

## Pictures

| Route | Picture |
|---|---|
| `GET /api/v1/thumbs/output/<output>` | What an output shows, or a slide. PNG. |
| `GET /api/v1/thumbs/media/images/<filename>`, `.../media/videos/<filename>` | An image, or a frame of a video. JPEG. |
| `GET /api/v1/thumbs/freeform/<id>` | The first slide of a Freeform item. PNG. |
| `GET /api/v1/thumbs/web-page/<id>` | A web page as it last looked. JPEG. |
| `GET /api/v1/thumbs/live-source/<id>` | A live source, a moment ago. JPEG. |

A picture that does not exist gets 404. A web page or a live source has none
until the app has made one.

Percent-encode what goes into the path. A live source's `id` must be encoded
twice, because it can hold slashes: `stream:srt://cam:9000` is
`stream%253Asrt%253A%252F%252Fcam%253A9000`.

All take:

| Parameter | Meaning |
|---|---|
| `width` | 160, 320 or 640 pixels. Any other width goes up to the next of these, or down to 640. 320 without it. |
| `revision` | Any text that changes when the picture does. |

`thumbs/output` also takes:

| Parameter | Meaning |
|---|---|
| `slide` | The slide to draw, counted from 0. Without it, the picture is what the output shows now, every stack together. |
| `stack` | The stack the slide is of. Without it, or when there is no such stack, the console's tab. |
| `side` | `preview` for a slide of what is cued. Without `slide`, its current slide. |

### `revision`

The server keeps the pictures it made, and gives the same one again for the
same URL. So **a picture that may have changed must be asked for with a new
`revision`**. Without one, you can get an old picture. With one, the answer
may be cached for good (`Cache-Control: private, max-age=31536000,
immutable`).

| Picture | A good `revision` |
|---|---|
| A slide | `build` of `programLines`, or of `previewLines` |
| An output with a video or a live source on it | `pictureRevision` of `program` |
| Any output, once in a while | The time |
| A Freeform item, a web page, a live source | `revision` of its row |
| An image, a video | None, or the time if it may have been edited |

`build`, `pictureRevision` and the `revision` of a Freeform item or a live
source count from the start again when the app restarts. If you keep pictures
longer than that, put `boot` of the WebSocket's `hello` in front of them.

For example, the third slide of what is live on `main`, when
`programLines.build` is 41 and the output's id is `0c9d2e71`:

```
/api/v1/thumbs/output/0c9d2e71?stack=main&slide=2&width=640&revision=9c41f2ab77d0e615-41
```

Pictures of outputs and Freeform items are drawn in turn: 32 at once, then 40
a second. A request waits for its picture. When 512 are waiting, the next gets
503.

## Versions

The version is in the path, `/api/v1/`, and in both `hello`s.

In version 1, things are only added. A new release of the app can add
commands, optional arguments, fields, sections, events, kinds of message,
library lists and routes, scopes and error codes. What is in this document
keeps its name and its meaning. Renaming or removing anything, or changing
what it means, makes version 2.

So a client must:

- ignore fields, sections and kinds of message that it does not know (a
  connection is sent only the events it named);
- allow for a new value where a field names a kind of thing, such as
  `content`, an item's `type`, a destination's `state` or an error's `code`.
