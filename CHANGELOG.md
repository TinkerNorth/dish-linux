# Changelog

All notable changes to the Dish Linux client are documented in this file. The
format is loosely based on
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the project follows
[Semantic Versioning](https://semver.org/spec/v2.0.0.html).

The version number has one source, `project(Dish VERSION ...)` in
[`CMakeLists.txt`](CMakeLists.txt), which becomes the `DISH_VERSION` compile
definition the in-app About surface and the update check read.

Cross-repo coordination: changes to the wire protocol or the pairing flow that
need matching updates in `satellite`, `dish-android`, `dish-windows` or
`dish-mac` are marked `[wire-coordinated]`. Releases tagged in lockstep across
the repos share a version number.

---

## [Unreleased]

### Added

- **Protocol 6 screen, sound and apps streaming (D-91 & D-94)** `[wire-coordinated]`:
  - Protocol 6 control plane (`kProtocolVersion = 6`, `host.screen`/`host.sound`,
    `hostFeatures.screen` negotiation, 4-byte `screenEpoch` in `HEARTBEAT`,
    `0x0018 SCREEN_STATE`, `/api/screen` sparse writes, `/api/screen/targets`,
    persisted per-PC `RememberedScreenGrant`).
  - Vector-verified pure C++20 media core (`GF(2^8)` Cauchy RS, sliding replay
    window, HKDF-SHA256 + AES-256-GCM/ChaCha20-Poly1305, 40-byte M7 `REPORT`,
    M6/M7 `DecoderLoad`, M8 `WindowedMinimum`, 5 ms Opus `SoundDecoder` with
    `REDUNDANT` recovery, `PlaybackBuffer`, and `ScreenDecisions`).
  - Raw POSIX UDP media socket (`AF41`, `IP_PMTUDISC_DO`, 4 MiB `SO_RCVBUF`,
    `recvmmsg`, `ppoll`+`eventfd`), all-GPU LGPL FFmpeg decoder priority ladder
    (Vulkan Video, VA-API with zero-copy DMA-BUF export, runtime-loaded
    NVDEC/CUDA, V4L2-M2M, LGPL CPU SW fallback), zero-copy Qt 6 QRhi
    `ScreenVideoItem` with precompiled BT.709 NV12/P010 `.qsb` shaders, 5 ms
    runtime-loaded PipeWire / SDL2 callback audio output with unplug handling,
    and sound-alone MPRIS2 (`PC sound` / `Dish`).
  - Dedicated desktop Play window (`ScreenPlayWindow`, D-94) separate from the
    main window: `1280 × 720` default clamped to 85% work area at 16:9 (`480 ×
    270` floor, Wayland size-only persistence), native compositor decorations,
    `F11` / double-click borderless fullscreen (`Escape` exits fullscreen only,
    never stops windowed), auto-hiding always-dark `PlayPill` with sentence-case
    menu (`Sound with the screen` / `Sound here`, tabular `Picture` figures,
    `Full screen` / `Exit full screen`, `Close app`, `Stop`), close-stops
    (`Alt+F4` / `Ctrl+W`), minimize keeps stream live while suspending display
    wake hold, and clean quit flush (`Ctrl+Q`).
  - Home `Play` cards (`PlayCard`, `AppTile`, including desktop `A34` `Showing
    here` with `Show window` raise), PC detail `Screen and sound` section,
    Linux `StatusNotifierItem` background sound-alone rows (`Sound on <PC>` and
    `Stop playing the sound`) with ended-out-of-sight queued toast delivery,
    per-toast `Undo` action channel for bindings made by playing, and Flatpak
    MPRIS2 (`org.mpris.MediaPlayer2.dish`) + PipeWire socket grants.

### Changed

- Add a binding stays beside the Home title while you scroll. Connections
  and Setup show the network search above the list, even with many saved PCs.
  Found on network appears with the first result.
- Home keeps paused bindings visible and shows unbound controllers and
  saved PCs with space for another binding. Each binding shows what travels
  in both directions, the slot, input and motion rates, and latency. Open
  a binding to edit it. Collapse session controls to save header space.
- Controller settings, including the light bar, take effect immediately.
  Connections shows each PC's active slots, live statistics and saved address.

- **The README's table of apps says where Dish for iOS is.** Its first
  release is an unsigned IPA on GitHub and is not on the App Store yet; the
  table said "Not yet released".

### Fixed

- The PC card now warns when Satellite reports a driver failure. Connections,
  PC details, the session list and Edit binding count only controllers
  Satellite has confirmed. Pending and refused bindings no longer fill slots.

- Home and the binding editor wait for Satellite to confirm each controller
  before showing success. If the PC refuses a binding, you can retry it
  without changing its settings or reconnecting the PC. Changing the
  emulation type back to Xbox now saves that choice.
- A game without cover art shows the right initials in every language (and `?`
  for a blank title), matching the shared monogram rules across all Dish
  clients.
- Dish reaches PCs on your local network directly (`QNetworkProxy::NoProxy`)
  instead of routing LAN connections through a system proxy; internet update
  and controller-database checks still follow the system proxy.
- Host lookups and Moonlight RTSP steps are bounded by explicit 5 s deadlines
  and a 64 KiB response cap, accepting a complete answer buffered at the
  deadline rather than timing out spuriously.
- "Needs pairing" is shown only for a PC that actually refused this device's
  credentials; a remembered PC without a stored key stays stably in "Found on
  network" (online or offline) and is never silently auto-reconnected.
- Saved Moonlight bindings persist across restarts by pad identity rather than
  connection-order `sdl:N` indices, so plugging controllers in a different
  order or adding another pad keeps every saved binding intact.
- Controller rumble motors and DualSense adaptive triggers stop cleanly through
  `OutputMailbox` ownership on quit, session end, unbind, host switch, and
  rumble-toggle-off across both Satellite and Moonlight, Standard and Direct.
- Session key material in `SatelliteClient` is wiped on destruction, and
  re-PUT renewals that repeat the active session key are refused so the
  ChaCha20 send counter never resets under a reused key.
- Truncated cover artwork (PNG, JPEG, WebP, GIF, BMP) and malformed duplicate
  `Content-Length` HTTP responses are rejected before reaching the disk cache.
- Wake-on-LAN now waits up to 90 s (D-116) for slow-booting PCs and can be
  cancelled from the Home Play card, PC details, or app library header.
- Unreadable or corrupt `QSettings` JSON blobs are no longer silently reset and
  overwritten on the next write; forgetting a Satellite or Moonlight PC now
  purges all per-PC settings, favorites, stream overrides, cached artwork, and
  offline app libraries in sync with `PRIVACY.md`.

- Renewing a connection while sending input no longer risks reusing a
  packet counter.

- A controller no longer waits when the microphone, or another controller,
  sends to the same PC at the same moment.

- A connected PC with no active controllers now reports an idle virtual
  controller bus. Dish still reports a missing driver or a closed bus with
  active controllers. Late replies from a previous connection can no longer
  overwrite the current session's driver status.

## [2.9.0] - 2026-12-01

The Linux packages that 2.8.1 shipped broken work again: the Arch package
starts, the DNF repository installs, and the .deb and the .rpm no longer
depend on one exact build of the distribution's Qt. Underneath, the client
moves to Qt 6.12.1 LTS, and every package the release publishes is now built,
installed and started on every pull request.

### Fixed

- **The Arch package carries a working AppImage.** makepkg stripped
  `/opt/dish/Dish.AppImage` as if it were a plain ELF binary, which cut the
  image off the runtime: the `dish-bin` 2.8.1 in the pacman repository holds a
  944 KB file where the release's AppImage is 53 MB, and it cannot start. The
  PKGBUILD now turns stripping off, and the pull-request lane that builds the
  package from the run's AppImage found it by comparing the installed file
  with the one packaged.
- **The DNF repository installs Dish.** Its `dish.repo` turns on `gpgcheck`,
  and the 2.8.1 .rpm was never signed, so `dnf install dish` from the
  repository refused 2.8.1 on every Fedora with "The package is not signed".
  The release now signs the .rpm with the repository key before it is
  published, so the downloadable file and the repository's copy are the same
  signed bytes, and the repository build signs anything still unsigned. Every
  pull request now installs Dish from freshly built APT and DNF repositories
  in clean Debian and Fedora containers and launches it.
- **The .deb and .rpm no longer pin one exact Qt build.** The QML's
  ahead-of-time C++ called a private Qt symbol, so 2.8.1's .deb required
  `qt6-declarative-private-abi (= 6.8.2)` and its .rpm
  `Qt_6.10_PRIVATE_API`; the next Debian Qt update would have made the .deb
  uninstallable, and on an up-to-date Fedora 44 the .rpm downgrades the
  system's Qt. The QML now ships as bytecode, so the packages need Qt's public
  interface only. The .deb installs on Debian 13 and Ubuntu 25.10 and 26.04,
  and the .rpm, built on Fedora 44, on Fedora 44 and 45.
- **The release verification recipe works.** `SECURITY.md` and
  `CONTRIBUTING.md` named `v`-prefixed tags and the wrong signing workflow, so
  following them failed on a good release; the commands now match the bare
  tags and `_release_harden.yml`, and were run against 2.8.1. The SLSA
  provenance, which `slsa-verifier` rejects because the generator is pinned by
  commit, is verified with `cosign verify-blob-attestation` naming that
  commit.

- **A crash cannot be made to write its backtrace into another file.** The
  crash handler opened `$XDG_STATE_HOME/dish/crash.log` by path from inside
  the signal handler and followed a link in its place, so anyone who could
  write that directory (one under a shared location such as `/tmp`, when
  `XDG_STATE_HOME` points there) could have a crash append to any file the
  user can write. The directory is now opened once at start-up and kept only
  if it is the user's own and nobody else can write it, and the handler opens
  the log relative to it and never through a link.

### Changed

- **Built with Qt 6.12.1, the current LTS.** CI and the AppImage move from
  Qt 6.10.3 (out of support since April) to 6.12.1. The 6.10.3 pin existed
  for a crash in Qt 6.9's compiled QML (QTBUG-142514); upstream's regression
  test for it passes on 6.12.1, which throws the same TypeError 6.10.3 does.
  The Flatpak moves to the KDE 6.11 runtime, the newest on Flathub.
- **SDL2 2.32.10** in the AppImage and the Flatpak (from 2.30.9), and **one
  SDL2 floor**: CMake now requires 2.24, the release that added the
  `SDL_GameControllerPath` the code reads, and the documents and the Licenses
  screen say the same. libsodium 1.0.22 in the Flatpak (from 1.0.20).
- **sentry-native 0.17.6** in release builds (from 0.16.3), sentry-cli 3.8.2 for
  the symbol uploads.
- **The .rpm is built and tested on Fedora 44.** Fedora 42 reached its end of
  life in May.
- **The Licenses screen names ENet and OpenSSL**, which every build carries;
  `THIRD_PARTY.md` now says what the AppImage and the Flatpak bundle.
- **A new README.** It follows the shape every Dish README now shares: what
  to download for each distribution and which releases each package installs
  on, four steps to a working controller, the Moonlight host path, the
  permissions the udev rule gives, and the three things that can leave the
  computer, with a line for anyone still on 2.8.1. The old one said protocol
  version 1 and that Dish talks to no TinkerNorth server. Its tray, suspend
  and lid sections moved to `docs/PACKAGING.md`, the build requirements, the
  language pick and the manual checklist to `CONTRIBUTING.md`.

### Build and CI

- Every pin lives in `scripts/tools.sh`, and
  `scripts/check-version-consistency.sh` (run by `version-consistency.yml` and
  first by `scripts/ci-local.sh`) fails a change that moves a copy without its
  source: the version, the Qt and SDL2 floors, the Qt, SDL2, sentry-native and
  KDE runtime pins, the container images, clang-format and the protocol
  number. It also holds `README.md` to the tree: every relative link
  resolves, every version it names is the project's or the Qt pin, the Qt
  floor, the Debian and Fedora it says the packages are built on and the
  AppImage's glibc match their sources, and the blocks every Dish README
  shares match the canonical copy in `tests/fixtures/readme-family/` word
  for word.
- One build path: every CI gate is a script under `scripts/` that
  `scripts/ci-local.sh` runs too, and `scripts/package-in-container.sh` runs
  the .deb, .rpm, Arch and repository lanes locally in CI's containers. The
  `scripts/ci_local.sh` forwarder is gone; `--no-tidy` is now `--quick`.
- The APT, DNF and pacman repositories, the `dish-bin` package, the AppImage
  and the Flatpak are built on every pull request, so a tag is not the first
  time any of them runs. The repositories are signed with a throwaway key and
  read back; nothing is published.
- linuxdeploy, its Qt plugin, appimagetool and the AppImage runtime are fetched
  at numbered releases and fail on a SHA-256 mismatch, instead of `continuous`
  with a warning. The AppImage's smoke test now also requires the controller
  database line.
- The security gates and the release hardening are the fleet's shared
  `_security.yml` and `_release_harden.yml`, byte-identical in every
  repository, with the shared `check-action-pins.sh`, `osv-scan.sh` and
  `security-allowlist.py` that `scripts/ci-local.sh` runs too. OSV-Scanner
  2.7.1 now scans the sources this tree builds (ENet, SDL2, libsodium,
  sentry-native, Catch2) by upstream commit through `scripts/osv-lockfile.sh`;
  before, it found no packages and passed. Releases are signed with cosign
  3.1.4 into one `<file>.sigstore.json` bundle per file instead of a `.sig`
  and a `.crt`, scanned with Grype 0.122.1 and described by Syft 1.57.2, and
  every pull request runs the hardening in dry-run mode on its own packages.
- The Catch2 fallback moves to v3.16.1, and the coverage lane builds against
  it. The AppImage build resolves the app's own QML module for linuxdeploy's
  scanner and fails on any linuxdeploy error.
- The Sentry symbol uploads and the Sentry release are strict: a failed
  upload or release association fails the release (without the Sentry secrets
  the steps skip, as in a fork).
- The pull-request .deb, .rpm and AppImage lanes build with a DSN that
  resolves nowhere, so they install, launch and describe the binary a release
  ships, with the Sentry SDK (and, in the AppImage, libcurl) linked in;
  `scripts/check-sentry-linked.sh` fails a lane whose binary lacks it. That
  lane found the AppImage's components SBOM leaving sentry-native out of the
  AppImage even when it was linked (`nm` saw no symbol); it now looks for the
  SDK's user agent string.
- `packaging/repo/sign-rpm.sh` runs the gpg that holds the key: Ubuntu's rpm
  names `/usr/bin/gpg2`, which only the gnupg2 package installs, so signing
  worked on the runner image and failed in a plain Ubuntu 24.04.
- Code scanning holds first-party code only. The vendored ENet is built
  before CodeQL starts tracing, and OSV-Scanner watches it. The moc output
  compiles into the client's own target, so it is analysed, and its results
  (16 of the 40 alerts the first uploads raised) are dropped before the
  upload by `scripts/filter-sarif.py`, the filter the fleet shares, which
  reads `.github/codeql/codeql-config.yml`.
  `scripts/check-version-consistency.sh` holds that list to the build
  directory and nothing else. Dependency review runs on every pull request.
- clang-tidy is pinned at 23.1.4, and no bitwise operator in the code takes a
  signed operand any more (its `bugprone-signed-bitwise` check found 481
  sites): bytes and half-words widen through `src/core/Bits.h`, the helpers
  Dish for Windows shares, before any shift or mask. A differential run of the
  old and new code over the decoders, the button map, the HID descriptor
  parser, the output reports and the Moonlight encoders found no change in
  behaviour.
- The release's bill of materials names what the packages carry: Qt, SDL2,
  libsodium, Opus, OpenSSL, libcurl, sentry-native, ENet and Inter, at the
  versions each package bundles, from the build rather than from what Syft can
  see inside a package.
- CodeQL blocks and uploads its results. Containers are pinned to release
  tags, every checkout drops its credentials, the release tag pattern is
  `[0-9]*.[0-9]*.[0-9]*`, and clang-format moves to 23.1.5 (no source change).

## [2.8.1] - 2026-11-23

2.8.0 was tagged and never published: the release's Fedora package check read
an empty log, because Fedora's Qt writes to the journal when stderr is not a
terminal, and refused the build. 2.8.1 is that same code as the fixed pipeline
builds it, and the pull request checks now build, install and start the `.rpm`
as they do the `.deb`.

### Added

- **The fleet's controller database, bundled and kept current.** Dish ships
  dbVersion 1 of the controller database the whole fleet now shares
  (`dish.tinkernorth.com/controllers/v1/`, 272 controllers) as a Qt resource,
  checked against its own manifest at every start. About ten seconds after
  launch and every six hours while it runs, Dish asks for the manifest with
  `If-None-Match`; only a newer version is downloaded, each file checked
  against its SHA-256 and size, parsed, checked for schema 1 and then swapped
  in atomically under `~/.local/share/TinkerNorth/Dish/controllers/v1/`. Any
  failure keeps the list in force. A newer list applies to a controller at
  its next attach. A later list is taken as this build can read it: a
  strings file for a language the build does not ship is left out rather
  than refusing the list, and a record that uses a word this build does not
  know stays in the list, inert, so the bundled record for that controller
  stays in force. The log says at start which list was bundled and which is
  in force, and the package checks refuse a build that lost its bundled list.
- **Settings: "Check for controller updates automatically"** (on by default,
  the Flatpak included) and **"Check now"**, which is disabled while the
  switch is off. With the switch off, no request for the list leaves the
  machine. The request carries no identifier, no query and Qt's default
  `User-Agent`, and `Accept-Language: *` instead of the system's languages;
  the update check sends the same fixed `Accept-Language`. A check whose
  answer is not 200 or 304 (the list not published yet, a timeout, a busy
  server) is "could not reach dish.tinkernorth.com", never "the download did
  not verify", which is kept for bytes that arrived and failed their check.
  Settings shows the last check's result beside its time, as Diagnostics
  does.
- **Each controller's record on the Diagnostics card.** The record it matched,
  its name from the database's strings in your language (English where a
  language has none), a chip for its verification state (Verified, Layout
  guessed, Flagged), and any open issue for this transport on this PC model
  and kernel, with its title and text.
