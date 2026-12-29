<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/images/logo-dark.svg">
    <img src="docs/images/logo.svg" alt="SeventhSlide logo" width="140">
  </picture>
</p>

<h1 align="center">SeventhSlide</h1>

<p align="center">
  Free and open-source presentation software for churches, schools, events
  and other organizations.
</p>

SeventhSlide shows songs, Bible passages, slides, images, video and web pages
on any number of outputs at once.

![The SeventhSlide main window, with a service, the song library, the slides
of the current song and three outputs](docs/images/main-window.png)

## Features

- **Songs and Bibles:** Lyrics and Bible passages are laid out by themes. The
  KJV, BSB and ASV are included, and Bibles in Zefania, OpenSong and OSIS
  formats can be imported.
- **Cue control:** Cues split a slide into lines that you step through one at
  a time. Each screen chooses how much to show around the current line: the
  whole slide, a couple of lines at a time, or the current line with the next
  one.
- **Freeform slides:** A slide editor for everything else. A text box can
  scroll like a ticker, and can show a text file or an RSS feed. Items and
  whole services can be exported as files and imported into another library.
- **Media:** Images, video and audio, with an audio mixer. Webcams and
  capture cards can be shown from the Live tab. On Windows, with PowerPoint
  installed, a presentation's slides can be brought in as pictures, in an
  image folder of their own.
- **Outputs:** Each output can be shown on as many destinations as you like:
  full-screen displays, desktop windows, virtual cameras, NDI, Syphon (macOS),
  Blackmagic DeckLink, SRT and RTMP streams (YouTube, Facebook Live), and
  recordings (MP4, MKV), each in a new file. Each has its own size and frame
  rate, 30 pictures a second unless you pick or type another, 5 to 120; a
  DeckLink card has its video mode's. Its picture can be turned for a screen on
  its side or upside down.
  A destination can show just a part of its output: a square of a grid, for an
  LED wall or projectors blended into one picture, or a part you place.
- **Remote and API:** Run a presentation from a phone on the same network,
  or from other programs through the API ([docs/API.md](docs/API.md)).
- **Sync:** Keep libraries in sync across computers, either directly or
  through a server (`seventhslide --server`; see
  [docs/SERVER.md](docs/SERVER.md)).
- **Digital signage:** Make programs that play on a schedule, with nobody at
  them, and send them to the computers that show them
  (`seventhslide --signage`; see
  [docs/SIGNAGE_MACHINE.md](docs/SIGNAGE_MACHINE.md)). A signage machine on
  Linux updates itself.

## Download

Download the latest version from this repository's **Releases** page:

| File | For |
| --- | --- |
| `seventhslide-ubuntu-26.04-amd64.deb` | Ubuntu 26.04 |
| `seventhslide-ubuntu-24.04-amd64.deb` | Ubuntu 24.04, Linux Mint 22 |
| `seventhslide-fedora-<N>-x86_64.rpm` | Fedora N, for the newest Fedora release and the one before it |
| `SeventhSlide-macOS-arm64.dmg` | macOS 26 or later, Apple silicon |
| `SeventhSlide-Windows-x64-Setup.exe` | Windows 10 (1903) or later |

The `SHA2-256SUMS` file published with them lists each file's checksum. It is
signed with SeventhSlide's release key: `SHA2-256SUMS.sig` with
[minisign](https://jedisct1.github.io/minisign/), and `SHA2-256SUMS.asc` with
GPG. SeventhSlide checks that signature itself before it offers an update. To
check a download by hand, check the signature and then the file:

```bash
minisign -Vm SHA2-256SUMS -x SHA2-256SUMS.sig -P RWQ4F2pjJvOo7P1MEgAACP5ZRds8rhLhartqchkWl/VevRS2n1Cjmhir
sha256sum --check --ignore-missing SHA2-256SUMS
```

The release key's fingerprint (the SHA-256 of its 32 bytes) is
`38176a6326f3a8eccc46ccbc5ffc39e64c18391b44c67ba459cdded19347a203`. The GPG
key is `SeventhSlide releases <webmaster@seventhslide.org>`, with the
fingerprint `FD6D E1A8 17FD BD4A B5DC 7AAD 1C11 6DD2 33D7 44B1`.

To update, install the newer package over the old one, or let SeventhSlide do
it from **Settings › Updates & Tools**.

The packages are not code-signed for Windows or macOS:

- **macOS:** The first time you open the app, Control-click it, choose
  **Open**, then choose **Open** again.
- **Windows:** The installer is shown as coming from an unknown publisher.

### NDI and Blackmagic

SeventhSlide does not include the NDI runtime or the Blackmagic driver. To
use those outputs, install the software yourself:

- **NDI:** NDI Tools or the NDI SDK, from ndi.video.
- **Blackmagic:** Desktop Video 16.0 or later, from blackmagicdesign.com.

SeventhSlide detects NDI once it is installed, without a restart, and Desktop
Video the next time SeventhSlide starts.

## Building from source

You need CMake 3.24 or later, a C++20 compiler, Qt 6.8 or later, OpenSSL 3.0
or later, libmpv and FFmpeg. With those installed, run:

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
./build/bin/seventhslide
```

[docs/BUILDING.md](docs/BUILDING.md) lists the packages to install on each
system and explains how to run the tests and how releases are made.

## License

SeventhSlide is free software, licensed under the GNU General Public License,
version 3 or later ([LICENSE](LICENSE)), with an additional permission for
use with the NDI and Blackmagic DeckLink libraries. [NOTICE.md](NOTICE.md)
contains that permission and the licenses of the other software SeventhSlide
uses.

NDI® is a registered trademark of Vizrt NDI AB. Blackmagic Design, DeckLink
and Desktop Video are trademarks of Blackmagic Design Pty. Ltd.
