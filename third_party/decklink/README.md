# Blackmagic DeckLink SDK (vendored)

Build-time only. SeventhSlide links **no** Blackmagic binary.

## What this is

The DeckLink API headers plus `DeckLinkAPIDispatch.cpp`, the SDK's own runtime
loader. The dispatch loads the driver library and returns `NULL` from each
factory the driver lacks, which is what lets the Blackmagic destination type
grey itself out on a machine without a usable Desktop Video. The shipped
binary depends on `-ldl` and nothing else (CoreFoundation on macOS), the same
arrangement as the NDI path (`src/render/ndi_runtime.cpp`), except that NDI
needs a hand-written `dlsym` loader and DeckLink ships one.

The **driver** (Desktop Video) is proprietary, is not redistributable, and is
not here. The operator installs it themselves from blackmagicdesign.com/support.

## Version and provenance

    DeckLink SDK 16.6 (BLACKMAGIC_DECKLINK_API_VERSION 0x10060000), Linux and macOS

Taken from the official SDK archive, `Blackmagic_DeckLink_SDK_16.6.zip`
(SHA-256 `b96777b6371f3f9e01a5ebef0bc790f180e35d06fe47e98046c787934016408e`),
downloaded from Blackmagic Design's developer page
(https://www.blackmagicdesign.com/desktopvideo_sdk) and added here in
December 2026. Its files carry build stamps of 28 November 2026.

Each platform's folder holds, unmodified and at the SDK's own paths, a subset
of the archive's `Linux/include` and `Mac/include`:

- `DeckLinkAPI.h` and the headers it includes: `DeckLinkAPITypes.h`,
  `DeckLinkAPIModes.h`, `DeckLinkAPIDiscovery.h`,
  `DeckLinkAPIConfiguration.h`, `DeckLinkAPIDeckControl.h`, and `LinuxCOM.h`
  on Linux or `DeckLinkAPIStreaming.h` on macOS
- `DeckLinkAPIVersion.h`, which the version check reads
- `DeckLinkAPIDispatch.cpp`, the loader

Nothing else is taken: no compatibility headers (`*_vNN.h`) or dispatchers,
no samples, examples, documentation, or the EULA document itself.

## Licence

This is a summary, not legal advice.

Every file carries its own grant from Blackmagic Design, in one of two forms:

- `DeckLinkAPI.h`, `DeckLinkAPIVersion.h`, `DeckLinkAPIDispatch.cpp` and
  `LinuxCOM.h`: permission to use, reproduce, display, distribute,
  sub-license, execute and transmit the files and to prepare derivative works,
  in accordance with the End User License Agreement for the SDK
  (https://www.blackmagicdesign.com/EULA/DeckLinkSDK) where they were obtained
  from Blackmagic Design, or with the terms a third party notifies where they
  were obtained from that party.
- The other headers: the same permissions, except sub-licensing, with no
  reference to the EULA, in the words of the Boost Software License 1.0.

Both forms require the copyright notice and the grant to be kept in every copy
and derivative work except machine-executable object code, and both disclaim
any warranty.

The EULA's clause 0.1 says its clauses 1, 4.3, 4.4, 5, 7 and 8 (the
restrictions on use, copying and modifying, the rules for distributing the
SDK in full, and termination) do not apply to the files in the SDK's
`/Linux/Include`, `/Mac/Include` and `/Win/Include` folders. Every file here
comes from those folders; in 16.6 the dispatch is in them too. What the EULA
keeps for them is clause 2 (no warranty), 3 (limits on liability), 4.1 and 4.2
(Blackmagic Design keeps its intellectual property rights) and 6 (its
trademarks). None of these limits copying, modifying or distributing the
files.

SeventhSlide passes these files on under the same terms: each file's own
grant, with the EULA as its clause 0.1 applies it to the SDK's include
folders. The EULA is not copied here; read it at the address above.

**Do not edit these files.** The notices must stay intact. Upgrading means
replacing them wholesale from a newer SDK.

## Desktop Video 16.0 or later

A driver answers only the interface ids of its own SDK release and those
before it. Of the interfaces SeventhSlide calls, `IDeckLinkOutput`,
`IDeckLinkInput`, `IDeckLinkProfileAttributes` and `IDeckLinkVideoBuffer` were
last changed in SDK 16.0 (the 16.6 headers' `*_v15_3_1.h` files hold the
interfaces before that), and 16.6 itself changed only types. So the build
needs Desktop Video 16.0 or later; 16.6 or later is what the headers match.

The probe reads the driver's version first (`IDeckLinkAPIInformation`, which
every Desktop Video has kept unchanged) and greys Blackmagic out, with a reason
that names the installed version, for a driver older than 16.0, and for one
that will not list its devices. The dispatch loads the driver once per
process, so a Desktop Video installed or updated while SeventhSlide runs is
found after a restart.