- **A served record drives how a Direct pad decodes.** The gateway that first
  enumerates a pad resolves its model once, at attach: the compiled tables
  first, then the database row in force for its id, then the vendor
  fallback. The model (family, button order, whether it goes Direct by
  itself, a receiver's slots, extended buttons, Steam trackpads, whether
  releasing it brings back a framework gamepad) is pinned on the pad's
  record, and the capability solve, the claim, the read loop, the
  output worker, the health judgement and the SDL path's effect builders all
  read it, so a newer list applies at a pad's next attach and never under a
  pad in use. The record's init kind and output route are read but drive
  nothing: a pad's init and its write route follow its family, which is right
  for every family the desktops run. A row that needs a family or op this
  build lacks leaves the bundled row for its id in force; a `flagged` row
  gives way to a bundled one too. The resolver is an immutable snapshot of the active and bundled
  catalogs that the app swaps whole when the list changes.
- **Hardware check at attach.** On the Direct path the record's `expect` is
  compared with the claimed interface's endpoints as sysfs lists them, as
  dish-android does, and each mismatch is a Diagnostics row and a line in the
  diagnostics file.
- **The pad's hardware in the file.** A Direct pad's `hardware` gains its
  `bcdDevice`, every USB interface (number, alternate setting, class,
  subclass, protocol) with its endpoints (address, type, packet size,
  interval), parsed from sysfs's `descriptors`, and `descriptorSha256`, the
  SHA-256 of those raw descriptors as the bus delivered them (the device
  descriptor, then every configuration), which dish-android's
  `getRawDescriptors()` gives byte for byte. Never its serial number.
- **Capture this controller.** For a pad Dish reads directly, Report a
  problem can capture it: the read loop keeps its next twenty input reports
  with their arrival times, in slots fixed with the claim, then disarms
  itself, and the file's `capture` (format `usb-descriptors-v1`) carries them
  with the hex of the pad's 18-byte device descriptor and of every
  configuration, its manufacturer and product strings by role
  (`{ "manufacturer", "product" }`, never the serial number) and its report
  descriptor (`source: os`: sysfs serves the kernel's copy, after the HID
  driver's `report_fixup`). Only the capture of the controller the report
  names enters the file.
- **`usbHost` measured.** `device.usbHost` is `true` when Linux lists a root
  hub `usbN` under `/sys/bus/usb/devices`, `false` when it lists none, `null`
  when that directory cannot be read.
- **"Last write" on a Direct controller's card**: the route, the report id,
  whether the pad took it and the kernel's `errno` name when it did not,
  recorded by the claim's output worker without a lock or an allocation.
- **"Did it work?" after every test** in the controller inspector. The
  answer is kept per controller as `worked` or `didNotWork`, the last twenty,
  for this run, and the last one shows on the inspector and the Diagnostics
  card.
- **A "Controller database" card on Diagnostics**: the bundled and active
  versions, where the active one came from, the last check's time and
  result, and "Check now".
- **Report a problem and Ask a question.** The Diagnostics page's way to
  support is now a report: pick what it is about (controller not recognised,
  no rumble or feedback, connection or latency, audio, something else, or a
  question), write what happened and what you expected, and name the
  controller it concerns (an attached one is picked for you). The page says
  in plain words what the file will hold and what it never holds, *Preview
  file* shows the file itself, and *Continue in your mail app* writes
  `dish-diagnostics-dish-linux-<yyyyMMdd-HHmmss>.json` (the fleet's
  `dish-diagnostics.v1` shape) under `~/.local/share/TinkerNorth/Dish/diagnostics/`
  and runs `xdg-email --attach <file> --subject <s> --body <b>
  support@tinkernorth.com`, subject `Dish support: <category> · Dish for
  Linux <version> on <PC model>` (the prefix stays English so the mailbox can
  sort on it), your words first and the Diagnostics summary after.
  `xdg-email` attaches the file for Thunderbird only and hands other mail apps
  the message without it, so the file manager shows the file's folder after
  every hand-off, and the page names the file the mail should carry; where
  `xdg-email` is missing or no mail app takes it, a `mailto:` link opens and
  the folder opens the same way. The `.deb` recommends and the `.rpm`
  suggests `xdg-utils`. *Save diagnostics* writes the same file without a
  report. Nothing is sent until you click Send.
- **Both ends of every host in the file.** While the report page is open,
  each live Satellite of 2.3.0 or later is asked for its own account of the
  session (`GET /api/connections/{id}/diagnostics`, over the session's pinned
  HTTPS and proof, two seconds at most) and the answer is embedded with that
  name and address of every host the file lists replaced by that host's
  alias wherever they appear, in every snapshot and every log line, keys
  included, never inside a longer word or number; a host's name and its
  address are one alias. An
  older Satellite, told by the version its capabilities reported, is not
  asked: the file carries what Dish already fetched from it and says
  `olderSatellite`; one that cannot answer says `offline`, `timeout`,
  `unauthorized`, `unknownConnection` or `badReply`. A paired Moonlight host
  is listed too, with the version its serverinfo gave. Every host also
  carries Dish's own view of the session: each controller slot (record, type
  asked for and applied, backend, apply result, touchpad mode), the last
  heartbeat ack, the round-trip percentiles and how many messages of each
  kind went each way.
