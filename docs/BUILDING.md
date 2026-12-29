# Building SeventhSlide

How to build SeventhSlide, run its tests and make a release. For how the code
is organized, see [CODING.md](CODING.md).

## Requirements

Package names are given as Fedora / Debian and Ubuntu. For macOS, see
[macOS](#macos).

| Dependency     | Version              | Notes                                      |
| -------------- | -------------------- | ------------------------------------------ |
| CMake          | 3.24 or later        |                                            |
| C++20 compiler | GCC 12+ or Clang 15+ |                                            |
| Qt             | 6.8 or later         | Development packages for the modules below |
| libmpv         |                      | `mpv-devel` / `libmpv-dev`                 |
| FFmpeg         | 5.1 or later         | Development files for the libraries below  |
| OpenSSL        | 3.0 or later         | `openssl-devel` / `libssl-dev`             |

Qt modules: Core, Gui, Qml, Quick, QuickControls2, QuickLayouts,
QuickDialogs2, Sql, Network, HttpServer, WebSockets, Svg, LinguistTools and
GuiPrivate (`qt6-qtbase-private-devel` / `qt6-base-private-dev`). Qt 6.8 is the
minimum because the web remote uses `QHttpHeaders`.

FFmpeg libraries: libavformat, libavcodec, libavutil, libswresample,
libswscale and libavdevice.

Optional:

- **PipeWire** 0.3.49+ (`pipewire-devel` / `libpipewire-0.3-dev`, Linux).
  Without it, virtual cameras have no sound.
- **Qt WebEngine** (with WebChannel and Positioning). Without it, web pages
  can be added to services but show nothing on the outputs.
- **Wayland** client and protocols, and **XFixes** (Linux). Needed for web
  pages to hold the pointer when clicked into.
- **Xlib** (`libX11-devel` / `libx11-dev`, Linux). Keeps a window
  destination's aspect ratio under X11.

On first configure, CMake downloads Catch2, nlohmann/json, pugixml, FTXUI and,
on macOS, Syphon with `FetchContent`, so network access is needed.

## Installing the dependencies

### Fedora

```bash
sudo dnf install cmake ninja-build gcc-c++ \
  qt6-qtbase-devel qt6-qtdeclarative-devel \
  qt6-qthttpserver-devel qt6-qtwebsockets-devel qt6-qtsvg-devel \
  mpv-devel ffmpeg-free-devel liberation-sans-fonts \
  pipewire-devel openssl-devel qt6-qtwebengine-devel \
  wayland-devel wayland-protocols-devel libXfixes-devel qt6-qtbase-private-devel \
  qt6-qttools-devel
```

RPM Fusion's `ffmpeg-devel` works too, and decodes more formats.

### Ubuntu 24.04 / Mint 22

These ship Qt 6.4, which is too old. Install the other dependencies with apt
and Qt with `aqtinstall`:

```bash
sudo apt-get install cmake ninja-build g++ pkg-config \
  libmpv-dev libavformat-dev libavcodec-dev libavutil-dev libswresample-dev \
  libswscale-dev libavdevice-dev libssl-dev \
  libgl1-mesa-dev libegl1 libxkbcommon-dev libxkbcommon-x11-0 \
  fonts-liberation libpipewire-0.3-dev \
  libwayland-dev wayland-protocols libxfixes-dev

python3 -m venv /tmp/aqtenv && /tmp/aqtenv/bin/pip install aqtinstall
/tmp/aqtenv/bin/aqt install-qt linux desktop 6.8.3 linux_gcc_64 \
  -m qthttpserver qtwebsockets \
     qtwebengine qtwebchannel qtpositioning -O "$HOME/Qt"
```

Then point CMake at that Qt:

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_PREFIX_PATH="$HOME/Qt/6.8.3/gcc_64"
```

### Ubuntu 26.04

```bash
sudo apt-get install cmake ninja-build g++ pkg-config \
  qt6-base-dev qt6-base-private-dev qt6-declarative-dev qt6-httpserver-dev \
  qt6-websockets-dev qt6-svg-dev qt6-webengine-dev \
  qt6-webchannel-dev qt6-positioning-dev \
  qml6-module-qtqml qml6-module-qtqml-models qml6-module-qtqml-workerscript \
  qml6-module-qtquick qml6-module-qtquick-controls qml6-module-qtquick-dialogs \
  qml6-module-qtquick-effects qml6-module-qtquick-layouts qml6-module-qtquick-shapes \
  qml6-module-qtquick-templates qml6-module-qtquick-window \
  qml6-module-qt-labs-folderlistmodel qml6-module-qtwebchannel qml6-module-qtwebengine \
  libmpv-dev libavformat-dev libavcodec-dev libavutil-dev libswresample-dev \
  libswscale-dev libavdevice-dev libssl-dev libpipewire-0.3-dev \
  libgl-dev libegl-dev libxkbcommon-dev fonts-liberation \
  libwayland-dev wayland-protocols libxfixes-dev qt6-tools-dev qt6-l10n-tools
```

## Building

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build --parallel
ctest --test-dir build --output-on-failure
./build/bin/seventhslide
```

Don't build from inside an activated conda or micromamba environment. Its
libraries end up in the binary's `RPATH` and clash with the system OpenSSL at
startup. If that has happened, delete the build directory and reconfigure from
a clean shell.

### Targets

| Target                           | Description                                         |
| -------------------------------- | --------------------------------------------------- |
| `seventhslide`                   | The application (`SeventhSlide.app` on macOS)       |
| `seventhslide_server_console`    | Windows only: `seventhslide-server.exe`             |
| `seventhslide_tests_*`           | The test programs, one per layer                    |
| `seventhslide_tests_dev`         | Benchmarks and screenshots; built only on request   |
| `seventhslide_bench_sync_memory` | Sync memory and timing benchmarks; built only on request |
| `seventhslide_lupdate`           | Updates `src/i18n/seventhslide_en.ts` from the code |
| `macos_app`                      | macOS only: a standalone app bundle and disk image  |

### Options

| Option                            | Default | Description |
| --------------------------------- | ------- | ----------- |
| `SEVENTHSLIDE_BUILD_TESTS`        | `ON`    | Build the tests |
| `SEVENTHSLIDE_WARNINGS_AS_ERRORS` | `OFF`   | Treat warnings as errors (on in the `-ci` presets) |
| `SEVENTHSLIDE_WEBENGINE`          | `ON`    | Use Qt WebEngine if installed |
| `SEVENTHSLIDE_REQUIRE_WEBENGINE`  | `OFF`   | Fail configure without Qt WebEngine |
| `SEVENTHSLIDE_NDI_VERIFY_ABI`     | `OFF`   | Build the NDI ABI check (see [NDI](#ndi)) |
| `SEVENTHSLIDE_UPDATE_CHECK`       | `ON`    | Check GitHub for new releases. Turn off for distribution packages |

If pkg-config isn't available, add the folders of libmpv and FFmpeg to
`CMAKE_PREFIX_PATH`.

### Presets

`CMakePresets.json` has:

- `linux`, `macos`, `windows-mingw`: Debug builds in `build`.
- `linux-ci`, `macos-ci`, `windows-ci`: Release builds with warnings as
  errors, as CI builds them. Their test presets set the parallelism and
  timeouts CI uses. No test preset but `linux-ci-worlds` runs the seeded
  worlds of computers syncing and the store-fault test (label `sync_world`);
  that one runs them alone, on a `linux-ci` build.
- `linux-asan`: the core, media, remote, sync and DeckLink driver tests, the
  remote's app side and the window with sync on, under AddressSanitizer and
  UBSan (with `float-cast-overflow`), in `build-asan`.
- `ubuntu-26.04-deb`, `ubuntu-24.04-deb`, `fedora-rpm`, `macos-dmg`,
  `windows-exe`: release packages, in `build-package`. All need Qt WebEngine.

To record local paths, create an untracked `CMakeUserPresets.json`:

```json
{"version": 3, "configurePresets": [{"name": "me", "inherits": "linux",
  "cacheVariables": {"CMAKE_PREFIX_PATH": "/home/me/Qt/6.8.3/gcc_64"}}]}
```

## Tests

There is one test program per layer: `seventhslide_tests_core`, `_media`,
`_app`, `_remote`, `_remote_app`, `_sync`, `_ui` and `_syncapp`. The core,
media, remote and sync programs don't link app code, so tests of app code go
in one of the others. On macOS, `_syphon` tests Syphon destinations with a
client of its own. `seventhslide_tests_sync_days` (Linux) runs weeks of
syncing in a minute and is on its own because it moves its program's clock.

Run everything with `ctest`, or one program with its label, for example
`ctest -L sync`. Plain `ctest` also runs the seeded sync worlds (label
`sync_world`, a few minutes); `ctest -LE sync_world` or a test preset leaves
them out.

A test program still running 60 seconds after its tests finish is killed by a
watchdog (exit code 124), which prints where it was stuck. Set
`SEVENTHSLIDE_TEST_SHUTDOWN_SECONDS` to change the limit, or to `0` to turn it
off when debugging.

### Browser tests

The web remote's browser tests (`tests/remote_web`) run under `ctest` when
Node and Playwright are installed:

```bash
cd tests/remote_web
npm ci
npx playwright install --with-deps chromium
```

Without them, these tests are skipped. `ctest -LE browser` leaves them out.

### Hidden tests

Hidden tests only run when named: `bin/<program> "[.tag]"`. The `[.bench]` and
`[.startup]` benchmarks also run nightly in CI.

| Tag              | Program                                                           | Description                                 |
| ---------------- | ----------------------------------------------------------------- | ------------------------------------------- |
| `[.bench]`       | `seventhslide_tests_dev`, `_ui`, `seventhslide_bench_sync_memory` | Timings of the hot paths, editor and sync   |
| `[.startup]`     | `seventhslide_tests_dev`                                          | The cost of starting the operator window    |
| `[.shots]`       | `seventhslide_tests_dev`                                          | Screenshots (`tools/ui_shots_compare.py`)   |
| `[.sync_memory]` | `seventhslide_bench_sync_memory`                                  | Memory used by joining and catching up      |
| `[.sync_make]`   | `seventhslide_bench_sync_memory`                                  | Creates the library the sync timings use    |
| `[.sync_time]`   | `seventhslide_bench_sync_memory`                                  | Sync timings for a church-sized library     |
| `[.sync_waits]`  | `seventhslide_bench_sync_memory`                                  | How long a save waits for a sync            |
| `[.sync_quit]`   | `seventhslide_bench_sync_memory`                                  | Quitting at any moment of a first share     |
| `[.sync_share]`  | `seventhslide_bench_sync_memory`                                  | A first share alone, and what it takes      |
| `[.sync_log]`    | `seventhslide_bench_sync_memory`                                  | A join to a library with a long shared log  |
| `[.audit]`       | `seventhslide_tests_core`, `_media`                               | Checks every look's fit, slide by slide     |
| `[.remote_web]`  | `seventhslide_tests_remote_app`                                   | The library the browser tests run against   |
| `[.fuzz]`        | `seventhslide_tests_sync`                                         | Many random edits on several computers      |
| `[.order]`       | `seventhslide_tests_sync`                                         | The same change files in any order          |
| `[.world]`       | `seventhslide_tests_sync`                                         | Computers syncing over real connections     |
| `[.faults]`      | `seventhslide_tests_sync`                                         | Every store call failed once                |
| `[.real_library]` | `seventhslide_tests_sync`                                       | A copy of the library in `SEVENTHSLIDE_LIBRARY`, synced and compared |
| `[.measure]`     | `seventhslide_tests_sync`                                         | The first sync of a large library           |
| `[.pi]`          | `seventhslide_tests_sync`                                         | A server's workload with many libraries     |
| `[.scanners]`    | `seventhslide_tests_sync`                                         | The cost of a flood of connections          |
| `[.lan]`         | `seventhslide_tests_sync`                                         | Sync with a server on another computer      |
| `[.signageshots]` | `seventhslide_tests_ui`                                          | Screenshots of a signage machine's screens  |
| `[.syncshots]`   | `seventhslide_tests_syncapp`                                      | Screenshots of the sync pages               |
| `[webengine]`    | `seventhslide_tests_app`                                          | Qt WebEngine, and previews on a display     |

The `[webengine]` tests need a display, which the offscreen platform is not, and
all but the previews' test need Qt WebEngine. On Linux, a virtual one will do:

```bash
SEVENTHSLIDE_TEST_WEBENGINE=1 QT_QPA_PLATFORM=xcb QTWEBENGINE_DISABLE_SANDBOX=1 \
  xvfb-run -a ./build/bin/seventhslide_tests_app "[webengine]"
```

`QTWEBENGINE_DISABLE_SANDBOX` is needed where user namespaces are
restricted, such as Ubuntu 24.04 and later. With MSYS2, web pages need it in a
program run from the build folder: the sandbox starts `QtWebEngineProcess.exe`
without `PATH`, and Qt's DLLs are not beside it.

## Data locations

| What | Linux default | Override |
| ---- | ------------- | -------- |
| Libraries, settings, media | `~/.local/share/SeventhSlide` | `SEVENTHSLIDE_DATA_DIR` |
| Per-computer UI settings (panel layout, views) | `~/.config/SeventhSlide/SeventhSlide.conf` | `SEVENTHSLIDE_SETTINGS_DIR` |
| Downloaded updates | `~/.cache/SeventhSlide/SeventhSlide/updates` | follows `SEVENTHSLIDE_DATA_DIR` |

Only one copy of the app can use a data directory at a time.

## macOS

macOS 26 or later is required. Build with Homebrew:

```bash
brew install cmake ninja pkgconf qt mpv ffmpeg openssl
cmake --preset macos -DCMAKE_PREFIX_PATH="$(brew --prefix)/opt/qt"
cmake --build build --parallel
open build/bin/SeventhSlide.app
```

That app only runs on the Mac that built it. To make one for another Mac, build
`macos_app`; it writes `build/deploy/SeventhSlide.app` and
`SeventhSlide.dmg`. The app is signed ad hoc, so the first time it's opened on
another Mac, Control-click it and choose Open.

A few network tests need extra loopback addresses and are skipped without
them:

```bash
sudo ifconfig lo0 alias 127.0.0.2 up
for i in 1 2 3 4 5 6 7 8 9; do sudo ifconfig lo0 alias "127.0.1.$i" up; done
```

## CI

The workflows are in `.github/workflows`:

- `linux.yml`: the `tools/` checks, a `linux-ci` build and test run (with the
  browser tests, and the `linux-ci-worlds` tests last), QML lint, a sanitizer
  build, clang-tidy, and a build with Qt WebEngine that runs the
  `[webengine]` tests.
- `macos.yml`: a `macos-ci` build and test run, and the `macos_app` disk image.
- `windows.yml`: a `windows-ci` build with MSYS2, a startup check of the
  deployed program and the `[webengine]` tests run beside it
  (`packaging/windows/check.ps1`), and the tests.
- `benchmarks.yml`: the `[.bench]` and `[.startup]` tests, nightly.
- `release.yml`: the release packages (see [Releases](#releases)).

The Linux tests run on Ubuntu 26.04 with Qt 6.8, the oldest supported. No tests
run on Ubuntu 24.04; `release.yml` builds its deb there and starts the app.

`seventhslide --startup-check` starts the app, waits for the first frame, and
exits non-zero if anything went wrong (QML warnings, no TLS backend, no
library opened and so on). CI and the release workflow use it.

### Running clang-tidy locally

clang-tidy needs `compile_commands.json`, the moc output and, with Wayland
pointer confinement, the generated protocol header. A full build produces all
three, or:

```bash
cmake --preset linux-ci -DCMAKE_GLOBAL_AUTOGEN_TARGET=ON -DCMAKE_AUTOGEN_ORIGIN_DEPENDS=OFF
cmake --build build --target autogen seventhslide_wayland_protocols
run-clang-tidy-20 -p build -j 4 -quiet \
  -header-filter="^$PWD/(src|tests)/" "^$PWD/(src|tests)/"    # every source
clang-tidy-20 -p build --quiet \
  --header-filter="^$PWD/(src|tests)/" src/app/x.cpp          # one file
```

Leave out `seventhslide_wayland_protocols` if your build has no Wayland
support. Each clang-tidy process can use close to 1 GB of memory: `-j` says how
many run at once.

## Releases

Releases are built by `release.yml` from a tag, never locally. Every release
has the same file names, so `releases/latest/download/<file>` always points to
the newest one.

| File | Built with |
| ---- | ---------- |
| `seventhslide-ubuntu-26.04-amd64.deb` | `ubuntu-26.04-deb` preset; uses Ubuntu's Qt and FFmpeg |
| `seventhslide-ubuntu-24.04-amd64.deb` | `ubuntu-24.04-deb` preset; bundles Qt in `/opt/seventhslide` |
| `seventhslide-fedora-<N>-x86_64.rpm` | `fedora-rpm` preset, for the two newest Fedora releases |
| `SeventhSlide-macOS-arm64.dmg` | `macos-dmg` preset and the `macos_app` target |
| `SeventhSlide-Windows-x64-Setup.exe` | `windows-exe` preset (MSYS2), `packaging/windows/deploy.sh` and Inno Setup |
| `SHA2-256SUMS` | Checksums of the files above |
| `SHA2-256SUMS.sig`, `SHA2-256SUMS.asc` | minisign and GPG signatures of the checksums |

Each deb and rpm only works on the distribution release it was built for. None
of the packages are code-signed for Windows or macOS.

Release builds, the packages among them, are hardened
(`cmake/SeventhSlideHardening.cmake`). `release.yml` checks each installed
Linux package with `packaging/linux/check_hardening.sh`.

To make a release:

1. Set the version in the top-level `CMakeLists.txt` and commit.
2. Once the Linux, macOS and Windows workflows have passed on that commit (a
   pull request's run does not count), tag it `v1.3.0` (or `v1.3.0-beta.1`)
   and push the tag. The workflow stops if they have not (re-run its failed
   jobs once they have), or if the tag doesn't match the project version. The
   three run on the last commit of each push to `main`. For any other commit,
   push the tag, start the three by hand on it, and re-run the release
   workflow's failed jobs once they have passed.
3. The workflow builds the packages, checks that they install and start, and
   creates a draft release with the files, generated notes and build
   attestations (`gh attestation verify <file> --repo <owner>/<repo>`).
4. Sign the checksums (below), edit the notes and publish. The app won't offer
   an unsigned release.

To try the packages without releasing, run the Release workflow by hand on a
branch. The packages are kept as run artifacts, versioned
`<version>-alpha.dev.<run>`, which sorts below any beta or release. CI not
having passed only warns there.

### Signing a release

The checksums are signed with an Ed25519 release key that is kept offline,
never in the repository or in GitHub secrets. Its public half is compiled into
the app (`src/core/include/seventhslide/update/release_key.hpp`), and the app
and signage machines only install releases signed with it.

One-time setup:

1. Create the key, protected by a passphrase, and keep a backup offline:

   ```bash
   openssl genpkey -algorithm ed25519 -aes-256-cbc -out seventhslide-release.pem
   ```

2. Print the public half. Put the `k_release_key` line in `release_key.hpp`,
   and the minisign public key and fingerprint in `README.md`:

   ```bash
   python3 tools/sign_release.py public-key seventhslide-release.pem
   ```

3. Create a GPG key for the `.asc` signature (or use an existing one) and
   publish its fingerprint in `README.md`:

   ```bash
   gpg --quick-gen-key "SeventhSlide releases <webmaster@seventhslide.org>" ed25519 sign 5y
   ```

For each release, check that the draft came from the expected workflow run
and verify its attestations, then sign (needs `gh` and `gpg`):

```bash
python3 tools/sign_release.py release seventhslide-release.pem v1.3.0 --gpg-key <GPG key id>
```

The script signs the checksums, verifies both signatures and uploads them to
the draft. Then publish it.

## Optional outputs

### SRT

SRT output needs an FFmpeg built with libsrt (`--enable-libsrt`). Ubuntu's
FFmpeg has it; Homebrew's doesn't.

### RTMP

RTMP and RTMPS output needs an FFmpeg built with TLS and without librtmp, which
checks no certificate. Fedora's, Ubuntu's and Homebrew's are; MSYS2's isn't, so
there is no RTMP output on Windows. An FFmpeg older than 8.0 built
with OpenSSL doesn't check that the certificate is that server's own; one built
with GnuTLS does.

### Blackmagic DeckLink

The DeckLink SDK 16.6 headers are vendored in `third_party/decklink`. On
Windows, `widl` (MSYS2's `tools` package) generates the header from the SDK's
IDL files. The driver (Desktop Video 16.0 or later) is loaded at run time. On
Linux and Windows, `seventhslide_tests_bmd_driver` tests the DeckLink code
against a fake driver.

### NDI

The NDI runtime is loaded with `dlopen` when the user has installed it. The
SDK is not needed to build. The parts of the NDI ABI SeventhSlide uses are
declared by hand in `src/render/include/seventhslide/render/ndi_abi.hpp`.
After changing that file, check it against the real SDK headers:

```bash
cmake -S . -B build-abi -G Ninja -DSEVENTHSLIDE_NDI_VERIFY_ABI=ON
cmake --build build-abi --target seventhslide_ndi_abi_check
```

The target uses static assertions, so compiling it is the check. CMake looks
for the SDK in the usual places, or pass `-DNDI_SDK_DIR=<sdk>`.