## Tests without a card

`tests/fake_decklink` builds a stand-in `libDeckLinkAPI.so` that the real
dispatch loads, with one card, and in versions too old or not answering.
`tests/test_bmd_driver.cpp` runs discovery, display modes, BGRA and 8-bit YUV
output, the keyer, embedded sound, input, unplugging, and the refused drivers
through it (Linux only). `tests/test_bmd_runtime.cpp` pins the SDK version,
and CMake refuses Linux and macOS headers from different releases.

## Not yet verified on hardware

The DeckLink code has never run against a real card or driver. A first test
with one must check:

- [ ] The probe with Desktop Video 16.6 installed reports its version and path,
      and lists the card
- [ ] The message for a Desktop Video older than 16.0
- [ ] Output at 1080p59.94
- [ ] Output at 2160p
- [ ] The keyer (internal keying over the card's input): straight alpha is
      what it wants, and turning it on, off or to fill and key while live
      does not glitch
- [ ] Keying over the input with no capture running, the card answers for
      its input (`bmdDeckLinkStatusVideoInputSignalLocked`,
      `bmdDeckLinkStatusDetectedVideoInputMode`): unplugging the input says
      "no signal", a 1080i input under a 1080p59.94 output says "is not in",
      and a good input says nothing. If the card answers "no signal" with a
      good input, the message must go before a release. Also whether the
      keyer refuses to turn on with no input, or one in another mode
- [ ] 1080PsF into a 1080p29.97 output keys, and says nothing
- [ ] Captions and timecode on the input pass through internal keying
      (`bmdDeckLinkConfigInternalKeyingAncillaryDataSource`, set after the
      output is enabled)
- [ ] Fill and key on two connectors into an ATEM: shaped fill with Pre
      Multiplied Key on, unshaped with it off, show no fringe
- [ ] Embedded audio on the output, with no gap when Keying is changed live
- [ ] Input capture, following a change of signal
- [ ] Unplugging the card (or changing its profile) while it is live

## Upgrading

Replace both platforms' folders together from one SDK release, keeping only
the files listed above; CMake refuses a mix. Then:

- update the version pinned in `tests/test_bmd_runtime.cpp`
- work out the oldest Desktop Video again from the new `*_vNN.h` files and
  the SDK's ReadMe, and update `bmd_driver_supported` (`src/render/bmd_common.cpp`),
  its tests, and this file
- compile both platforms to find what the new SDK renames, keeping every
  platform difference behind `src/render/bmd_internal.hpp`

## Platforms

The platforms are not drop-in equivalents:

- String types differ per platform. `GetDisplayName` yields `const char*` on
  Linux and `CFStringRef` on macOS. Every one goes through `bmd::adopt_string()`
  (`src/render/bmd_internal.hpp`), whose argument type is `bmd::SdkString`.
- The macOS dispatch loads `/Library/Frameworks/DeckLinkAPI.framework`
  (installed with Desktop Video) through CFBundle and returns `NULL` when it is
  missing, as the Linux one does for `libDeckLinkAPI.so`.
- Windows is not supported: `bmd_unavailable.cpp` stands in. The SDK's
  `Win/include` holds IDL files rather than headers; a Windows build would
  generate its headers from them with MIDL, and reach the driver through COM
  (`CoCreateInstance`) with no dispatch file. They are not vendored.