- **Every controller path, input and output.** Each controller in the file
  carries its input frames, rate and last report, and per output lane
  (rumble, light bar, player lights, trigger effects, mute lamp) how many
  reached it, where they went (`directUsb`, `framework`, `none`) and the last
  value with its time; its speaker and haptics streams' state; and for a
  Bluetooth pad whether the link is classic or low energy, never its address:
  classic when the kernel's HIDP made its HID device under an HCI connection,
  and for a device BlueZ made through uhid, whichever HID service BlueZ's
  `org.bluez.Device1.UUIDs` lists for the address in its `HID_UNIQ` (0x1124
  classic, 0x1812 low energy, both or neither not known). BlueZ 5.73 and later
  hand classic pads to uhid too, so uhid alone no longer means low energy.
- **The PC's battery, power profile and thermal state** in the file: the
  system battery from `/sys/class/power_supply`, power saving from
  `/sys/firmware/acpi/platform_profile`, and `nominal` / `fair` / `serious` /
  `critical` from the thermal zones' trip points. Wi-Fi facts are not read
  (`tests/PARITY.md`).
- The file never holds pairing keys, certificate fingerprints, IP addresses,
  Bluetooth addresses, Wi-Fi names, the names of your PCs and devices or the
  machine's host name: hosts appear as "Host 1", "Host 2", and the PC is
  named by its firmware's model, or "Linux PC". In the Flatpak the
  distribution is the host's, from `/run/host/os-release`, not the KDE
  runtime's.
- **The controller inspector tests every item a controller's path carries**
  (dish-website `docs/diagnostics-bundle.md`, "The bench"), from Dish alone
  with no host in the loop, at the strengths and times every client uses:
  rumble and trigger rumble (48000 for 400 ms), the light bar (red, green,
  blue, 400 ms each), the player LEDs (each in turn, 400 ms each), the
  adaptive triggers (full rigid resistance for 2 s), the mic lamp (on, or
  pulsing, for 2 s), the speaker's test tone and the same tone on the HD
  haptics (660 Hz then 880 Hz, 800 ms), the microphone's level (live, up to
  8 s) and the two stick tests. A row shows only where the path carries its
  item, and a test runs only there (the haptics tone only where the pad's
  haptics lane is), by the same answer the game's own writes pass; `tests/PARITY.md` §5b
  says why each missing one cannot be carried. Trigger rumble rides SDL alone
  (`SDL_GameControllerRumbleTriggers`, where `SDL_GameControllerHasRumbleTriggers`
  says the driver drives the motors). The tone and the microphone open the
  pad's own audio endpoint for the test and close it after; nothing is sent.
- **A test gives back what it borrowed.** The light bar, player LEDs,
  adaptive triggers and mic lamp go back to what the game last sent when a
  test ends, or dark and off where the game never set them, and a value the
  game sends during the test is held until the test ends instead of being
  written over it. The other surfaces keep following the game. A test's own
  writes are not counted in the file's output lanes, so a rumble test never
  reads as the host's rumble; a game's value held back during a test is
  counted when it arrives. A stick test's end never cuts short another test
  started meanwhile, and a test still holding a surface at quit gives it back
  before the pads close.
- After every test the inspector asks "Did it work?" once; the answer is kept
  under the test's contract name (`triggerRumble.left`, `lightbar.cycle`,
  `stick.drift`, ...) with the time the test ended, and rides in the file.

### Changed

- **PRIVACY.md** gains "Controller database updates" (2.5) and "Report a
  problem" (2.6), which describes your own words in the report and the
  Satellite connection snapshot, what each holds and never holds, the
  question to BlueZ (asked on this PC, over the system D-Bus), the USB host
  fact, the pad's descriptors and a controller you capture. The update check
  is described as on by default everywhere but the Flatpak, where it starts
  off, in the summary, in 2.1, in 2.4, in Settings and in the metainfo. Its
  effective date moves to 2026-11-20.
- **PRIVACY.md** now describes what the app does with a controller as the code does it: it writes
  the player lights, adaptive-trigger effects and the mute lamp as well as rumble and the light bar,
  in USB-direct mode too; a DualSense's or DualShock 4's own speaker plays what the PC sends, and
  its own microphone is opened only with that controller's Microphone switch on, streaming and not
  muted; the gamepad stream's list names those frames; and the inspector's tests, the microphone
  test among them, are described. The sentence that the app does not access the microphone is
  replaced: the only microphone it ever opens is a controller's own.
- **Direct by itself for the verified pads the list names.** The thirteen
  third-party DualShock 4 pads dbVersion 1 marks verified with the rule
  `auto` (Hori, Nacon, Razer and others) now go Direct without a pick and
  decode as a DualShock 4; the 51 ids the list runs that the compiled tables
  lack decode by their record's family, and `054c:05c5`, an imported record
  with the rule `optIn`, waits for a pick where the Sony fast lane claimed it
  before. `packaging/udev/70-dish-hidraw.rules` grants the 47 of those ids no
  vendor line already covered, and a test holds the rules to every bundled
  record the Direct path runs.

### Fixed

- **A pad SDL has no mapping for now rumbles.** A controller SDL opens as a
  raw joystick reported rumble to the host and was offered the bench's rumble
  tests, but its output was never applied, so neither the game's rumble nor
  the bench's reached it. Its rumble now goes out through the joystick's own
  handle (`SDL_JoystickRumble`). Rumble is all such a pad claims, so nothing
  else is ever written to it.

### Notes

- Hot path (the raw joystick's rumble): the SDL thread now drains a raw
  joystick's output mailbox each pump cycle, as it does a game controller's,
  and picks the pad's handle by a switch on the kind already in its record;
  no lock, no allocation and no extra lookup per command.
- Hot path (the bench): each light-bar, player-LED, trigger-effect and
  mic-lamp message a session's receive thread, a Moonlight control thread or
  the GUI's mute lamp routes now passes its slot's surface ledger first: the
  senders' turn flag (a compare-and-swap that yields only when two senders of
  one pad meet), a generation bumped around about five sequentially
  consistent word stores, and one load of the test's hold bits. No
  `TrackedMutex`, no allocation, and the ledger's readers never hold a sender
  up. The SDL output mailbox gains a trigger-rumble kind; its fields are
  reordered so its state still copies as five words.
- The compiled Direct tables (`kKnownModels`, and the five Sony products the
  parser is chosen for by id) stay, and a test requires every row to match
  its database record; they answer first. Every other id, the Nintendo,
  8BitDo and other Sony ids the build reads by vendor rule included, is
  decided by the served row for it at its next attach, behind the probe;
  dbVersion 1 changes 48 such ids, all database-only third-party DualShock 4
  and DualSense pads plus `054c:05c5`.
- Hot path: the session counts each message kind it sends and receives with
  relaxed atomics. The router records each pad's output lane on every rumble,
  light-bar, player-LED, trigger-effect and mic-lamp message it routes: one `system_clock::now()` read and three relaxed atomic
  operations. A Direct pad's output worker records a verdict after every
  write: one clock read, one seqlock write of the verdict, and the report
  writer's store of the call's `errno` (or of 0). No thread on the input, USB,
  receive or mic path takes a new lock or allocates. A Direct
  pad's read loop now loads one word per report that holds both its running
  flag and the capture's armed flag (relaxed, where it was a sequentially
  consistent load of the running flag alone), and a report is copied only
  while a capture is armed. The SDL path's effect builders read the family
  pinned at attach instead of looking it up per output command. A pad's
  model is resolved at attach only: on the SDL thread that is one acquire
  load of the resolver's snapshot pointer, no lock.
- No wire change. The snapshot route is a new REST call to Satellite 2.3.0.
- Hand port of dish-windows#138.

## [2.7.1] - 2026-11-19

### Fixed

- **A controller's microphone, speaker and haptics are promised to the
  satellite only when this computer will carry them.** Dish told the satellite
  it would play a DualSense's haptics as audio whenever the controller's sound
  output had four channels and its speaker switch was on, and the same for the
  speaker and the microphone, but it opened the voice, or the microphone, only
  once the satellite had also said it carries that direction, and never for an
  endpoint the audio stack refused to open. The satellite trusts the promise:
  for the haptics lane it sends the game's haptics as audio instead of turning
  them into rumble, so in that gap a game's haptics went silent while every
  screen said all was well. The promise now follows the same rule as the
  voices: the controller's audio function, its switch, the satellite's own
  word on the direction as Dish last read it, and an endpoint this computer
  actually opened. An endpoint the audio stack refuses takes its lane off the
  promise, and Dish does not ask that endpoint again, until the controller is
  plugged in again or the endpoint changes; the satellite turns the haptics
  into rumble meanwhile. A session's opening request carries no audio promise
  until that session's probe has answered, so a direction the satellite
  switched off between sessions is never promised, and one it switched on
  reaches a connected Dish at its next session, as it did for the voices
  before.

## [2.7.0] - 2026-11-15

### Added

- **The controller inspector shows a controller's extra buttons.** Its live
  input now names a back paddle, the Misc 1 button (a Switch Pro Controller's
  Capture, the new Steam Controller's "..."), a trackpad or trigger click and a
  stick or grip touch as you press them, next to the usual buttons. A right
  click and a turn of the scroll wheel show under the touchpad, for the Mouse
  pick of a Steam Controller's trackpads once this client offers it. Before,
  the inspector showed only the buttons an Xbox controller has.
- **A Steam Controller picks what its trackpads are.** A Steam Controller's card
  gets a Trackpads pick: Right stick (the 2015 model's right trackpad stays the
  right stick, as before), Touchpad (both trackpads on the emulated
  controller's touch surface, the left on its left half and the right on its
  right half) or Off. The 2015 model starts on Right stick; the 2026 model,
  which has a real right stick, starts on Touchpad when the emulated
  controller has a touch surface and Off otherwise. A trackpad click goes where
  the pick puts the trackpad, and nowhere twice; a click nothing uses reaches
  the host as an extra button on protocol 4. A Mouse pick (right trackpad as
  the pointer and left button, left trackpad as the wheel and right button) is
  built and tested but offered only once this client routes a pad as the
  host's mouse, which it does not yet. Not tried on a real Steam Controller.
- **DualSense Edge as a controller type.** A Satellite that offers it can be
  asked to plug in a DualSense Edge: a DualSense whose two back buttons and two
  Fn buttons are the extra buttons a controller sends on protocol 4, so a Steam
  Controller's back buttons or a real Edge's reach the game. It sits last in the
  list and Dish never picks it on its own; a real DualSense Edge is the one
  controller it is suggested for.
- **A controller's extra buttons reach the host.** On a Satellite that speaks
  protocol 4, a Steam Controller on USB direct sends its back buttons: the 2015
  model's two grips, its trigger clicks and a click on its left trackpad while a
  finger rests on it; the 2026 model's four back paddles, its "..." button, its
  trackpad and trigger clicks and its stick and grip touches. A DualSense Edge on
  USB direct sends its two back buttons and two Fn buttons, a Switch Pro
  Controller its Capture button, and a controller read through SDL sends the
  paddles and extra button SDL's own mapping names (the Steam Deck's own back buttons and quick-access button among them). What
  the host makes of them is up to the controller type Dish emulates there, which
  the next updates extend. Not tried on a real Steam Controller or DualSense
  Edge yet.
