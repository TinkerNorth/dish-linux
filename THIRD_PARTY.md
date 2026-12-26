# Third-party notices

Dish for Linux is licensed [LGPL-3.0-or-later](LICENSE). This file lists every
third-party component that is linked into `dish`, embedded in it as a resource,
or used only to build and test it. It also states what someone redistributing
the binary has to do.

What is bundled depends on the package:

- The `.deb`, the `.rpm` and a build from source bundle nothing. Qt, SDL2,
  libsodium and Opus are dynamically linked against the system copies the
  distribution provides, so a redistributor of those packages is
  redistributing the libraries under their own distribution's terms.
- The AppImage bundles its own copies: Qt (the official binaries CI installs),
  SDL2 2.32.10 built from source, Cisco OpenH264 2.6.0 built from source
  (`scripts/build-openh264.sh`, BSD-2-Clause, zero bundled FFmpeg and zero GPL
  codecs), and the build host's libsodium, libopus and their dependencies, all
  as shared libraries that linuxdeploy copies into the image. The Arch
  `dish-bin` package repackages that AppImage.
- The Flatpak takes Qt and Opus from the KDE runtime and bundles libsodium and
  SDL2 2.32.10, built from source as modules of
  [`packaging/flatpak/com.tinkernorth.Dish.yml`](packaging/flatpak/com.tinkernorth.Dish.yml).

The AppImage and the Flatpak therefore redistribute LGPL Qt and the other
libraries themselves. Every bundled library stays a separate shared object, so
a user can replace it, and the notices and license texts below cover each one.

