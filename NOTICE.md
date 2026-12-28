# SeventhSlide: copyright and license

Copyright (C) 2026 the SeventhSlide authors

SeventhSlide is free software: you can redistribute it and/or modify it
under the terms of the GNU General Public License as published by the Free
Software Foundation, either version 3 of the License, or (at your option) any
later version, with the additional permission below.

SeventhSlide is distributed in the hope that it will be useful, but WITHOUT
ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License along with
SeventhSlide, in the file LICENSE. If not, see <https://www.gnu.org/licenses/>.

SPDX-License-Identifier: GPL-3.0-or-later

Contributions to SeventhSlide are accepted under the same terms, including
the additional permission.

## Additional permission under GNU GPL version 3 section 7

If you modify SeventhSlide, or any covered work, by linking or combining it
with either of the following libraries (or a modified version of either
library):

- the NDI runtime library of Vizrt NDI AB (`libndi`, `Processing.NDI.Lib`),
- the DeckLink API library of Blackmagic Design's Desktop Video drivers
  (`libDeckLinkAPI`, `DeckLinkAPI.framework`, or the DeckLink components on
  Windows),

containing parts covered by the terms of those libraries' own licenses, the
licensors of SeventhSlide grant you additional permission to convey the
resulting work. Corresponding Source for a non-source form of such a
combination need not include the source code of those libraries.

### Scope of the permission

This permission is granted only by the copyright holders of SeventhSlide, and
only for SeventhSlide's own code. It does not change the license terms of
other software combined with SeventhSlide, such as Qt or FFmpeg. It grants no
rights to the NDI or DeckLink libraries themselves, which remain under their
own terms.

If you modify SeventhSlide, you may extend this permission to your version,
but you are not obligated to do so. You may also remove it from your copies.

### How SeventhSlide uses these libraries

SeventhSlide does not include either library. It loads them at run time from
wherever the user has installed them (see `src/render/ndi_runtime.cpp` and
`src/render/bmd_runtime.cpp`).

It is built with the API headers, the IDL files and the loader
(`DeckLinkAPIDispatch.cpp`) of Blackmagic Design's DeckLink SDK, which are in
`third_party/decklink`, unmodified. Each keeps Blackmagic Design's notice and
grant, which permit using, copying, modifying and distributing them; the EULA's
terms that still apply to them (no warranty, limited liability, Blackmagic
Design's ownership and trademarks) do not limit that.
`third_party/decklink/README.md` gives the details.

SeventhSlide is also built without any material from the NDI SDK. The parts
of the NDI interface that it calls are declared by hand in
`src/render/include/seventhslide/render/ndi_abi.hpp`.

NDI® is a registered trademark of Vizrt NDI AB. Blackmagic Design, DeckLink
and Desktop Video are trademarks of Blackmagic Design Pty. Ltd.

## Third-party software

### Included in this repository

These components are in `third_party/`. Each has its own license file or
notices.

| Component | License |
| --- | --- |
| Blackmagic DeckLink API headers, IDL files and dispatch (SDK 16.6) | Blackmagic Design's grant in each file, in the words of the Boost Software License 1.0 or under the DeckLink SDK's EULA as it applies to the SDK's include folders; see `third_party/decklink/README.md` |
| Project Nayuki's QR Code generator | MIT |
| miniaudio | Public domain (Unlicense) or MIT-0 |
| The shipped fonts (`third_party/fonts`) | SIL Open Font License 1.1 |
| The shipped Bibles (`third_party/bibles`): King James Version, American Standard Version, Berean Standard Bible | Public domain |

### Icons

The treble clef that marks a song (`tile/song` in `src/app/glyphs.cpp`) is
adapted from the `clef-treble` icon of [Lucide](https://lucide.dev), under the
ISC License:

> Copyright (c) 2026 Lucide Icons and Contributors
>
> Permission to use, copy, modify, and/or distribute this software for any
> purpose with or without fee is hereby granted, provided that the above
> copyright notice and this permission notice appear in all copies.
>
> THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
> WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
> MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
> ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
> WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
> ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
> OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.

### Downloaded during the build

| Component | License |
| --- | --- |
| nlohmann/json | MIT |
| pugixml | MIT |
| FTXUI | MIT |
| Syphon (macOS) | BSD, below |

Syphon's license:

> Copyright 2010 bangnoise (Tom Butterworth) & vade (Anton Marini).
> All rights reserved.
>
> Redistribution and use in source and binary forms, with or without
> modification, are permitted provided that the following conditions are met:
>
> * Redistributions of source code must retain the above copyright
> notice, this list of conditions and the following disclaimer.
>
> * Redistributions in binary form must reproduce the above copyright
> notice, this list of conditions and the following disclaimer in the
> documentation and/or other materials provided with the distribution.
>
> * Neither the name of the Syphon Project nor the names of its contributors
> may be used to endorse or promote products derived from this software
> without specific prior written permission.
>
> THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND
> ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
> WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
> DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDERS BE LIABLE FOR ANY
> DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
> (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
> LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND
> ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
> (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
> SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

### Libraries

SeventhSlide also uses the following libraries. The macOS disk image, the
Windows installer and the Ubuntu 24.04 package include their own copies of
Qt. The macOS disk image and the Windows installer also include FFmpeg, mpv
and OpenSSL, along with the libraries those depend on. The other packages
use the copies installed on the system.

| Component | License |
| --- | --- |
| Qt 6 | LGPL 3.0, except Qt HTTP Server, which is GPL 3.0. Qt WebEngine includes Chromium, which has its own notices. |
| FFmpeg | LGPL 2.1 or later, or GPL 2.0 or later as most distributions build it |
| mpv (libmpv) | LGPL 2.1 or later, or GPL 2.0 or later, depending on how it is built |
| OpenSSL 3 | Apache License 2.0 |

The source code of each of these components is available from its own
project.