- **Room on the wire for a controller's extra buttons.** `[wire-coordinated]`
  Protocol 4. Dish now speaks Satellite protocol 4: on a connection that
  settled on it, every controller report carries a second word for the buttons
  an Xbox pad does not have (back paddles, the Steam Controller's "..." button,
  trackpad and trigger clicks, the capacitive touches), and a controller that
  sources them says so in its capabilities. This update adds the word and the
  claim; the controllers that fill it follow. An older Satellite keeps working
  at protocol 3 and sees exactly what it saw before.
- **The 2026 Steam Controller over USB direct, not yet tried on a real one.**
  The wired controller (`28DE:1302`) and its two wireless dongles (`28DE:1304`,
  `28DE:1305`) can be taken over on the direct path, ported from SDL's driver
  for the pad: Dish switches off its keyboard-and-mouse mode and turns on its
  motion sensors, sends that again every 3 seconds because the controller's
  firmware turns the mode back on otherwise, and reads the sticks, triggers,
  buttons, motion and battery. Rumble from the host drives the controller's
  haptics, repeated while it runs because the controller stops it on its own.
  Letting go of the controller turns its keyboard-and-mouse mode back on. Like
  the 2015 Steam Controller it is never taken over automatically, only when you
  pick direct on its card. Its trackpads follow its Trackpads pick, and its
  back paddles and quick-access button reach the host as extra buttons on
  protocol 4.

### Changed

- **A host is sent the lower of the controller's battery and the PC's.** When
  two batteries compete, the controller's own and the PC's, the lower one is
  what the host sees, on every path and on a Moonlight host too. A controller
  on a cable that reports its own charge (a DualSense or DualShock 4 over USB,
  a Switch Pro) used to send only the PC's battery, and a controller read
  through SDL sent its own level even when the laptop's was lower. A
  controller with no charge reading of its own still sends the PC's battery.
  The controller card keeps showing the controller's own charge.

### Fixed

- **Pairing with a satellite one protocol version behind works again.** The
  pair offered this build's protocol version and nothing else, so a satellite
  that speaks only an older one answered every pairing attempt, from a first
  connect, the PIN sheet and an approval request alike, with "different
  protocol versions", while a session on a key already held negotiated down
  without trouble. The pair now re-offers the version the satellite named, as
  the session does and as the other Dish clients do, and the session that
  follows starts at that version. A satellite with no version in common still
  says which end must update.
- **The pairing sheet says when it cannot reach a satellite at a refused
  address.** Dish never sends a PIN to a satellite whose address is not on this
  network or is an IPv6 address. When it refused one, only the error notice
  said why; the sheet itself showed nothing. It now marks the PIN field and
  says it couldn't reach the satellite, as it does when a satellite does not
  answer, and as dish-windows does.
- **The privacy policy names the computer's own battery.** Since a
  controller reports the lower of its battery and the computer's, Dish reads
  this computer's battery level and charging state from
  `/sys/class/power_supply` and sends it to the bound satellite; the policy
  listed only the controller's readings. It now lists both.
- **Two of the same controller on USB direct are two controllers, not yet tried
  with two real ones.** Two devices of one model plugged in at once (two
  DualSense controllers, two Steam Controller receivers) shared one entry: only
  one of them was taken over on the direct path, and the claim opened whichever
  matching device the system listed first, which was not always the one meant.
  Each device is now tracked and claimed on its own, told apart by the USB port
  it is plugged into, so unplugging one leaves the other's controllers where
  they were, and a pad that fails to claim keeps only itself off the direct
  path. The first device of a model keeps the card it always had, so its binding
  and saved settings carry over; a second one gets a card of its own. The
  direct-path pick is still one per model.

- **The update check's network tests no longer fail now and then under
  ThreadSanitizer.** A manifest fetch left the code that watched its reply
  attached until the reply was deleted, and Qt's network thread, tearing down
  its own side of the same request at that moment, could be the one to free it.
  Qt orders that with a lock ThreadSanitizer cannot see, so the sanitizer job
  reported a race that was not there, in about one run in forty. A fetch now
  lets go of its reply on its own thread as soon as it answers.

- **The seqlock race test no longer depends on its reader ever finding a gap
  between writes.** Its writer rewrote the value in a loop that never paused
  and the test asserted that at least one of 200,000 reads had landed; a read
  slower than one write cycle (a Debug build on a busy runner) overlaps a
  write every time, so the gcc Debug lane failed with `accepted > 0` while the
  seqlock was right to refuse each of those reads. The writer still runs free,
  but holds off once the reader has failed 64 reads in a row, until one lands;
  the reader decides when the race ends (at least 200,000 reads, 1,000 of them
  landed, and the writer's 1,000th value seen). The torn-read check is as
  strong as before: a seqlock mutated to accept every read fails it.
- **The route-table test that republishes under a reporting thread no longer
  depends on when that thread starts.** It republished a fixed three hundred
  times and then asserted that a report had been routed, which assumed the
  reporting thread had started by then; on a loaded CI runner it had not, and
  the test failed in Release with nothing wrong in the code. The reporter now
  counts its reports and the republishing keeps going until a thousand of them
  have landed under it, and the report the test asserts on is sent after the
  storm, under a table it has just published.

- **Every controller on a Steam Controller wireless receiver reads on USB
  direct, each as a controller of its own, not yet tried on a real receiver.** A
  receiver serves up to four paired controllers, the 2015 one (`28DE:1142`) and
  both 2026 ones alike, but USB direct read one controller per model: only the
  one on the first slot the system listed reached the host, the others read
  nothing, and a first slot with no controller on it kept the claim and stayed
  silent. Picking direct on the receiver now reads every slot. Each controller
  gets its own card and its own satellite or Moonlight binding, shows up when it
  is switched on, leaves when it is switched off and comes back on the same
  card. While none is switched on, the receiver's card says Dish is reading it
  and waits for one. A controller just paired to the receiver counts as
  connected, as it does for SDL. The receiver's own card is where direct is
  picked and carries no binding; each controller's card does. A controller
  switched off and on again shows its battery level again at once, unchanged or
  not. A controller's input no longer pauses while Dish sends it its settings,
  which now go beside the input rather than in its way. Unplugging the receiver
  no longer freezes the window for a moment per controller.
- **Rumble on a DualSense in USB direct mode asks the pad the way its own
  driver does.** Dish set only the "compatible vibration" flag. The Linux
  driver and SDL also switch the pad from audio haptics to classic rumble in
  the same report and, from firmware feature version 2.21 and on every
  DualSense Edge, use the revised rumble mode instead. Dish now reads the
  pad's firmware version once when it takes the pad over and sets the flags
  the kernel does; a pad whose version cannot be read keeps the original mode,
  the one every firmware has.

## [2.6.0] - 2026-11-02

### Changed

- **Pads are read every half millisecond, and each change goes out once.**
  While a controller is plugged in, Dish reads it every 0.5 ms, waking at an
  exact deadline, instead of on SDL's 1 ms sleep. A stick moved diagonally
  sends one packet instead of two, and a report that changed nothing sends
  none.
- **Nothing on the input or feedback path waits for anything else.** Sending
  a report takes no lock, and neither does a pad's microphone; a full send
  buffer still drops the packet, as the network itself would. Rumble,
  light-bar and the other feedback reach a pad through a mailbox its own
  thread empties, so a slow pad on the direct USB path can no longer hold up
  the session's other traffic. The threads that read pads and the network
  ask rtkit to run ahead of the desktop, and in the Flatpak the realtime
  portal; where neither answers, nothing changes.
- **A DualSense or DualShock 4 on the direct USB path sends its touchpad the
  way Android does.** A touch, a lift or a click goes at once, a move at most
  every 8 ms, and an idle touchpad nothing, which takes such a pad from about
  two packets a report to about one.
- **Moonlight hosts get their input sooner and their feedback lands
  sooner.** Sending to a host no longer waits behind the receive side, which
  now waits for the host without the lock the senders need, and a host's
  rumble and light bar reach the pad without a trip through the window's
  thread.

### Fixed

- **Picking Direct for a pad that was being unplugged no longer hangs
  Dish.** The claim locked the same lock twice when the pad had gone between
  the scan and the claim.
- **Reconnecting to a satellite that had stopped answering no longer freezes
  the window.** The old session is closed in the background, before the new
  one starts, instead of on the window's thread after it.

---

## [2.5.0] - 2026-10-26

### Added

- **Dish can keep a laptop streaming with the lid closed.** Settings ▸ Power
  has a new *Keep streaming with the lid closed* switch, off by default and
  shown whenever *Keep the computer awake* is not Never. While it is on and
  Dish is holding the computer awake, closing the lid no longer suspends it:
  Dish holds logind's `handle-lid-switch` lock beside its idle one, which
  logind always honours, and lets go of it when the hold ends. The streaming
  pill says so. A system that refuses the lock logs a warning and suspends on
  the lid as before. The README's old claim that no application can do this
  was wrong, and is rewritten.

### Fixed

- **The pairing sheet takes the satellite's 4-digit PIN.** It waited for six
  digits, while the satellite shows four, so a typed PIN could never be
  submitted and pairing depended on approving the request on the PC. The
  sheet now asks for four, the same length the satellite mints.

## [2.4.0] - 2026-10-25

### Added

- **Diagnostics shows each controller's USB ID**, so a report about a pad Dish
  does not recognise carries the identity needed to add it.

### Fixed

- **A Direct controller that re-enumerates comes back instead of going quiet.**
  Some pads re-enumerate on USB while they stay plugged in: an 8BitDo pad when
  its mode is switched, a wireless adapter cycling through identities. The
  Direct claim died with the old device, and since the pad never left the bus
  the slot stayed, the satellite kept its virtual pad, and nothing moved. Dish
  now notices the ended claim within a second and claims the pad again, or
  settles on Standard with the reason on the card.
- **A Direct claim that reads nothing it can use falls back to Standard.** A pad
  whose reports Dish cannot decode, or a Sony or Nintendo pad that sends none,
  no longer sits in a Direct slot that streams nothing: the claim is released,
  the system path takes over, and the card says "sent nothing Dish could read".
  An 8BitDo adapter in its Switch or PS Classic mode did exactly this on a
  Steam Deck.
- **8BitDo pads in D-input mode have their buttons in the right places on
  Direct.** The M30 and both 8BitDo USB wireless adapters declare their buttons
  in 8BitDo's own order, which Dish read as DirectInput's: Start never arrived,
  Heart landed on X, Z and C on Back and Start, and L and R clicked the sticks.
  Z and C are the shoulders now, L and R the triggers, Heart is Guide, and
  Start is Start.
- **The PlayStation Classic controller decodes on Direct.** It, and the 8BitDo
  adapters in their PS Classic mode, were handed the DualShock 4 decoder by a
  rule that made every other Sony product a DualShock 4, so the two-byte report
  never decoded. It has its own layout, with the d-pad read as a d-pad.
- **The Guide button reaches the host from a pad on the Standard path.** It was
  never forwarded; it arrives as Guide on a satellite and Home on a Moonlight
  host.
- **Generic HID pads whose descriptor writes Logical Maximum 255 in one byte
  decode.** Dish read that byte as -1 and left the axes and triggers dead; it
  reads it the way Linux does. Axis bounds are scaled in 64 bits as well, so a
  32-bit axis cannot overflow.
- **The setup wizard no longer pre-selects a Steam Deck's own controls when
  another pad is plugged in.** The Deck's built-in controls are named "This
  Steam Deck's controls", and the controller list keeps one order from one
  refresh to the next.

### Changed

- **The AppImage's note about the udev rule says SteamOS needs none.** Valve's
  own rules open every hidraw node, so Direct works on a Steam Deck with
  nothing installed; the rule still matters on every other distribution.

## [2.3.0] - 2026-10-20

### Fixed

- **A stick pushed all the way up now reads as up, not down.** SDL reports a
  stick's Y axis with down positive and the wire carries up positive, so Dish
  flips it. At the very top of the stick's travel SDL reports -32768, the one
  16-bit value with no positive mirror, and the flip wrapped it round to full
  down: in a game, holding a stick fully forward walked backwards and looking
  up looked down. Both sticks of every pad on the Standard path were affected,
  generic pads included, whether streaming to a satellite or a Moonlight host.
  The flip now saturates, so full up reads as full up.
- **The light bar's Off setting now covers a Moonlight host.** A Moonlight
  host's RGB_LED event went straight to the pad, so a game could recolour a
  light bar the user had set to "Off: leave the LED untouched". The Moonlight
  path now takes the same gate as a satellite's MSG_LIGHTBAR, through one
  routing helper both hosts share (the Windows client already gated it).
- **The privacy policy and the third-party notices tell the truth about the
  Flatpak.** Since 2.2.0 the Flatpak carries the Sentry SDK and the DSN like
  every other official package, but both documents still said it carried
  neither. They now say so, name the directory the crash reporter keeps its
  state and any pending report in (`~/.local/share/TinkerNorth/Dish/sentry/`,
  under `~/.var/app/com.tinkernorth.Dish/` in the Flatpak), add it to the
  wipe list, and give the Flatpak's crash-log path.

### Changed

- **A dead settings key is gone.** `motion_enabled:<slotId>` was declared and
  documented but never read or written; the per-slot motion switches live in
  `motion_preferences`. The declaration and the privacy policy's row are
  removed.
- **The touchpad click reaches a Moonlight host.** A DualSense's click is a
  button in the pad frame, not a touch event; Dish now replays the frame with
  it on each click edge and keeps it on while held. Only the finger positions
  were forwarded before.
- **Guide reaches a Moonlight host as Home.** The button word carries XUSB's
  Guide bit, but the Moonlight button map had no row for it, so a host never
  saw the guide button from any pad.
- **One pad for the three Dish clients.** `[wire-coordinated]` with dish-android
  and dish-windows: the emulated Xbox and Nintendo pads now carry trigger rumble
  and a battery; the advertised buttons leave out the mic-mute bit the button
  map never sets; a wired pad reports its battery as not present rather than
  charging; and a host's GFE-era termination type ends the session as Wolf's
  does.
- **The microphone's sequence no longer restarts on a reopen.** A mute, a
  toggle, a lost and regained route or a device rename closed and reopened the
  capture, and the new capture counted from 0 again; the satellite's reorder
  window then dropped every frame as late for as long as the old count ran
  ahead, up to ten minutes of silent voice after a long call. The engine now
  keeps one count per slot for its whole life.
- **The playout queue is capped.** A burst after a stall, or a pad whose clock
  ran slower than the stream's, piled windows into the device queue that never
  drained back to the two-frame cushion, so latency only grew. A window that
  would push the queue past eight frames (the cushion plus one full burst of
  the reorder window, 160 ms) is dropped instead.
- **A stream that restarts under a living voice plays again.** The satellite
  restarts a lane's count when it re-plugs the pad or heals the session; a
  voice nothing else changed about kept its old window and read the whole new
  stream as late. Ten late frames in a row now prime a fresh window.
- **A replugged audio endpoint reopens.** An unplug and replug that both landed
  between two route resolves kept the dead device handle, because the routes
  read the same by name. A departed device now closes its voices and captures
  at once, and the next resolve reopens them.
- **Opus decoding moved off the receive thread.** Speaker and haptics frames
  are copied onto the playout engine's own thread (at most eight waiting, the
  oldest dropped), so a decode burst no longer delays the heartbeat ack behind
  it or inflates the measured round trip.