The app has an in-app version of this list at Settings, Licenses, rendered from
[`assets/licenses/licenses.json`](assets/licenses/licenses.json). That manifest
and this file describe the same set of components. See
[Keeping this in sync](#keeping-this-in-sync) for the divergences that exist
today.

---

## 1. Summary

| Component | Version | SPDX | How it reaches the user | Attribution obligation |
|---|---|---|---|---|
| [Qt 6](#2-qt-6) | CMake requires >= 6.7 | `LGPL-3.0-only` | Dynamically linked: the system Qt for the `.deb` and `.rpm`, the KDE runtime's in the Flatpak, a bundled shared copy in the AppImage. | Notice, license text, relink freedom. See section 2. |
| [SDL2](#sdl2) | >= 2.24 | `Zlib` | Dynamically linked: the system SDL2 for the `.deb` and `.rpm`, a bundled SDL2 2.32.10 built from source in the AppImage and the Flatpak. | Keep the notice, do not claim authorship |
| [libsodium](#libsodium) | >= 1.0.18 | `ISC` | Dynamically linked: the system copy, bundled in the AppImage and the Flatpak. | Keep the copyright and permission notice |
| [Opus](#opus) | >= 1.3 | `BSD-3-Clause` | Dynamically linked: the system libopus (the runtime's in the Flatpak), bundled in the AppImage. | Keep the copyright notice and disclaimer |
| [Catch2](#4-catch2) | 3.x | `BSL-1.0` | Test binary only. Not linked into `dish`. | None for redistributors of the app |
| [ENet (cgutman fork)](#8-enet) | commit `4cde9cc` | `MIT` | Vendored C sources under `third_party/enet/`, compiled into `dish`. | Ship the copyright + permission notice |
| [OpenSSL libcrypto](#9-openssl-libcrypto) | system | `Apache-2.0` | Dynamically linked against the system libcrypto for the Moonlight-host crypto. | Keep the notice; nothing bundled |
| [sentry-native](#sentry-native) | 0.17.6 | `MIT` | Official release builds only, the Flatpak included: built from the hash-pinned release bundle and statically linked into `dish`. Absent from source and PR builds. | Keep the copyright and permission notice |
| [libcurl](#libcurl) | system | `curl` | Official release builds only: dynamically linked against the system libcurl (the runtime's, in the Flatpak) as sentry-native's transport. | Keep the notice; nothing bundled |
| [FFmpeg (LGPL)](#ffmpeg-libavcodec-libavutil) | system | `LGPL-2.1-or-later` | Optional dynamic link against system/runtime `libavcodec` and `libavutil` in `.deb`, `.rpm`, Flatpak and source builds (strictly LGPL decoders, runtime-probed; zero GPL codecs) for Protocol 6 screen video decoding. | Notice, LGPL text, relink freedom (shared library) |
| [OpenH264](#openh264) | 2.6.0 | `BSD-2-Clause` | Dynamically linked in the AppImage: OpenH264 2.6.0 built from source (`scripts/build-openh264.sh`) as the guaranteed software H.264 decoder alongside optional runtime-loaded host GStreamer 1.0 hardware decoders. | Keep the copyright notice and disclaimer |

Three further items are reuse of published facts rather than of code, and are
covered in [section 6](#6-reused-facts-not-reused-code): SDL's default Switch Pro
motion scaling constants, the HID input-report byte layouts documented in the
Linux kernel's PlayStation and Nintendo HID drivers, and the 2026 Steam
Controller's protocol as SDL's driver for it reads it.

The Moonlight (GameStream) host protocol support under `src/core/moonlight/` and
`src/source/moonlight/` is an original implementation. Its wire framing, crypto
construction and pairing algorithm were learned from the documentation and the
MIT-licensed host implementation of Wolf (games-on-whales/wolf); that reuse of
adapted logic is recorded in [section 10](#10-wolf-moonlight-protocol-reference).
No GPL-licensed Moonlight code (moonlight-common-c, moonlight-qt, Sunshine,
Apollo) was consulted or copied.

Everything under `resources/brand/` and `packaging/dish.svg` is original
TinkerNorth artwork, covered by this repository's own license. See
[section 8](#8-first-party-artwork).

---

## 2. Qt 6

Upstream: <https://www.qt.io/>. Source: <https://code.qt.io/cgit/qt/qtbase.git/>.

Qt is offered under a commercial license, GPLv2, GPLv3, and LGPLv3. **This
project uses Qt under the GNU Lesser General Public License version 3
(`LGPL-3.0-only`).** No commercial Qt license is used, and no Qt source is
modified. The full LGPLv3 text is in [`LICENSE`](LICENSE); LGPLv3 incorporates
GPLv3 by reference, and that text is in [`COPYING.GPL3`](COPYING.GPL3).

### Modules linked

Declared in [`CMakeLists.txt`](CMakeLists.txt):

- `Qt6::Core`, `Qt6::Gui`, `Qt6::Network`, `Qt6::Svg`
- `Qt6::Qml`, `Qt6::Quick`, `Qt6::QuickControls2`
- `Qt6::DBus`, for the screensaver inhibit, the BlueZ adapter probe and the
  desktop-settings portals

The Qt Quick runtime resolves further Qt libraries and QML plugin modules at
run time (`Qt6QmlModels`, `Qt6QuickControls2Basic`, `Qt6QuickEffects`,
`Qt6QuickLayouts`, `Qt6QuickShapes`, `Qt6QuickTemplates2`, plus the `QtQml` and
`QtQuick` module trees). All are part of Qt and carry the same license, and all
come from the system Qt.

Build-time only, not redistributed: `Qt6::LinguistTools` (`lupdate`, `lrelease`),
`qmllint`, `qmlcachegen`, `qmltyperegistrar`.

Qt modules that are GPL-only rather than LGPL, such as Qt Charts, are not used.

### TLS

`Qt6::Network` reaches the satellite's HTTPS API through whichever TLS backend
the system Qt was configured with, which on essentially every distribution is
OpenSSL. Nothing is bundled here: that OpenSSL is your distribution's, and its
attribution travels with the distribution's own Qt and OpenSSL packages rather
than with this repository.

### Third-party code inside Qt

A Qt build embeds or links further third-party libraries (FreeType, HarfBuzz,
PCRE2, zlib, libpng, libjpeg-turbo, Brotli, double-conversion, md4c, and others,
depending on how it was configured). Their notices belong to the Qt build you
run against, and The Qt Company documents them at
<https://doc.qt.io/qt-6/licenses-used-in-qt.html>. On a distribution package
that attribution travels with the distribution's Qt, not with this repository.

### The LGPL position, stated precisely

`dish` is a "Combined Work" in the sense of LGPLv3 section 4: our own code plus
the Qt libraries. Linking is entirely dynamic, against the system Qt. No Qt code
is statically linked into the binary.

**If you redistribute `dish`, or any build of it, you must:**

1. Give prominent notice with each copy that Qt is used and is covered by the
   LGPL. Shipping this file alongside the binary does that.
2. Ship a copy of the GNU LGPLv3 and the GNU GPLv3 with the binary. Those are
   [`LICENSE`](LICENSE) and [`COPYING.GPL3`](COPYING.GPL3) in this repository.
3. Preserve the copyright notices in the material you redistribute, and include
   a reference to the LGPL in your documentation.
4. Let the recipient replace Qt. Both routes in LGPLv3 section 4(d) are open:
   - Section 4(d)(1): Qt is used through a shared library mechanism, so a
     recipient can point the binary at their own build of a compatible Qt 6
     without touching our code.
   - Section 4(d)(0): the complete corresponding source is this public
     repository under LGPL-3.0-or-later, so a recipient can rebuild and relink
     the whole thing themselves.
5. Not strip or obscure the license notices, and not add terms that restrict
   these rights.

If you fork this project and make the fork's source unavailable, you break this
repository's own license. Do not do that.

Nothing here requires a user of the released binary to do anything. These are
obligations on redistribution.

---

## 3. Linked system libraries

SDL2, libsodium and Opus are found through `pkg-config` and dynamically linked
against whatever the build host provides. None of them is vendored into this
tree; the AppImage and the Flatpak bundle shared copies, as the opening of this
file describes. Official release builds add two
more, described at the end of this section: sentry-native, compiled in, and
the system libcurl it uses as its transport.

### SDL2

Simple DirectMedia Layer. SPDX `Zlib`. Upstream:
<https://github.com/libsdl-org/SDL>.

CMake requires 2.24 or newer: the code reads `SDL_GameControllerPath`. The
AppImage and the Flatpak build SDL2 2.32.10 from its release tarball
(`scripts/build-sdl2.sh`, the Flatpak manifest's `sdl2` module).

Used for controller enumeration, input polling, motion, rumble and light-bar
output, and battery reporting on every path other than the raw-HID USB-direct
path.

```
Simple DirectMedia Layer
Copyright (C) 1997-2025 Sam Lantinga <slouken@libsdl.org>

This software is provided 'as-is', without any express or implied
warranty.  In no event will the authors be held liable for any damages
arising from the use of this software.

Permission is granted to anyone to use this software for any purpose,
including commercial applications, and to alter it and redistribute it
freely, subject to the following restrictions:

1. The origin of this software must not be misrepresented; you must not
   claim that you wrote the original software. If you use this software
   in a product, an acknowledgment in the product documentation would be
   appreciated but is not required.
2. Altered source versions must be plainly marked as such, and must not be
   misrepresented as being the original software.
3. This notice may not be removed or altered from any source distribution.
```

### libsodium

libsodium. SPDX `ISC`. Upstream:
<https://libsodium.org/>.

Used for the pairing key derivation, the HKDF-SHA256 per-session key schedule,
and the ChaCha20-Poly1305 AEAD on the UDP data plane.

```
ISC License

Copyright (c) 2013-2026 Frank Denis <j at pureftpd dot org>

Permission to use, copy, modify, and/or distribute this software for any
purpose with or without fee is hereby granted, provided that the above
copyright notice and this permission notice appear in all copies.

THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
```

### Opus

Opus audio codec (libopus). SPDX `BSD-3-Clause`. Upstream:
<https://opus-codec.org/>.

Used for the controller-audio streams only: encoding a claimed pad's
microphone capture and decoding host audio for the pad's own speaker
(`src/source/audio/OpusAudioCodec.*`).

```
Copyright 2001-2023 Xiph.Org, Skype Limited, Octasic,
                    Jean-Marc Valin, Timothy B. Terriberry,
                    CSIRO, Gregory Maxwell, Mark Borgerding,
                    Erik de Castro Lopo, Mozilla, Amazon

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions
are met:

- Redistributions of source code must retain the above copyright
notice, this list of conditions and the following disclaimer.

- Redistributions in binary form must reproduce the above copyright
notice, this list of conditions and the following disclaimer in the
documentation and/or other materials provided with the distribution.

- Neither the name of Internet Society, IETF or IETF Trust, nor the
names of specific contributors, may be used to endorse or promote
products derived from this software without specific prior written
permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```


### sentry-native

sentry-native 0.17.6. SPDX `MIT`. Upstream:
<https://github.com/getsentry/sentry-native>.

The crash reporter behind the *Share crash reports* switch. Only the official
release lanes build it, from the hash-pinned release bundle with the
in-process backend, and link it statically into `dish`; the Flatpak is one of
them, with the bundle sideloaded and the DSN written in its manifest. A source
build or a pull-request build does not include it at all, because those
builds carry no Sentry address and would have nothing to send. See
[`PRIVACY.md`](PRIVACY.md), section 3, for what a report contains.

```
Copyright (c) 2019 Sentry (https://sentry.io) and individual contributors.
All rights reserved.

Permission is hereby granted, free of charge, to any person obtaining a copy of
this software and associated documentation files (the "Software"), to deal in
the Software without restriction, including without limitation the rights to
use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
of the Software, and to permit persons to whom the Software is furnished to do
so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

### libcurl

libcurl, the system copy, dynamically linked by sentry-native as its HTTPS
transport in official release builds only; in the Flatpak it is the runtime's
copy. SPDX `curl`. Upstream: <https://curl.se/>.

```
COPYRIGHT AND PERMISSION NOTICE

Copyright (c) 1996 - 2025, Daniel Stenberg, <daniel@haxx.se>, and many
contributors, see the THANKS file.

All rights reserved.

Permission to use, copy, modify, and distribute this software for any purpose
with or without fee is hereby granted, provided that the above copyright
notice and this permission notice appear in all copies.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT OF THIRD PARTY RIGHTS. IN
NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR
OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE
OR OTHER DEALINGS IN THE SOFTWARE.

Except as contained in this notice, the name of a copyright holder shall not
be used in advertising or otherwise to promote the sale, use or other dealings
in this Software without prior written authorization of the copyright holder.
```

### FFmpeg (`libavcodec`, `libavutil`)

FFmpeg `libavcodec` and `libavutil`. SPDX `LGPL-2.1-or-later`. Upstream:
<https://ffmpeg.org/>.

Optionally dynamically linked in `.deb`, `.rpm`, Flatpak and source builds for
Protocol 6 hardware (Vulkan Video, VA-API, NVDEC/CUDA via runtime-loaded
`libnvcuvid.so.1`, V4L2-M2M) and software video decoding
(`src/source/screen/ScreenVideoDecoder.*`). Only LGPL decoder APIs are used and
every codec is runtime-probed before advertising; zero GPL codecs or
GPL-licensed FFmpeg components are built or required. Native low-latency audio
also optionally resolves `libpipewire-0.3.so.0` (MIT) at run time via `dlopen`
with zero link-time dependency, falling back to SDL2.

### OpenH264

Cisco OpenH264 2.6.0. SPDX `BSD-2-Clause`. Upstream:
<https://github.com/cisco/openh264>.

Built from its hash-pinned release tarball (`scripts/build-openh264.sh`) and
bundled as a shared library in the AppImage (`DISH_USE_FFMPEG=OFF`,
`DISH_USE_OPENH264=ON`) for software H.264 decoding with zero bundled FFmpeg
and zero GPL codecs. In the AppImage, Dish also optionally probes host
GStreamer 1.0 hardware video decoders (`libgstreamer-1.0.so.0`,
`libgstapp-1.0.so.0`, `libgstvideo-1.0.so.0`, `LGPL-2.1-or-later`) via runtime
`dlopen` with zero link-time dependency, falling back to OpenH264 whenever
host hardware decode plugins are unavailable.

```
Copyright (c) 2013, Cisco Systems
All rights reserved.

Redistribution and use in source and binary forms, with or without modification,
are permitted provided that the following conditions are met:

* Redistributions of source code must retain the above copyright notice, this
  list of conditions and the following disclaimer.

* Redistributions in binary form must reproduce the above copyright notice, this
  list of conditions and the following disclaimer in the documentation and/or
  other materials provided with the distribution.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND
ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR
ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
(INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON
ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

## 4. Catch2

Catch2 v3.16.1 (the fallback pin; CI's distribution package is older). SPDX `BSL-1.0`. Upstream: <https://github.com/catchorg/Catch2>.

**Test-only. Not linked into `dish`.** It
is resolved by `tests/CMakeLists.txt` through `find_package(Catch2 3)` with a
`FetchContent` fallback pinned to the v3.16.1 release commit, and it links only into the
`DishTests` executable, which is built when `DISH_BUILD_TESTS=ON` and is switched
off for the release configuration.

It is listed here because it appears in the in-app licenses manifest. Someone
redistributing the application binary has no Catch2 obligation.

---

## 6. Reused facts, not reused code

Three places in this repository reuse published device-protocol facts. No
third-party source is compiled in any of them, and the values were remapped onto
this project's own decoders.

### SDL default motion scaling

`switchGyroToWire` and `switchAccelToWire` in
[`src/core/input/UsbReportParsers.h`](src/core/input/UsbReportParsers.h) follow
SDL's default IMU scaling for controllers whose factory calibration this project
does not read: gyro raw divided by 14.2842 to get degrees per second, accel raw
divided by 4096 to get g. In the source those appear pre-multiplied into the wire
scale as the divisors 28568 and 16384. That is reuse of two constants. SDL's zlib
notice is reproduced in [section 3](#sdl2), and SDL is a linked dependency of this
project in any case.

### Linux kernel HID drivers

The per-model input-report byte layouts in the same header, for DualShock 4,
DualSense and Switch Pro, follow the layouts documented in the upstream Linux
kernel HID drivers `drivers/hid/hid-playstation.c` and `drivers/hid/hid-nintendo.c`,
and so do the OUT report layouts in
[`src/core/input/UsbOutputReports.h`](src/core/input/UsbOutputReports.h), the
DualSense's rule for its rumble mode among them (feature version 2.21 read from
report 0x20, and every DualSense Edge). Only offsets, flag values and field
meanings were used. The Linux kernel is licensed `GPL-2.0-only`; upstream is
<https://github.com/torvalds/linux>. No kernel code is compiled into this
project.

The dish-android repository carries the same attribution for the parsers these
were mirrored from.

### SDL's 2026 Steam Controller driver

The 2026 Steam Controller's report ids and layouts, button bits, settings
message and setting numbers, sensor axes and scales, charge states, dongle
interface numbers, haptic rumble report and its 3 s and 40 ms resend periods, in
[`src/core/input/UsbReportParsers.h`](src/core/input/UsbReportParsers.h),
[`src/core/input/UsbOutputReports.h`](src/core/input/UsbOutputReports.h) and
[`src/core/input/OutputCadence.h`](src/core/input/OutputCadence.h), follow SDL's
HIDAPI driver `src/joystick/hidapi/SDL_hidapi_steam_triton.c` and the Valve
headers it reads, `src/joystick/hidapi/steam/controller_structs.h` and
`controller_constants.h`. Only offsets, values and their meanings were used,
restated in this project's own decoders and builders; no SDL source is compiled
in. The driver carries SDL's zlib notice, reproduced in [section 3](#sdl2). The
2015 receiver's slot interfaces (1 to 4) and the request that asks a slot what it
holds (`ID_DONGLE_GET_WIRELESS_STATE`) follow SDL's 2015 driver,
`src/joystick/hidapi/SDL_hidapi_steam.c` (`HIDAPI_DriverSteam_IsSupportedDevice`,
`HIDAPI_DriverSteam_InitDevice`), and the Linux kernel's
`drivers/hid/hid-steam.c` (`steam_is_valve_interface`, `steam_get_conn_status`,
`GPL-2.0-or-later`), in the same way: interface numbers and a message id, no
code. The two Valve headers carry the same zlib text under Valve's copyright:

```
Copyright (C) 2020 Valve Corporation   (controller_structs.h)
Copyright (C) 2021 Valve Corporation   (controller_constants.h)
```

---

## 7. First-party artwork

The brand iconography under `resources/brand/` (the dish, satellite, bluetooth,
gear, pad and rail glyph families and their state variants),
`packaging/dish.svg` and `packaging/dish.png` are original TinkerNorth work,
shared with the sibling Dish clients. They are covered by this repository's
license and carry no third-party attribution.

---

## 8. ENet

The cgutman fork of ENet, SPDX `MIT`. Upstream:
<https://github.com/cgutman/enet>, vendored at commit
`4cde9cc3dcc5c30775a80da1de87f39f98672a31` (the commit Wolf and the Moonlight
ecosystem pin). Original ENet by Lee Salzman: <https://github.com/lsalzman/enet>.

The Moonlight control stream runs over this reliable-UDP library. The unmodified
upstream C sources live under [`third_party/enet/`](third_party/enet/) and are
compiled into `dish` as the static `dish_enet` library. Because the sources are
bundled and redistributed inside the binary, the MIT copyright and permission
notice ([`third_party/enet/LICENSE`](third_party/enet/LICENSE)) must travel with
any copy.

```
Copyright (c) 2002-2020 Lee Salzman

Permission is hereby granted, free of charge, to any person obtaining a copy of
this software and associated documentation files (the "Software"), to deal in
the Software without restriction ... THE SOFTWARE IS PROVIDED "AS IS".
```

The fork adds IPv4/IPv6 dual-stack support over upstream ENet; no local
modifications were made to the vendored sources.

---

## 9. OpenSSL libcrypto

OpenSSL, SPDX `Apache-2.0`. Upstream: <https://www.openssl.org/>.

The Moonlight-host support needs AES-128 (ECB and GCM), RSA sign/verify and
self-signed X.509 generation, primitives libsodium deliberately does not
provide, so `dish` links the system OpenSSL's `libcrypto` for them (only
`libcrypto`; the TLS client itself remains Qt Network's). Nothing is bundled:
this is your distribution's OpenSSL, and its notice travels with that package,
as it already does for the Qt build `Qt6::Network` runs against.

---

## 10. Wolf (Moonlight protocol reference)

Wolf, SPDX `MIT`. Upstream: <https://github.com/games-on-whales/wolf>.

**No Wolf source is compiled into `dish`.** Wolf is an MIT-licensed Moonlight
*host*; its protocol documentation and source were the reference for this
project's own Moonlight *client* implementation under `src/core/moonlight/` and
`src/source/moonlight/`. Adapted logic includes the control-packet AES-GCM IV
construction, the 5-phase PIN pairing algorithm, the CONTROLLER_* wire struct
layouts and the RTSP request/response shapes. These were re-implemented against
Dish's own architecture; the byte-exact test fixtures are derived from Wolf's
protocol docs and its published test vectors.

```
Copyright (c) 2021-2024 Games on Whales

Permission is hereby granted, free of charge ... THE SOFTWARE IS PROVIDED "AS IS".
```

Deliberately NOT consulted, to keep this LGPL-3.0 project clear of GPL-3.0
Moonlight code: moonlight-common-c, moonlight-qt, moonlight-android, Sunshine,
Apollo. Wolf's documentation and MIT source were sufficient.

## 11. Build, packaging and release tools

None of these is linked into `dish`. They build, check or sign it, and the
pins live in `scripts/tools.sh` or in the shared `_security.yml` and
`_release_harden.yml`, which `scripts/check-version-consistency.sh` holds to
these rows. One reaches users: the AppImage runtime is the executable header
of every AppImage.

| Tool | Version | SPDX | Role |
|---|---|---|---|
| AppImage type2-runtime | 20251108 | `MIT` | The AppImage's runtime, embedded in every AppImage by appimagetool. |
| appimagetool | 1.9.1 | `MIT` | Packs the AppDir into the AppImage and writes its `.zsync`. |
| linuxdeploy | 1-alpha-20251107-1 | `MIT` | Collects the AppImage's libraries. |
| linuxdeploy-plugin-qt | 1-alpha-20250213-1 | `MIT` | Collects Qt's plugins and QML modules for the AppImage. |
| Qt (official binaries via aqtinstall) | 6.12.1 | `LGPL-3.0-only` | CI's and the AppImage's Qt; section 2 covers its terms. |
| cosign | 3.1.4 | `Apache-2.0` | Signs every release file into a Sigstore bundle. |
| Syft | 1.57.2 | `Apache-2.0` | Writes the release SBOMs. |
| Grype | 0.122.1 | `Apache-2.0` | Scans the release files for known vulnerabilities. |
| OSV-Scanner | 2.7.1 | `Apache-2.0` | Scans the tree and the pinned sources on every pull request. |
| gitleaks | 8.30.1 | `MIT` | Scans the history for secrets on every pull request. |
| clang-format | 23.1.5 | `Apache-2.0 WITH LLVM-exception` | The formatter gate. |
| clang-tidy | 23.1.4 | `Apache-2.0 WITH LLVM-exception` | The lint gate. |

The AppImage runtime's notice (its `LICENSE`, MIT):

```
Copyright (c) 2004-23 probonopd
```

---

## Keeping this in sync

[`assets/licenses/licenses.json`](assets/licenses/licenses.json) is the manifest
the in-app Licenses screen renders, parsed by `src/UI/licenses/LicenseManifest.*`.
It is hand-authored, not generated. It lists Qt 6, SDL2, libsodium, Opus,
Catch2, ENet, OpenSSL libcrypto, sentry-native, libcurl, FFmpeg and OpenH264,
the same set as this file, with the same licenses. Two differences are worth
knowing about:

- The manifest lists Catch2, which is test-only and is not in the shipped
  binary. Showing it to a user is harmless but inaccurate.
- The versions it shows for Qt and SDL2 are the floors (`6.7+`, `2.24+`);
  sentry-native's is the pinned release. `scripts/check-version-consistency.sh`
  holds those three, and the matching rows of the summary table, to
  `CMakeLists.txt` and `scripts/tools.sh`.

When a dependency is added, changed or dropped, update
[`CMakeLists.txt`](CMakeLists.txt), the manifest, and this file together.

---

## Reporting an attribution problem

If something is missing, misattributed, or wrong here, open an issue or email
`security@tinkernorth.com`. See [`SECURITY.md`](SECURITY.md) for disclosure
handling and [`CONTRIBUTING.md`](CONTRIBUTING.md) for the license-header policy
applied to contributions.
