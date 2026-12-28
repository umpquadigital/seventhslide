# Blackmagic DeckLink SDK headers

The API headers (on Windows, the IDL files the build makes one from) and the
SDK's own driver loader (`DeckLinkAPIDispatch.cpp`), used only to build. No
Blackmagic binary is linked or shipped: users install the driver, Desktop
Video, themselves.

## Origin

DeckLink SDK 16.6, `Blackmagic_DeckLink_SDK_16.6.zip` from
https://www.blackmagicdesign.com/desktopvideo_sdk
(SHA-256 `b96777b6371f3f9e01a5ebef0bc790f180e35d06fe47e98046c787934016408e`).

`linux/include`, `mac/include` and `win/include` are the files SeventhSlide
needs from its `Linux/include`, `Mac/include` and `Win/include`. Do not edit
them; to upgrade, replace all three from one release.

## Licence

Each file carries Blackmagic Design's copyright notice and grant, which must
stay in every copy of the source. Both forms of the grant permit using,
copying, modifying and distributing the files, without warranty:

- `DeckLinkAPI.h`, `DeckLinkAPI.idl`, the IDL files named for an older release
  (`_v`), `DeckLinkAPIVersion.h`, `DeckLinkAPIDispatch.cpp` and `LinuxCOM.h`:
  under the SDK's EULA
  (https://www.blackmagicdesign.com/EULA/DeckLinkSDK). Its clause 0.1 lifts
  its limits on copying, modifying and distributing for the SDK's include
  folders, where every file here comes from.
- The other files: in the words of the Boost Software License 1.0, without
  sub-licensing.