## [2.2.1] - 2026-10-05

### Changed

- **The dish faces its signal.** The dish glyph aimed up and to the left while
  the signal arcs sat at the upper right. The reflector now points at the
  signal in every state glyph and in the app mark, so the launcher icon, the
  tray icon and the window read the same way.

## [2.2.0] - 2026-10-04

### Added

- **A controller goes back on its Moonlight host after a restart.** The binding you
  apply is kept with the host and the controller type and bound again when the pad
  appears, as the Windows app does. Unbinding it, or binding it to a satellite,
  forgets that; forgetting the host takes its bindings with it.
- **A Diagnostics page.** Settings opens a page that shows each satellite's
  session (the protocol settled and offered, the epoch and controller bitmap
  on the host against what Dish applied, the round trip's median and tail,
  missed heartbeats, mouse control and audio), each controller down to the
  wire (path, claim, rates, battery, its binding's index and advertised
  capabilities, the declared touchpad mode, and the capability table with
  its reasons), a flight recorder of link and pad changes with a Copy
  button, the Bluetooth adapter's state, and an input inspector with live
  sticks, triggers, buttons, motion and touch, drift and range tests for the
  sticks, and a rumble bench that buzzes a pad whatever its Rumble switch
  says.

### Fixed

- **The AppImage no longer crashes on a dialog's Cancel button.** Three crashes from
  one Linux Mint install on the day 2.1.0 shipped, each inside Qt's compiled QML
  calling a dialog's own signal: Qt 6.9's generated code dereferences a null
  function when the call lands in a context that is being torn down
  (QTBUG-142514). Qt fixed it in 6.10.3, which the AppImage and CI now build
  against; the Flatpak moves to the KDE 6.10 runtime for the same reason. The
  .deb and .rpm build against the distribution's Qt, whose 6.8 takes a
  different path and is not affected.
- **Switching Motion off stops the gyro reaching a satellite host.** The switch only
  cleared the capability the pad declared; the samples kept flowing.
- **Flatpak: pairing keys reach the Secret Service**, as on a host install, and the
  Direct-access note names the udev rule the Flatpak carries and where to copy it.
  The Flathub manifest carries the same grant.
- **Flatpak: crash reports.** The sandboxed build carries the Sentry DSN and the
  SDK like every other package, so a crash in a Flatpak reaches the same project,
  and the release uploads its debug symbols. The build sandbox has no network, so
  the pinned sentry-native archive is a manifest source and CMake is pointed at
  it. A new CI lane builds the Flatpak whenever a manifest or the build
  definition changes.
- Forgetting a satellite while one of its requests was still on the wire no
  longer writes through the freed connection. The pairing and connect callbacks
  kept the pointer they were sent with, and Forget hands that object to
  deleteLater; a reply landing after the forget used it, and a granted one keyed
  or remembered the satellite the user had just removed. Every reply now looks
  its connection up by id and drops itself when the connection is gone.
- A session the satellite granted but this end could not carry (the controller
  socket would not open, or the token or salt did not decode) is handed back
  with a REST disconnect instead of holding the satellite's slot until its own
  timeout, and a Connect the user pressed now says so instead of settling idle
  without a word. A background reconnect stays quiet and does not retry.
- Disconnect cancels a silent reconnect still waiting out its backoff. A retry
  armed by an earlier failed background attempt used to fire after the user's
  Disconnect, find the row idle and dial the satellite again.
- Disconnect now holds. The periodic reconnect sweep and every discovery scan
  used to dial a satellite the user had just disconnected within 15 seconds.
  A satellite the user disconnects is now left alone by every silent reconnect
  until the user connects or pairs it again, or forgets it. The hold lasts for
  this run of the app and is not saved: at launch every remembered satellite
  reconnects, as before. A satellite dropped for any other reason (its session
  died, the machine slept) still reconnects on its own.
- An IPv6 satellite address is refused before any request goes out, with a
  message saying a satellite is reached over IPv4 only. Satellite binds IPv4
  alone, so such an address could never reach it. The PIN and
  reverse pairing requests now pass the same address check as a connect, so
  neither goes to a public address either.
- The controller socket refuses a UDP port outside 1 to 65535 instead of
  wrapping it to another port.
- A reply from before a Forget no longer reaches a satellite paired afresh
  under the same name: it could knock the new connection out of Linking,
  erase its new key, or clear its pairing's in-flight flag.
- **A reinstalled satellite says so.** An approval request that meets a
  changed identity or another protocol version says which, instead of
  reading as the operator's decline with a New code button that could not
  help. A satellite that was only ever seen, never paired, can still pair
  after a reinstall, and forgetting a satellite forgets the certificate its
  address was trusted with. Forgetting a satellite also ends an approval
  request still aimed at it. An approval request nobody answers says the
  satellite is unreachable in plain words.
- **A session granted after you pressed Disconnect is handed back** to the
  satellite instead of starting anyway, or holding the satellite's slot
  until its own timeout.
- **A pad's own battery no longer counts as this machine's.** With a
  DualSense plugged into a desktop, Dish sent the pad's charge to the host
  as the PC's battery.
- **The Rumble switch works.** Turning rumble off for a pad did nothing, and
  the switch showed on again whenever the page reopened. The choice is now
  kept per pad, a pad switched off gets no rumble from a satellite or a
  Moonlight host, switching it off stops a motor that is already running,
  and the wizard starts from your choice. A pad's motion, rumble, mic and
  speaker switches now follow it when it is claimed for Direct or released.
- **The touchpad's Pad choice works on a satellite.** Applying it turned the
  touchpad off until the next restart, a host never picked for read as Off
  while Dish forwarded touch, and a DualSense-type binding never forwarded
  touch at all. The wizard starts from the host's own pick, and a binding
  that cannot carry the touchpad leaves the host's pick alone.
- **Mouse is no longer offered for the touchpad.** Dish cannot route the
  touchpad as a mouse yet, but the wizard and the binding page offered it
  and could report it as supported, which left a dead touchpad.
- **The Home page no longer says Standard mode cannot carry gyro or
  touchpad.** It can, for every pad whose sensors and touchpad SDL reads.
- **A Moonlight host presenting a certificate other than the one Dish pinned
  is sent nothing at all.** The pin was checked only after the whole request,
  including the stream key, had been sent.
- **A Moonlight host that refuses is reported with its real answer.** Every
  refusal came back as "unreachable": an app list refused because the host
  no longer trusts Dish now reads as trust lost, and a pairing step the host
  refuses says so.
- **A paired Moonlight host no longer reads "Trust lost" on the first probe
  of a run** while its mutual-TLS answer is still on its way.
- **Changing a bound pad's emulated type reaches the Moonlight host.** The
  host keeps a controller number it holds and skips a second announcement
  for it, so a re-applied binding left the host holding the old pad. The pad
  keeps its number and is replugged only where the host would build a
  different pad for it.
- **An app the Moonlight host no longer lists is dropped as the pick**
  instead of being launched and refused on every attempt.
- **A pad's Motion switch holds its motion back from a Moonlight host too.**
  It only reached satellites.
- **A Moonlight binding's touchpad pick is honoured.** Off keeps the touches
  from the host, Pad sends them for a type whose pad has a touchpad, and a
  finger held across a re-apply is lifted on the host instead of read as a
  move of a contact it never saw go down. The binding page reads the
  touchpad as what reaches the host.
- **Closing an app another device is running on a Moonlight host sends the
  request it promises**, where a refused session of this machine's used to
  report success without asking the host anything.
- **The binding page opens a Moonlight pad on its own type**, not on the
  last type picked for any pad on that host.
- **The crash report's note on the Settings page** is coloured and sized
  like every other note there.

### Changed

- **A Moonlight app the host removed is named, not replaced.** Dish used to forget
  the pick and start whatever the host listed first. The pick stays, nothing starts,
  and the binding page names the app with the picker under it.
- **Forget says what it does**, in the same words as the other Dish apps: Dish
  deletes its pairing, the host keeps its own record until you remove it there.
- Every HTTP exchange with a satellite or a Moonlight host runs on the
  thread that made it, over one HTTP/1.1 transport shared with the Windows
  app, so the thread sanitizer no longer needs the TLS libraries suppressed.
- The Moonlight host row names every host Dish supports: "Sunshine, Apollo
  or Wolf".

## [2.1.0] - 2026-09-21

### Added

- **The link-tier cue.** Every host row (Connections, Moonlight hosts, the
  wizard's destination step) carries the rank its link has, the same
  three-word ladder Dish for Android draws: a Satellite link is *Fastest*, a
  Moonlight host's control stream is *Fast*. The word says why the satellite
  is the first pick before the user has tried both.
- **The protocol chip.** A satellite row says when the last session negotiation
  had something to say about versions: a soft *Satellite update recommended*
  when the link works at an older protocol than this build speaks, and a red
  *Satellite update required* or *Dish update required* when the two ranges do
  not overlap and a session cannot open. A satellite that is fine, or one this
  client has not negotiated with yet, wears no chip. The verdict is the
  negotiation's own, so a newer satellite that still accepts this build reads
  as fine rather than as a demand.
- **The app-wide microphone chip.** The shell header, on every page, shows one
  state for the whole machine's controller microphones: *Mic live* when any
  bound pad's headset mic is delivering, *Mic muted* when every armed mic is
  muted, nothing when no mic is armed. One click mutes every armed slot or
  unmutes every armed slot, through the same door the slot card's mute and the
  DualSense's own button use, so the wire latch, the pad's lamp and the
  capture engine all follow. Before this the only place to see or silence a
  live microphone was the Controllers page.

### Changed

- The capability table's verdict now reads **Supported** rather than
  Available: the row says what the path can carry, not what is happening
  right now, and it is the word every Dish client uses for that row.

- **DualSense HD haptics over Satellite.** `[wire-coordinated]` Protocol 3. A
  DualSense game that vibrates through Sony's own pad library authors the
  effect as audio on the pad's two actuator lanes and never writes a motor
  byte, so a streamed DualSense stayed still in it while a local one shook.
  With a DualSense on USB whose 4-channel endpoint this machine can name, the
  client now advertises `hapticAudio` and plays `MSG_HAPTIC_AUDIO` (0x0015)
  straight into that endpoint's actuator pair, as a second stream beside the
  speaker one; the pad feels exactly what it would locally. Any other pad, or a
  DualSense whose endpoint is not reachable, keeps advertising `rumble` alone
  and a protocol-3 host reduces the lanes to motor strength for it. The haptic
  lane rides the speaker toggle and the host's own haptics switch. Older hosts
  never send the stream, and this client still settles on their version.
- **Adaptive triggers, player LEDs and the mic lamp on the Standard path.**
  A DualSense left on the Standard (SDL) path, or attached over Bluetooth,
  now takes `MSG_TRIGGER_EFFECTS`, `MSG_PLAYER_LEDS` and `MSG_MIC_LED` like a
  Direct-claimed one: the same DualSense output report the Direct path writes
  is built on the SDL thread and handed to `SDL_GameControllerSendEffect`,
  which SDL's own DualSense driver frames for USB or Bluetooth. The
  descriptor advertises the three surfaces exactly where that driver has the
  pad (it is the driver that reports the pad's LED; under evdev they stay
  off), and the binding table's Link column now tells the same truth, with
  the adaptive-trigger and player-LED rows finally reading the pad's hardware
  and the host's catalog instead of a flat "no".
- **The udev rule opens Bluetooth pads too.** The shipped rule matched the
  USB `idVendor` attribute, which a Bluetooth HID device does not carry, so
  a Bluetooth DualSense or DualShock 4's hidraw node stayed root-only and SDL
  fell back to evdev for it: rumble, and nothing else. The rule now also
  names the Sony, Nintendo and 8BitDo hid devices on the Bluetooth bus, so
  SDL's own driver gets the pad and everything above applies over Bluetooth.
  Packages install the new rule; a from-source install re-runs the
  `install` line in PACKAGING.md.
- **Bluetooth Sony pads attach with everything.** SDL opens a Bluetooth
  DualSense or DualShock 4 in its simple report mode unless asked otherwise,
  and in that mode reports no rumble, lightbar, gyro, touchpad or effects.
  The bridge now asks for enhanced reports at startup, so a Bluetooth Sony
  pad carries the same surfaces as a wired one even where the kernel driver
  had not already switched it.
- **A Direct-claimed pad shows its own charge.** The DualShock 4, DualSense
  and Switch Pro carry their battery in every input report, and the Direct
  decoder now reads it (the same bytes hid-playstation and hid-nintendo
  read), so the slot card shows the pad's charge and whether it is charging
  instead of nothing. A Direct slot also sends `MSG_BATTERY` now; it used to
  send none at all. On the wire it carries the host battery, the rule every
  Dish client applies to a wired pad, while the card keeps the pad's own.
- **Controller audio on the Standard path.** The pad's microphone, speaker
  and (DualSense) haptics used to require Direct: the endpoint matcher only
  looked at claimed pads. The audio function is a separate USB interface the
  OS keeps whichever path owns HID, so a DualSense or DualShock 4 left on the
  Standard (SDL) path now gets the same routes, caps and engines as a claimed
  one. Bluetooth pads have no audio function and are unchanged. The haptic
  lanes need the pad's PipeWire card on its 4-channel profile; on the default
  stereo profile the host keeps reducing them to rumble.
- **The speaker voice opens the DualSense's endpoint at its own width.** It
  used to open the pad's 4-channel endpoint as stereo and leave the channel
  conversion to SDL and the audio stack, which on a DualSense means whatever
  they chose to put on channels 3/4, the haptic lanes. The voice now opens the
  endpoint at the width the stack reports and writes the speaker pair only, so
  nothing but the haptic stream ever reaches the actuators.

## [2.0.0] - 2026-09-06

Everything below ships as 2.0.0. The jump from 0.2.0 is deliberate: the
whole Dish and Satellite family aligns on one version number for this
release, and this client is at feature parity with its siblings for
everything protocol 2 carries. Since 0.2.0 it gained the Moonlight
(Sunshine/Apollo/Wolf) host path, the full protocol-2 feedback set,
controller audio for Direct-claimed pads, and the unified build story
below.

### Added

- **Crash reports can be sent now, and the switch finally means something.**
  It has existed since 0.1 and gated nothing: `dish::crash::install()` is the
  first statement in `main()`, long before the preference is read, and the
  opt-out only reached a backend whose whole body was one log line. The copy was
  the more serious half. It said "Writes a crash report to this machine so you
  can read it and send it yourself. Nothing is uploaded", which was true of the
  local file and silent about the fact that the switch controlled nothing at
  all, and it would have become flatly false the moment an uploader existed.
  - The switch is now the same one Dish for Android and dish-windows have,
    down to the two strings, so the clients cannot drift on what it means:
    "Share crash reports" / "Share anonymized crash logs and stack traces with
    TinkerNorth to help fix bugs. No gameplay or controller input is
    included." Opt-out, matching dish-android and the FAQ. All six catalogues
    carry Android's translations rather than new ones invented here.
    `PRIVACY.md` says exactly what a report contains, and the Help screen's
    privacy link now points at it instead of a hosted page that never existed
    (it also pointed at the Windows client's address).
  - Official builds keep debug information and upload it to Sentry at release
    time when the `SENTRY_AUTH_TOKEN` secret exists, so native frames arrive
    symbolicated. The packages strip their copies, so nothing shipped carries
    the symbols. `linux-ci.yml` now compiles the SDK path once with a DSN that
    resolves nowhere, so a release tag is not the first thing to try it.
  - It governs UPLOADING only. `UI/CrashHandler` still writes the backtrace to
    `$XDG_STATE_HOME/dish/crash.log` on every crash, and the redacted report
    card in Settings, with its prefilled issue link, is unchanged and available
    either way. Opting out never costs you the local report.
  - A build has to carry a DSN before anything transmits. `DISH_SENTRY_DSN` is
    empty in CMake and only `release.yml` fills it in, from a repository secret
    not exposed to forks.
  - On this platform the DSN decides one more thing. sentry-native has no Debian
    or Ubuntu package and upstream says there will not be one, so unlike
    dish-windows there is nothing to `find_package`. It is fetched and built
    from source, and only when a DSN is present: a build that cannot transmit
    does not pay to build an SDK it will never call. That also makes the Sentry
    environment safe to derive from the DSN rather than track separately.
  - `SENTRY_BACKEND=inproc`, not the default crashpad. Crashpad's handler is a
    separate executable that would have to be threaded through the `.deb`, the
    `.rpm` and the AppImage independently, each with its own install rules.
    inproc runs in-process and ships nothing extra. It is less robust against a
    corrupted heap or an exhausted stack, which is a real trade, but the local
    backtrace is unaffected and still covers exactly those cases.
  - Session tracking is off, because it defaults on and would report every
    launch and quit. PII is off by not touching it: sentry-native does not send
    it by default, and the setter that would change that is Nintendo Switch
    only. Disarming calls `sentry_close()` immediately rather than at the next
    launch, so withdrawing consent stops the next crash being sent.

- **Controller audio, wave 1: wire + capability model** `[wire-coordinated]`
  (satellite's `MSG_MIC_AUDIO`/`MSG_SPEAKER_AUDIO`/`MSG_MIC_LED`; dish-android
  shipped the client reference; dish-windows companion). This lands the
  protocol-2 audio extension's plumbing without yet turning any audio on:
  - the wire: `MSG_MIC_AUDIO` (0x0012) send path, `MSG_SPEAKER_AUDIO` (0x0013)
    and `MSG_MIC_LED` (0x0014) dispatch, the `mic`/`speaker` descriptor caps,
    and the datagram ceilings (1500-byte receive buffer, 1472-byte inner
    payload guard) a full-size audio frame needs;
  - the pure cores: the 2-frame reorder window (`core/audio/AudioJitter.h`,
    the third mirror of satellite's — edit together) and the pinned Opus
    formats (mic mono VOIP 32 kbps DTX, speaker stereo AUDIO 96 kbps, both
    VBR + in-band FEC) behind `core/audio/AudioCodec.h`, libopus-backed in
    `source/audio/OpusAudioCodec.*` (new system dependency: `libopus`, found
    through `pkg-config` like SDL2 and libsodium);
  - the host verdict: `GET /api/server/capabilities` is now probed after every
    session PUT for the `controllerAudio` block (per-backend `audio` fallback),
    so the capability table's mic/speaker host layer reflects what the host
    will actually carry — conservative "no audio" until a probe says yes;
  - the model and UI: Microphone and Controller sound rows in the capability
    matrix and per-binding toggles (mic defaults OFF for privacy, speaker ON),
    persisted like the motion toggle; `wButtons` bit 0x0800 reserved as the
    DualSense mic-mute state.
- **Controller audio, wave 2: the audio itself** `[wire-coordinated]`. A
  Direct-claimed DualSense (or DS4 v2) now carries real audio end to end:
  - pad-to-endpoint routing: the claimed pad's USB product string (iProduct,
    read from sysfs — the same string pipewire and pulse embed in the pad's
    audio device names) is matched against the endpoints SDL enumerates, with
    every ambiguity resolving to "no route" (two pads sharing a name,
    duplicate endpoint names, a name containing two pads' strings) — routes
    re-resolve on claim changes and audio hotplug, and a change re-declares
    the slot's descriptor;
  - the capture engine: the pad's own headset mic, windowed to exact 20 ms
    frames, Opus-encoded and sent as `MSG_MIC_AUDIO`, one seq per window
    including failed encodes. THE PRIVACY INVARIANT: muted, toggled off,
    unrouted, unstreaming or unwelcome at the host means the capture device is
    CLOSED and zero packets leave — never silence in their place;
  - the playout engine: `MSG_SPEAKER_AUDIO` through the reorder window and
    Opus FEC/PLC to the pad's own speaker endpoint, with a two-frame start
    cushion rebuilt as silence after the satellite's suppressed-silence
    stretches;
  - the DualSense mute button: decoded as an edge onto a latch that folds the
    mute STATE into `wButtons` (0x0800) on the read thread, mirrored to the
    app's mute state, stripped from Moonlight's button words; the slot card
    and Configure binding show the local truth with a click-to-toggle control,
    and the pad's mute lamp answers locally at once (a later host `MSG_MIC_LED`
    repaints it — last writer wins on the pad);
  - `MSG_MIC_LED` actuation: the DS5 lamp + mic-amp power-save bit, shadowed in
    the per-claim feedback state so rumble/lightbar/player-LED/trigger writes
    re-assert it instead of stomping it;
  - `SDL_INIT_AUDIO` is owned by the audio gateway, not the gamepad bridge, so
    gamepad re-inits never take a live stream down; the bridge's event loop
    forwards audio hotplug. The Flatpak gains the `pulseaudio` socket (served
    by `pipewire-pulse` on PipeWire desktops), and the AppImage's bundled SDL
    is now built with its audio subsystem on.
  Mute is deliberately session-scoped (not persisted): it clears when the pad
  leaves, the way the hardware's own mute does; the durable off-switch is the
  per-binding Microphone toggle, which still defaults OFF.

- **Protocol 2** `[wire-coordinated]` (satellite #86, #87; dish-android #174,
  #175; dish-windows companion). The version is now negotiated rather than
  assumed: the client offers 2, the satellite settles the session on that
  offer and echoes it back, and the
  *settled* version keys the wire frames. A satellite that predates versioning
  echoes 1 and keeps working on the v1 frames. A 409 whose range still overlaps
  ours is re-offered at the satellite's ceiling instead of dead-ending, and one
  that does not names which end has to update.
- **The POINTER frame** (0x000C, v2, 19 bytes). The touchpad click moved out of
  the finger flags into a buttons byte and a signed vertical wheel was appended.
  A physical pad's touch surface reports one click and no wheel, so the right,
  middle and wheel fields ride as zero rather than being synthesised from
  gestures the user never made.
- **Feedback to a Direct-claimed pad.** The USB-direct claim path gained an OUT
  report path, so a raw-HID claim now drives the pad as well as reading it:
  - rumble and the RGB lightbar, which previously fired only on the SDL path;
  - `MSG_TRIGGER_EFFECTS` (0x0010) replays the game's own DualSense
    adaptive-trigger blocks verbatim;
  - `MSG_PLAYER_LEDS` (0x0011) drives the DualSense indicator bar and the Switch
    Pro's player lights.
  The descriptor advertises the actuator, not the hardware: a capability is
  claimed only where a report would actually land, so the satellite never sends
  into a path that would drop it.
- **Moonlight touch.** A bound pad's touchpad now reaches the host as
  `CONTROLLER_TOUCH` events: the full-state frame is diffed into per-pointer
  DOWN / MOVE / UP, with a tracking-id change closing the old contact before
  opening the new one.
- **Moonlight motion is subscription-gated.** Samples go out only after the host
  asks with a `MOTION_EVENT`, per (pad, motion type) and at the requested rate.
- **Moonlight trigger rumble** is folded onto the pad's body motors and
  advertised, so a game whose only haptics are trigger effects is no longer
  silent. No pad this client can claim has impulse-trigger motors: xpad binds an
  Xbox pad as evdev-only and publishes no hidraw node for it, and every family
  that does enumerate has two body motors and nothing in the triggers. The fold
  is the honest maximum rather than a shortcut. The two host rumble streams mix
  per motor by maximum, so neither can cancel the other.

### Changed

- **Build system: local builds and CI run the same rails.** `CMakePresets.json`
  (new) carries the `debug`, `release` and `package` configure lines;
  `linux-ci.yml`, `codeql.yml` and `release.yml` call the presets, the shared
  `scripts/check-format.sh` gate, and the new `scripts/build-deb.sh` /
  `scripts/build-rpm.sh` packaging scripts instead of inline copies (matrix
  compilers stay env-injected CC/CXX and the ccache launcher stays
  workflow-side, so presets never pin what the matrix varies). Locally:
  `scripts/install-deps.sh` (the README apt list plus CI's pinned
  clang-format; `--ci-qt` installs the exact Qt 6.9.3 CI builds against),
  `scripts/build.sh` rewritten onto the presets (the debug tree is now
  `build/`, CI's name, instead of `build-debug/`; the pre-commit hook's
  `clang-tidy -p` target follows), and `scripts/ci_local.sh` renamed to
  `scripts/ci-local.sh` (a forwarder keeps the old name) with its known gaps
  closed: the Debug and Release configures now carry
  `DISH_REQUIRE_TRANSLATIONS=ON` like CI, qmllint gains CI's
  `-I "$QT_ROOT_DIR/qml"` include, and a `--compiler gcc|clang` flag
  reproduces either side of CI's compiler matrix.

### Fixed

- Moonlight motion samples were forwarded as the satellite's raw fixed-point
  int16 cast to a float, where the wire wants deg/s and metres per second
  squared. A pad at rest read correctly and a moving one read as spinning at
  tens of thousands of degrees per second.
- A Moonlight-bound pad never declared `CAP_BATTERY` and never forwarded its
  charge level, though the pad was already publishing one.
- Moonlight motion was gated on a single session-wide flag, so one game
  opening one sensor started the stream for every pad on that host, at
  whatever rate the hardware polled rather than the rate the host asked for.
- An absent `protocolVersion` in a satellite response was read as this build's
  version rather than as 1, which would have made a pre-versioning satellite
  look like it had agreed to frames it cannot decode.

## [0.2.0] - 2026-08-24

### Added

- Every release now also uploads its packages under version-less stable
  names: `dish-amd64.deb`, `dish-x86_64.rpm`, `Dish-x86_64.AppImage` and
  `Dish-x86_64.flatpak`. `releases/latest/download/<name>` is therefore a
  permanent link to the newest build, alongside `latest.json` which already
  worked that way. The stable names are covered by SHA256SUMS and the cosign
  signatures, and they are a public API: download pages link them, so they
  must not be renamed or dropped.

## [0.1.2] - 2026-08-24

### Fixed

- The tray item no longer advertises the `com.tinkernorth.Dish` icon name when
  the icon theme cannot resolve it. StatusNotifier hosts prefer `IconName` over
  `IconPixmap`, so a run without the hicolor icons installed (a source build,
  the AppImage) rendered GNOME's "..." missing-icon placeholder in the top bar
  even though pixmaps were shipped. The name is now advertised only when the
  theme lookup succeeds, `IconPixmap` carries the brand mark pre-rasterised at
  22 and 48 px and compiled into the client (replacing the hand-drawn
  stand-in glyph), and the tooltip carries the same icon fields.

## [0.1.1] - 2026-08-23

### Fixed

- The AppImage bundles Qt's Wayland client buffer integrations
  (`wayland-graphics-integration-client`). linuxdeploy's qt plugin deploys the
  shell-integration and decoration plugins but not this directory, and a
  Wayland session with zero buffer integrations aborts on the first expose;
  0.1.0's AppImage only started under `QT_QPA_PLATFORM=xcb`. The build now
  fails if any Wayland or xcb platform piece is missing from the bundle.

## [0.1.0] - 2026-08-23

### Added

- Configurable keep-awake, under *Power* in Settings. **Never**, **While
  playing** (the default: hold only while a bound controller has actually been
  actuated inside a 1–180 minute idle window, 5 by default) or **While
  connected** (hold for as long as a slot streams, however long the pad sits
  still). The hold now covers the **machine** by default and the display only on
  request, because forwarding a pad needs the computer, not the panel. Activity
  is measured post-deadzone against a reference that only advances when it
  moves, so a drifting stick cannot pin the machine awake and a slow deliberate
  push still registers. The streaming pill names the reach it actually holds and
  carries a **Configure** button through to the setting.
- Running in the background. Closing the window leaves Dish streaming behind a
  StatusNotifierItem tray icon whose menu is the way back and the way out, and a
  one-time desktop notification says so the first time it happens. The hide is
  gated on a StatusNotifier host actually owning the watcher name, so a desktop
  without one keeps quitting on close rather than stranding a running process
  with no window and no menu; the item re-registers when the panel restarts.
  *Keep running in the background* in Settings turns it off.
- Suspend and resume handling. A logind `sleep`/`delay` lock buys time on
  `PrepareForSleep` to close the satellite sessions before the machine goes
  down, and a resume rescans and re-opens them instead of waiting out the ~10 s
  heartbeat death. Tearing down first is load-bearing: a session the machine
  slept through comes back `Faltering`, which slips past both reconnect guards,
  so a bare reconnect would open a second socket beside the frozen one. A closed
  lid still suspends — `LidSwitchIgnoreInhibited` defaults to `yes`, so that is
  a `logind.conf` setting rather than something an application can hold.
- The unidirectional-dataflow architecture the sibling clients use: the
  header-only kernel in `src/architecture/` (`Observable`, `StateSource`,
  `Composer`, `Controller`, `Repository`), pure reducers and mappers in
  `src/core/`, `src/source/` state sources and IO gateways, `src/repository/`
  durable storage, and `src/composer/` derivations and effect controllers. The
  layering, the primitives and the rules for choosing between them are in
  [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) and
  [`src/architecture/README.md`](src/architecture/README.md).
- A Qt Quick UI replacing the Qt Widgets one: a collapsible navigation rail
  over a `StackView`, in-scene dialogs and a single toast host, a guided
  five-page setup wizard, first-run onboarding, per-device control remapping,
  deadzone editing, a capability table, and a licenses screen. The component
  kit and its review-blocking rules are in
  [`docs/QML_UI_KIT.md`](docs/QML_UI_KIT.md); the C++/QML boundary is in
  [`docs/QML_CONTRACT.md`](docs/QML_CONTRACT.md).
- Light and dark palettes that follow the desktop through the XDG appearance
  portal, with a System/Light/Dark preference. Sixteen semantic tokens per
  palette plus derived washes, all documented in [`DESIGN.md`](DESIGN.md) and
  gated by WCAG contrast tests over the real palette values.
- USB-direct input over `hidraw` for DualSense, DualShock 4, Switch Pro,
  8BitDo and Steam Controller class pads, driven by the same pure
  `UsbPathMachine` FSM the other clients use. Unlike the Windows raw-HID path,
  generic pads decode through the canonical report-descriptor parser, because
  `HIDIOCGRDESC` hands back the real descriptor.
- A udev rule ([`packaging/udev/70-dish-hidraw.rules`](packaging/udev/70-dish-hidraw.rules))
  granting the logged-in seat access to the supported models' hidraw nodes.
  Without it a claim fails with a distinct permission error and the pad stays
  on the SDL path.
- Bluetooth adapter presence and power detection over sysfs and BlueZ, so the
  setup wizard can tell "no adapter" from "adapter switched off".
- Reduced-motion support, read from the XDG settings portal and then
  `kdeglobals`, defaulting to motion allowed when neither answers.
- An update check that surfaces a newer release and links to it. See below.
- A crash handler that writes a backtrace to `$XDG_STATE_HOME/dish/crash.log`
  and re-raises on the default disposition, so core-dump collectors still work.
- A sixth translation catalogue (English), needed because a `%n` message
  carries one source string but needs one plural form per category.
- `scripts/qml-lint-literals.sh` and `scripts/check-translations.sh`, both
  gated in CI, plus `qmllint` over every tracked QML file.
- [`docs/PACKAGING.md`](docs/PACKAGING.md), [`PRIVACY.md`](PRIVACY.md),
  [`THIRD_PARTY.md`](THIRD_PARTY.md), [`CODE_OF_CONDUCT.md`](CODE_OF_CONDUCT.md)
  and this file.
- Native installers for every mainstream Linux desktop, all generated from the
  same `install()` rules through CPack so a package cannot disagree with
  `cmake --install` about what ships: `.deb` (Debian 13+), `.rpm` (Fedora, RHEL,
  openSUSE), a self-contained AppImage
  ([`scripts/build-appimage.sh`](scripts/build-appimage.sh)), a Flatpak manifest
  on the KDE runtime, and a `.tar.gz`. The `.deb` and `.rpm` release jobs
  install their own package and launch it before uploading.
- AppStream metadata
  ([`packaging/com.tinkernorth.Dish.metainfo.xml`](packaging/com.tinkernorth.Dish.metainfo.xml)),
  a man page, a Debian `copyright` file and the licence texts, all installed.
  GNOME Software and KDE Discover list nothing without the first, and LGPL-3.0
  §4(b) plus OFL-1.1 §2 make the last mandatory for redistribution.
- `latest.json`, emitted by the release workflow and published under the fixed
  name the in-app update check fetches. It was never produced, so every check
  404'd; the job now also refuses to publish when the git tag and
  `project(Dish VERSION ...)` disagree.
- A `version-consistency` workflow gating the CMake version against the
  AppStream `<release>`, the CHANGELOG heading, the update policy floor and the
  five documents that mirror the Qt floor.
- CI: a clang leg beside gcc, ASan/UBSan and TSan legs, the Release
  configuration actually running the suite, a coverage report, a packaging job
  that lintians and launches the built `.deb`, and ccache plus a cached Qt
  install to pay for them.
- Hardening flags — `-fstack-protector-strong`, `_FORTIFY_SOURCE=3`, full RELRO,
  a non-executable stack and PIE — spelled out rather than inherited from a
  distro's patched GCC defaults, and asserted on the release binary in CI.

### Changed

- Settings live in one XDG-shaped file, `$XDG_CONFIG_HOME/com.tinkernorth.Dish/dish.conf`,
  keyed by the same reverse-DNS app id as the desktop entry, the AppStream
  metainfo and the Flatpak. Every store used to default-construct
  `QSettings("Dish","Dish")` — a Windows registry path carried over from the
  dish-windows port — so the app wrote both `~/.config/Dish/Dish.conf` and
  `~/.config/TinkerNorth/Dish.conf`, and the documented one held a single UI flag
  while the other held the device id, the remembered satellites and the pairing
  keys. Both are folded into the new file on first launch, key by key and never
  over one already present, then renamed `.migrated`.
- Crash reporting is described as what it is. Collection has always been local
  and nothing has ever been transmitted, so the Settings toggle no longer says
  reports are shared, and a crash now surfaces a report the user reads and sends
  themselves. The text has the home directory, IPv4 literals, `.local` hostnames
  and any hex run of 32 characters or more removed before it is shown, so a
  pairing key on the stack cannot be pasted into a public issue.
- A satellite that cannot be reached says why. Refused, timed out and a TLS
  failure were all one sentence about checking the power; a refused connection
  now points at the satellite not running instead. The cause is diagnostic only
  — the retry verdict is unchanged for every one of them.
- The Qt floor moved from 6.2 to 6.7, which the Qt Quick UI requires. Ubuntu
  24.04 LTS ships 6.4 and now needs a backport or a Flatpak build; see
  [`docs/PACKAGING.md`](docs/PACKAGING.md).
- The update flow is check-and-notify only. A distro package or Flatpak owns
  the binary, so there is no download, no staging directory and no boot-time
  apply — the reducer has six reachable phases where dish-windows has nine, and
  the *Download updates automatically* preference is gone because there is
  nothing for it to control.
- `Util/ScreenWakeController` was replaced by `composer/WakeStateComposer` plus
  `composer/WakeStateController`, splitting the derivation from the effect.
- The `.deb` is generated by CPack from the install rules rather than assembled
  by hand in the release workflow. The hand-rolled one shipped the binary and a
  misnamed desktop entry: no icon, no udev rule, no licence text, and a
  `Depends:` list naming packages that do not exist on the distro it was built
  on and omitting every QML module, which the app loads by name at run time.

### Fixed

- Pairing keys are stored in the desktop keyring over `org.freedesktop.secrets`
  rather than as plaintext hex in a world-readable config file. gnome-keyring
  and KWallet both implement it and QtDBus was already linked, so this adds no
  dependency; where no Secret Service answers the config file is still used, now
  0600. Two paths that would have left a plaintext copy behind are closed: the
  legacy `wifi_shared_key/` entries are removed once migrated, and a key still in
  the file while the keyring already holds one is swept rather than skipped.
- A remembered satellite that is switched off no longer floods the log. The REST
  gateway read replies that were never opened, printing
  `QIODevice::read (QNetworkReplyHttpImpl): device not open` on every backoff
  tick; it now writes one line per cause change, with per-tick detail behind
  `QT_LOGGING_RULES="dish.net.debug=true"`.
- `sudo cmake --install` puts the hidraw rule somewhere udev reads.
  `DISH_UDEV_RULES_DIR` was relative, so off the packaging prefix it resolved to
  `/usr/local/lib/udev/rules.d`, which udev does not scan — the rule installed
  silently and every USB-direct claim failed `PermissionDenied` afterwards. The
  default now depends on the prefix; the packaged path is unchanged.
- Error messages in `WifiConnectionManager` and `PairingClient` can be
  translated. `QCoreApplication::translate` was called with a variable context,
  which lupdate cannot resolve, so none of those strings were ever extracted and
  all of them shipped in English regardless of locale. Twelve strings are
  recovered, nine of which predate this change.
- The `⋯` overflow menus open. A Menu takes its width from its background, and
  both the Connections host menu and the Home row menu restyled that background
  without restating a width, so the menu opened at zero width — it took focus
  and drew nothing, which is indistinguishable from a dead button. Both are now
  sized to their widest item over a shared `Tokens.menuMinWidth` floor, the same
  way `ComboButton` already did it.
- A skipped test no longer reads as a failed one. Catch2 exits 4 from `SKIP()`
  and CTest was never told what that means, so the keyring round-trip — which
  skips wherever no Secret Service answers, including every CI runner — turned
  the whole suite red on any machine without a desktop keyring.
- Configuring is warning-free. Qt's QML import scanner links plugins only for a
  static Qt, and Debian and Ubuntu ship the plugin targets undefined, so a shared
  build printed thirteen "link target does not exist" warnings that no
  configuration could satisfy; the scan is now skipped where it cannot act.
- The installed `.deb` renders its brand glyphs. Every SVG failed to decode
  because Debian splits `imageformats/libqsvg.so` out of `libqt6svg6` into
  `qt6-svg-plugins`, which nothing depended on; the plugin is opened by name at
  run time, so no linkage revealed it. The packaging gates now fail on a decode
  error rather than warning about one.
- Logout and shutdown no longer discard the session's settings. SIGTERM's
  default disposition killed the process where it stood, so `~AppModel` never
  ran: the SDL input thread was not stopped and `QSettings` never wrote what
  the session changed. The signal is now delivered through a self-pipe and
  quits the event loop, so `main` unwinds the way it does on a normal exit; a
  second signal still kills, so a shutdown that wedges is not unkillable.
- The beacon parser's `service` check is a structured JSON field read rather
  than a substring probe of the raw body, so a crafted beacon cannot spoof the
  service name through an unrelated string field. `[wire-coordinated]` — the
  same fix is worth carrying to `dish-windows`.
- USB-direct is no longer invisible without the udev rule. `HidrawGateway` now
  enumerates from the world-readable sysfs attributes instead of opening
  `/dev/hidraw*` read-only, so a pad the rule does not cover still appears and
  the claim reports `PermissionDenied` — the outcome the UI, the gateway header
  and `docs/PACKAGING.md` all already described. Previously the device never
  enumerated at all and the user saw nothing.
- The five PDP wired Switch pads decode in the right button order over
  USB-direct. `claim()` never set `switchOrderButtons`, so physical A landed on
  X, ZL lost its trigger, and R3/Home/Capture vanished.
- A changed satellite certificate is a terminal, named failure instead of
  "Server unreachable" retried on the backoff curve forever. The TOFU verifier's
  mismatch hook had no caller; `RestVerdict`/`PairVerdict::IdentityChanged` now
  carry it to a no-retry arm with copy that names the remedy.
- The update check reacts to connectivity again. `ReachabilityChanged` had no
  producer, so the offline gate never fired: a captive portal's HTML splash
  surfaced as "the release information didn't parse", and a laptop rejoining
  Wi-Fi waited out the full backoff ladder instead of rechecking in 30 s.
- Skipping an update no longer persists when the release is required, which
  could mute the unsupported-build warning permanently.
- The clock-skew escape in the update schedule is reachable. An `elapsed >= 0`
  term made it dead code, so a stored timestamp one millisecond in the future
  took the same path as one a century out.
- A laptop whose only battery has an unreadable capacity reports an unknown
  level rather than "desktop, fully charged", and a pack that reports neither
  charging nor discharging below the full threshold now sends `Discharging`
  like the other clients instead of `Unknown`.
- Keep-awake holds a logind idle inhibit as well as the screensaver one, so a
  desktop whose suspend timer is independent of screen blanking can no longer
  suspend mid-stream.
- `sendto` on the input thread is `MSG_DONTWAIT` with a soft drop on a full
  buffer; a blocking send was measured stalling 1.5 s across a Wi-Fi power-save
  transition.
- One unparsable datagram on the beacon port no longer suppresses that address
  for the rest of the discovery window.
- `cmake --install` puts the udev rule where udev reads it. The relative
  `CMAKE_INSTALL_SYSCONFDIR` resolved against the prefix, so a `/usr` install
  landed it in `/usr/etc/udev/rules.d`.
- The rail-collapse toggle draws its glyph at the kit size instead of filling
  the button, and it and the update pill carry the mandated focus ring.
- The test suite builds the translation catalogues before asserting against
  them; the dependency the tests documented was never actually wired.
- The action-pin linter's regex no longer aborts under the `mawk` that is
  `/usr/bin/awk` on a stock Ubuntu 24.04, and it now covers
  `.github/actions/**` as well as `.github/workflows/**`.

### Removed

- The Qt Widgets UI (`MainWindow`, `ConnectionsPage`, `PairingPage`,
  `SettingsView`, `SlotCard`, `ErrorBanner`, `NotificationToastStack`,
  `DishLoaders`, `BrandIcon`) and the `Qt6::Widgets` dependency. No `QWidget`
  is constructed anywhere.
- `AppModel`'s god-object role: state now lives in sources, composers and
  repositories, and `AppModel` is the composition root plus the hot-path seam.
