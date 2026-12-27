# QML contract

The exposure surface between the C++ core and the Qt Quick UI. Everything the
QML tree may read or call is listed here; anything not listed is private to
C++ and the UI must not reach for it.

The companion documents are [`QML_UI_KIT.md`](QML_UI_KIT.md) for the component
kit and the design tokens, and [`ARCHITECTURE.md`](ARCHITECTURE.md) for the
layering the surface sits on top of.

## How the surface is reached

Three names are in scope for QML:

| Name | What it is | Import |
|---|---|---|
| `App` | [`AppViewModel`](../src/qml/AppViewModel.h), the one model surface | `import Dish.Chrome` |
| `Theme` | the colour palette | `import Dish.Chrome` |
| `Tokens` | the non-colour design tokens | `import Dish.Chrome` |

All three are singletons of the `Dish.Chrome` module.
[`QmlEntryPoint::runQmlApp`](../src/qml/QmlEntryPoint.cpp) registers each one by
instance, because this target's LTO strips the generated
`QQmlModuleRegistration` initializer and a declarative-only name would never
reach the engine. There is no window-chrome bridge: the window manager draws
the decorations, and the shell's own header is the only chrome Dish paints.

`SlotListModel` and `ConnectionListModel` are also registered uncreatable under
`Dish.Chrome`, so a delegate can name the type. You rarely need to: bind
`App.slotModel` or `App.connectionModel` straight into a `ListView.model`.

### How the names reach the tooling

Registering by instance is a runtime act, so on its own it tells `qmllint`
nothing. Every name is therefore also declared declaratively, which is what puts
it in the module's generated `qmltypes`. `Theme` and `Tokens` carry
`QML_NAMED_ELEMENT` on the bridge classes themselves. `App`, `SlotListModel` and
`ConnectionListModel` are declared from
[`ForeignTypes.h`](../src/qml/chrome/ForeignTypes.h) with `QML_FOREIGN` instead,
because those three live in `dish_core`, which links no Qml;
`qt_extract_metatypes(dish_core)` is what lets `qmltyperegistrar` read their
meta-objects. The result is that `App.statusText` is a statically resolved
property read rather than an unqualified lookup. `App`'s `create()` hands back
the instance `runQmlApp` registered, so the two registrations vend one object
however the engine resolves the name.

Nothing is downgraded: CI runs `qmllint` with every category at its default
level, `unqualified` included. Any name a page reads has to exist in the
`qmltypes`, and a page that reads `App` has to `import Dish.Chrome` for it.
Do not add a context property; anything new goes on `App`.

## `App` properties

`AppViewModel` is a thin adapter. Every property is a re-projection of state
already derived in a C++ store or composer, and every method forwards verbatim.
It adds no behaviour of its own.

### Header and counts

| Property | Type | NOTIFY | Meaning |
|---|---|---|---|
| `statusText` | `string` | `stateChanged` | Dashboard headline: "No connections yet", "\<n\> remembered", the single live server label, or "\<n\> online". |
| `summaryText` | `string` | `stateChanged` | Header sub-line: "Tap Manage to add one", "\<n\> remembered", "\<n\> of \<m\> online". |
| `onlineCount` | `int` | `stateChanged` | Connections whose link is `Connected`. |
| `connectionCount` | `int` | `stateChanged` | Total remembered plus live connections. |
| `slotCount` | `int` | `stateChanged` | Rows in `slotModel`, mirrored so a binding never pokes the model for a count. |
| `defaultPadSlotId` | `string` | `stateChanged` | The pad the setup wizard adopts when nothing seeded it; empty with no pads. |
| `defaultUnboundPadSlotId` | `string` | `stateChanged` | Preferred connected, bindable controller without a binding, or an empty string. The PC details page uses this for “Bind a controller”. |
| `unboundBindableSlotCount` | `int` | `stateChanged` | Number of those controllers. Home shows Available controllers when positive. |
| `readyPcCount` | `int` | `readyPcsChanged` | Ready or live Satellites plus paired Moonlight PCs that are discovered or live and have no failure. |
| `firstReadyPcName` | `string` | `readyPcsChanged` | Name of the first ready PC, independent of live sessions. |
| `boundSlotCount` | `int` | `stateChanged` | Slots currently bound to a connection. |
| `streamingSlotCount` | `int` | `stateChanged` | Slots whose `live` role is true. The header, streaming pill, quit confirmation and wake controller all use `composer::streamingSlotCount`. |
| `firstOnlineName` | `string` | `stateChanged` | Label of the first `Connected` connection; empty when none. |
| `foundCount` | `int` | `discoveredChanged` | Size of the FOUND list, after the one-spot exclusion below. |
| `keepAwakeReach` | `string` | `stateChanged` | How far the hold currently reaches: `off`, `system` (the machine only), `display` (machine and screen). Derived by `composer::WakeStateComposer` from the preferences, the streaming count and controller activity, so it reports what is actually being asked for. Drives the streaming pill's suffix and the quit confirm's body. |
| `keepAwakeLid` | `bool` | `stateChanged` | Whether the hold also keeps a closed lid from suspending the machine: the lid opt-in is on **and** `keepAwakeReach` is not `off`. Derived by the same composer, so it is the intent, not what logind granted; a refused lock is logged by the inhibitor. Takes over the streaming pill's suffix while true. |
| `micIndicator` | `string` | `stateChanged` | The app-wide microphone chip: `hidden` (no bound pad has an armed mic), `live` (at least one armed mic is delivering), `muted` (armed, and every armed mic is muted). Folded by `core/reducer/MicIndicatorState.h` from the same `AudioSlotFacts` the capture engine reads, so it cannot disagree with the engine. The shell renders it beside the streaming pill on every page. |
| `busy` | `bool` | `stateChanged` | A controller is registering. |

Header sub-lines are assembled in QML from these primitives, so the wording
stays in the `qsTr` catalogues. Pages own their own copy; see the per-page
`headerSub` bindings.

### Telemetry

Sampled about once a second off the input processor.

| Property | Type | NOTIFY | Meaning |
|---|---|---|---|
| `eventsPerSec` | `int` | `telemetryChanged` | Input events per second. |
| `sendsPerSec` | `int` | `telemetryChanged` | Wire sends per second. |
| `totalSent` | `qulonglong` | `telemetryChanged` | Cumulative reports sent since launch. |

### Collections

| Property | Type | NOTIFY | Meaning |
|---|---|---|---|
| `slotModel` | `SlotListModel*` | CONSTANT | One row per controller slot. See below. |
| `bindingModel` | `SlotListModel*` | CONSTANT | The same roles as `slotModel`, filtered to slots with a destination. Home keeps waiting bindings visible. |
| `connectionModel` | `ConnectionListModel*` | CONSTANT | One row per derived connection. See below. |

The property is `slotModel`, not `slots`: `slots` is the `Q_SLOTS` keyword and
moc strips it.

### Discovery and pairing

| Property | Type | NOTIFY | Meaning |
|---|---|---|---|
| `discoveredServers` | `list` | `discoveredChanged` | The FOUND list, as JS objects `{ name, ip, udpPort, pairPort, httpPort, machineId, source, id, tier }`. `source` is the discovery-source label ("UDP broadcast", "mDNS", "mDNS + broadcast"). |
| `scanning` | `bool` | `scanningChanged` | A discovery scan is in flight. Gate the Scan button on it. |
| `pairingActive` | `bool` | `stateChanged` | The model parked a pairing target. Open the pairing sheet on the rising edge, and call `clearPairingTarget()` before showing it. |
| `pairingServerName` | `string` | `stateChanged` | Display name of the parked target; empty when `!pairingActive`. |
| `pairingServerId` | `string` | `stateChanged` | Stable id of the parked target. Capture it, with the name, **before** `clearPairingTarget()`; the sheet needs it for both pairing paths. |
| `editAddressBusy` | `bool` | `editAddressStateChanged` | A saved Satellite address change is in progress. |
| `editAddressError` | `string` | `editAddressStateChanged` | Localized error beside the address editor, empty on success. |
| `reversePairingPhase` | `string` | `reversePairingChanged` | `"idle"` / `"awaiting"` / `"approved"` / `"declined"` / `"timedout"`. |
| `reversePairingPin` | `string` | `reversePairingChanged` | The 4-digit PIN to show while `awaiting`. Stays set on the terminal phases so the sheet can keep showing it; cleared on the next `requestReversePairing` or `cancelReversePairing`. |
| `reversePairingServerName` | `string` | `reversePairingChanged` | Name, or ip when unnamed, of the server being reverse-paired. Empty when `idle`. |
| `reversePairingServerId` | `string` | `reversePairingChanged` | Stable id of the server currently reverse-pairing. Empty when `idle`. |
| `reversePairingRemainingSec` | `int` | `reversePairingChanged` | Live 1 Hz remaining seconds for the active reverse-pairing code (`0` when `idle`). |
| `satellitePinDigits` | `int` | constant | How many digits the satellite's own PIN has, the one typed into the pairing sheet: `reducer::kSatellitePinDigits`, `4`, because the satellite mints four. |

**The one-spot rule.** `discoveredServers` excludes any server whose stable `id`
already has a `connectionModel` row. A box gets exactly one row in the UI: once
it is remembered, its reachability shows as that row's chip, not as a duplicate
FOUND entry. The two lists are disjoint by construction.

### Moonlight hosts

A sibling of the satellite pool, for Sunshine, Apollo and Wolf hosts. **Trust is
not liveness**: a Moonlight host never reports a connection state, so nothing
here may be drawn as a pulsing dot. The words are what the client remembers and
what the last client-initiated probe confirmed.

| Property | Type | NOTIFY | Meaning |
|---|---|---|---|
| `moonlightHosts` | `list` | `moonlightChanged` | One entry per host: `uuid`, `name`, `address`, `paired`, `discovered`, `link` (`idle` / `linking` / `live` / `failed`), the richer phase token the row chip reads, the trust word (`paired` / `remembered` / `notPaired`), how many controllers ride it, and the app the session settled on. |
| `moonlightScanning` | `bool` | `moonlightChanged` | A Moonlight host scan is in flight. |
| `moonlightPairingActive` | `bool` | `moonlightChanged` | A Moonlight pairing is in progress. |
| `moonlightPairingPin` | `string` | `moonlightChanged` | The 4-digit PIN the user must type into the host's UI while pairing. |
| `moonlightPairingHost` | `string` | `moonlightChanged` | The host being paired. |
| `moonlightAutoType` | `int` | CONSTANT | The Auto controller-type sentinel, `0xFF`, so the picker cannot fork the value the wire and the store agree on. Deliberately not `0`, which is the wire's `CONTROLLER_TYPE_UNKNOWN`. |

### Emulate catalog lifecycle

The catalog fetch is an `AsyncState<CatalogDto, CatalogError>`. These three
project it so the type picker can tell loading from empty from failed.

| Property | Type | NOTIFY | Meaning |
|---|---|---|---|
| `emulateLoading` | `bool` | `emulateStateChanged` | A catalog GET is in flight with nothing cached. |
| `emulateError` | `string` | `emulateStateChanged` | Localizable failure text; empty when there is no error. |
| `emulateStale` | `bool` | `emulateStateChanged` | The types on screen come from a prior success. |

### Settings

| Property | Type | NOTIFY | Meaning |
|---|---|---|---|
| `themeMode` | `int` (RW) | `themeModeChanged` | `0` Light, `1` Dark, `2` System. |
| `crashReportingEnabled` | `bool` (RW) | `crashReportingChanged` | Crash-reporting opt-out. Default on. |
| `hasCrashReport` | `bool` | `crashReportChanged` | The last run left a backtrace on disk. Drives the whole crash-report card: no crash, no card. |
| `runningInFlatpak` | `bool` | CONSTANT | Running inside a Flatpak sandbox, which keeps the udev rule inside the sandbox, so the copy names a different path there. |
| `runInBackground` | `bool` (RW) | `runInBackgroundChanged` | Closing the window keeps Dish streaming behind the tray item. Default on, but inert without `trayAvailable`. |
| `trayAvailable` | `bool` | `trayAvailableChanged` | A StatusNotifier host owns the watcher name. False disables the `runInBackground` row and forces a close to quit. Can flip at runtime when a panel restarts. |
| `railCollapsed` | `bool` (RW) | `railCollapsedChanged` | The nav rail's persisted collapse state. The rail-head toggle writes it. |
| `lightbarFollowGame` | `bool` (RW) | `lightbarChanged` | Light-bar forwarding: true is "Follow game", false is "Off". |
| `keepAwakeMode` | `int` (RW) | `keepAwakePrefsChanged` | `0` Never, `1` While playing (streaming **and** a controller actuated inside the idle window), `2` While connected (streaming, however long the pad sits still). Out-of-range reads back as `1`: a bad value must never pin the machine awake. |
| `keepAwakeTimeoutMinutes` | `int` (RW) | `keepAwakePrefsChanged` | Minutes of stillness before mode `1` lets go. Clamped to 1..180 on both read and write, so a hand-edited config cannot produce a zero-minute or unbounded window. Inert in modes `0` and `2`. |
| `keepDisplayAwake` | `bool` (RW) | `keepAwakePrefsChanged` | Whether the hold covers the screen as well as the machine. Default off: forwarding a pad needs the machine, not the panel. Widens a hold; never creates one. |
| `keepAwakeWithLidClosed` | `bool` (RW) | `keepAwakePrefsChanged` | Whether the hold also takes logind's `handle-lid-switch` lock, so closing the lid does not suspend. Default off: a laptop running shut can overheat in a bag. Widens a hold; never creates one. Persisted as `keep_awake_lid`. |
| `onboardingNeeded` | `bool` | `onboardingNeededChanged` | The first-run welcome has not completed. Flips false after `markOnboardingComplete()`. |
| `appVersion` | `string` | CONSTANT | The CMake project version. |
| `controllerDbChecksEnabled` | `bool` (RW) | `controllerDbChanged` | "Check for controller updates automatically". Default on. Off means no request for the controller list leaves the machine, `checkControllerDbNow()` included. |
| `controllerDb` | `map` | `controllerDbChanged` | `{ bundledVersion, activeVersion, source, lastCheckAtMs, lastCheckResult, checking }`. `source` is `bundled` / `cache`; `lastCheckAtMs` is `0` and `lastCheckResult` `""` before any check, else `upToDate` / `updated` / `offline` / `invalid` / `off`: `offline` when no reply came or its status was not 200 or 304 (a 404, a 429, a server error), `invalid` only for bytes that arrived and did not verify. Settings and Diagnostics both word it through `shared/ControllerDbVocabulary.qml`. |
| `machineModel` | `string` | CONSTANT | This PC's model as the diagnostics file names it (DMI's `sys_vendor` and `product_name`), `Linux PC` when the firmware names none; never the host name. |
| `osVersion` | `string` | CONSTANT | The distribution and kernel release, `Ubuntu 24.04.1 LTS (6.8.0-45-generic)`. |
| `reportReady` | `bool` | `reportReadyChanged` | Every live Satellite has answered the snapshot request `prepareReport()` sent, or let it time out; until then "Preview file" and "Continue in your mail app" wait. |
| `controllerCapture` | `QVariantMap` | `controllerCaptureChanged` | "Capture this controller" for the pad last asked for: `{ slotId, state }`, `state` one of `idle`, `capturing`, `captured`, `failed`. |
| `donateSponsorsUrl` | `string` | CONSTANT | GitHub Sponsors URL. |
| `donateKofiUrl` | `string` | CONSTANT | Ko-fi URL. |
| `donateBmacUrl` | `string` | CONSTANT | Buy Me a Coffee URL. |

### Updates

Tokens only, never sentences: every word the user reads is composed in QML.

| Property | Type | NOTIFY | Meaning |
|---|---|---|---|
| `updatePhase` | `string` | `updateChanged` | `disabled` / `idle` / `checking` / `upToDate` / `available` / `failed`. |
| `updateVersion` | `string` | `updateChanged` | The target version; `""` when there is nothing to offer. |
| `updateErrorToken` | `string` | `updateChanged` | `""` / `offline` / `http` / `manifestInvalid`. Empty in every phase but `failed`. |
| `updateNotesUrl` | `string` | `updateChanged` | The release notes URL from the manifest; `openReleaseNotes()` falls back to the releases page when it is empty. |
| `updateRequired` | `bool` | `updateChanged` | The running build is below the manifest's `minimumSupportedVersion`. |
| `updateLastCheck` | `datetime` | `updateChanged` | When the last check ended; an invalid date means never checked. |
| `updateChecksEnabled` | `bool` (RW) | `updatePrefsChanged` | Whether Dish checks for updates automatically. |

### Bluetooth radio

Two facts, not one, because an absent adapter and a switched-off radio need
different copy and only the second has an action.

| Property | Type | NOTIFY | Meaning |
|---|---|---|---|
| `bluetoothPresent` | `bool` | `bluetoothChanged` | A Bluetooth-class device exists. True even when the radio is switched off. |
| `bluetoothEnabled` | `bool` | `bluetoothChanged` | A radio handle opened. |

`bluetoothPresent && !bluetoothEnabled` reads "Bluetooth is off" and offers
`openBluetoothSettings()`. `!bluetoothPresent` reads "no adapter" and offers no
button. Neither ever blocks the setup wizard, because USB still works.

### Apply sequencer

One step per real asynchronous action, so the UI can show which one is running
and how long it has been running.

| Property | Type | NOTIFY | Meaning |
|---|---|---|---|
| `applyInFlight` | `bool` | `applyChanged` | A binding apply is running. |
| `applyConnectionState` | `string` | `applyChanged` | `"pending"` / `"active"` / `"done"` / `"failed"` / `"skipped"`, for the USB-path step. |
| `applyDestinationState` | `string` | `applyChanged` | Same vocabulary, for the REST round trip. |
| `applyElapsedMs` | `int` | `applyChanged` | Milliseconds on the **current** step. Show the slow hint past 4000. |
| `applyCancellable` | `bool` | `applyChanged` | True only while the Connection step is active. |

### Diagnostics: the input inspector

Republished at the inspector's 33 ms poll while an inspection is armed (see
`startInputInspection` below), and only when a value moved.

| Property | Type | NOTIFY | Meaning |
|---|---|---|---|
| `inputSnapshot` | `map` | `inputSnapshotChanged` | The armed slot's last input: `{ hasReport, buttons, extButtons, lx, ly, rx, ry, lt, rt, hasMotion, gyroX, gyroY, gyroZ, accelX, accelY, accelZ, hasTouch, finger0, finger0X, finger0Y, finger1, finger1X, finger1Y, touchClick, rightClick, wheel }`. The report is the one that went on the wire, after the dead zones. `buttons` are wire-button tokens (`dpadUp`, `a`, `leftShoulder`, `micMute` and so on) and `extButtons` the protocol 4 extended-button tokens (`rightPaddle1`, `misc1`, `leftPadClick`, `rightGripTouch` and so on), each in wire-bit order; `rightClick` and `wheel` are the pointer frame's right button and wheel step (120 a notch); sticks read -1..1 with +y up, triggers and touch 0..1, the gyro in deg/s and the accelerometer in g. A `has*` flag is false until the pad has produced that input, and the fields behind it are then absent. `{}` while nothing is armed. |
| `stickTest` | `map` | `stickTestChanged` | `{ phase, kind, secondsLeft }` plus, once a test has finished, `{ samples, driftLeft, driftRight, suggestedDeadzone, reachLeft, reachRight, circularityLeftKnown, circularityLeft, circularityRightKnown, circularityRight }`. `phase` is `idle` / `running` / `done`, `kind` is `drift` / `range`, and every figure is a fraction (0.12 is 12%). The tests measure the sticks as the pad sent them, before the dead zones. `samples == 0` means the pad sent nothing during the test. |

## `App` signals

| Signal | Args | Meaning |
|---|---|---|
| `stateChanged` | | Header, slot, connection or pairing state moved. |
| `readyPcsChanged` | | The count or first name in the ready PC list changed. |
| `editAddressStateChanged` | | Address validation, progress or error changed. |
| `editAddressSucceeded` | `string oldConnectionId, string newConnectionId` | Follow the new id when the address changed the saved identity. The ids can be equal. |
| `diagnosticsHostsChanged` | | Refresh the Satellite telemetry on Diagnostics and PC details. |
| `slotRatesChanged` | | 1 Hz live input rates (`gamepadHz`/`motionHz`/`directPollHz`) moved without structural slot/connection changes. |
| `telemetryChanged` | | Telemetry numbers moved (about 1 Hz). |
| `errorMessage` | `string message` | Transient one-shot failure. The shell's toast host listens; pages do not need to. |
| `discoveredChanged` | | The FOUND list moved: a scan landed, or the connection-row id set changed so the one-spot exclusion has to be re-read. |
| `scanningChanged` | | The `scanning` flag flipped. |
| `reversePairingChanged` | | A reverse-pairing transition. NOTIFY for all three `reversePairing*` properties. |
| `emulateStateChanged` | | The catalog fetch moved. |
| `themeModeChanged` | | `themeMode` moved. |
| `crashReportingChanged` | | `crashReportingEnabled` moved. |
| `crashReportChanged` | | `hasCrashReport` moved. |
| `moonlightChanged` | | Any `moonlight*` property moved. |
| `moonlightAppsChanged` | `string uuid` | The `/applist` read for one host moved: in flight, arrived, or failed. Re-pull `moonlightApps(uuid)`. |
| `updateChanged` | | Any `update*` status property moved. |
| `updatePrefsChanged` | | `updateChecksEnabled` moved. |
| `updateNotice` | `string token, string version` | `token` is `available` or `unsupported`; edge-detected, so it fires once per version per session. Periodic check failures never reach it: they live in Settings. |
| `runInBackgroundChanged` | | `runInBackground` flipped. |
| `trayAvailableChanged` | | A StatusNotifier host appeared or went away. |
| `showWindowRequested` | | The tray menu's Show item, or an activation on the item. The window must `show()`, `raise()` and `requestActivate()`. |
| `quitRequested` | | The tray menu's Quit item. The window runs its normal approved-close path; this is the only quit that bypasses no guard. |
| `onboardingNeededChanged` | | `onboardingNeeded` flipped. |
| `railCollapsedChanged` | | `railCollapsed` flipped. |
| `lightbarChanged` | | `lightbarFollowGame` flipped. |
| `keepAwakePrefsChanged` | | Any of the four keep-awake preferences moved. One signal for the group, like the update pair. |
| `deadzonesChanged` | | Deadzone device rows or their values moved. Re-pull `deadzoneDevices()`. |
| `bluetoothChanged` | | The radio presence/enabled pair moved. |
| `pairingSucceeded` | | One-shot: a connection reached `Connected` after a pair. The pairing sheet may close on it. Best effort. |
| `pairingFailed` | `string serverId, string reasonToken` | A forward PIN was rejected. `reasonToken` is `"wrongPin"` / `"versionMismatch"` / `"unreachable"` / `"pending"`. Match `serverId` against the sheet's own target before showing anything; the sheet stays open and marks the field inline. `errorMessage` also fires, and that duplication is intended. |
| `applyChanged` | | Any apply field moved. |
| `applyFinished` | `bool ok, string reasonToken, bool directFellBack` | Terminal, fired exactly once per run. `reasonToken` is `""` on success, a `bindingFailure` token on a controller refusal, or `"slotGone"` / `"hostUnreachable"` / `"cancelled"`. `directFellBack` means the Direct claim did not land and the pad streams over Standard. Raise a warning in this case. |
| `rawInputCaptured` | `string slotId, int kind, int index, int value` | A raw joystick input was observed for the slot currently capturing. `kind` is `0` axis, `1` button, `2` hat; `index` is the raw source index; `value` is the axis int16, `1` for a button, or the `SDL_HAT_*` bitmask for a hat. Fires only for the capturing slot. |
| `diagnosticsLogChanged` | | The flight recorder logged something. Re-pull `diagnosticsLog()`. |
| `controllerDbChanged` | | `controllerDb` or `controllerDbChecksEnabled` moved. |
| `testOutcomesChanged` | | An answer to "Did it work?" was recorded. Re-pull `lastTestOutcome()` and `controllerRecordFacts()`. |
| `reportReadyChanged` | | `reportReady` moved. |
| `controllerCaptureChanged` | | `controllerCapture` moved. |
| `diagnosticsMailHandedOff` | `bool viaMailClient`, `string fileName` | After `sendReport`: `true` when the mail client took the message, `false` when the `mailto:` fallback opened. Either way the file manager shows the file's folder, because `xdg-email` attaches the file for Thunderbird only; `fileName` is the file there. |
| `inputSnapshotChanged` | | `inputSnapshot` moved. |
| `stickTestChanged` | | `stickTest` moved. |
| `benchChanged` | | A bench run started, stepped, ended or was answered, or the microphone test's level moved. Re-pull `benchState()`. |

## `App` methods

### Home and session controls

`savedConnectionCards(availableOnly)` returns saved Satellite and paired
Moonlight rows keyed by `pcKey` (transport and connection ID). Pass false to
keep inventory order. Home passes true to omit full live PCs and order the
rest by confirmed local binding count, then ready and disconnected PCs.
Move retained rows in place. Populate both transports' fields in the first
list entry so a later PC can expose every role to the delegate.
`connectionModel.nonLatencyChanged` updates the
inventory. `connectionModel.latencyChanged` only patches a Satellite's
`latencyText` via `latencyTextFor(connectionId)`.

For a live binding, `bindingFeatures(slotId)` returns `toPc` and `fromPc`
feature keys using the current route and binding settings. The mic requires
an armed, unmuted input. A waiting card keeps the reason and hides live values.

`liveSessionEntries()` includes live, connecting and recovering sessions.
A remembered PC alone never creates a session.

### Slots and bindings

| Method | Args | Effect |
|---|---|---|
| `slotDetail(slotId)` | `string` → `map` | Controller identity, path, hardware capabilities, audio routes and current binding. Check `exists` first. `streaming` and `bindingFailure` match the slot's `live` and `bindingFailure` roles. |
| `lightbarEnabledFor(slotId)` | `string` → `bool` | Per-controller Follow game preference, initially true. Forwarding also requires the global `lightbarFollowGame` switch. |
| `setLightbarEnabled(slotId, followGame)` | `string, bool` | Save this controller's light bar choice immediately. |
| `bindSlot(slotId, connectionId)` | `string, string` | Bind a slot to a connection. |
| `unbindSlot(slotId)` | `string` | Unbind the slot. |
| `setSlotPath(slotId, choice)` | `string, string` | Force the slot's USB input path: `"standard"` (SDL owns the pad), `"direct"` (raw-HID claim), `"auto"` (clear the override and let the resolution policy decide). No-op when the slot has no resolvable `(vid, pid)`. The slot roles refresh on the next `stateChanged`. Gate the control on the `pathSupported` role. |
| `carriedPads(connectionId)` | `string` → `list` | The pads riding that connection, as `{ name, emulateName }` rows: the manifest a Forget confirm shows before it drops them. |
| `slotOrdinal(slotId, connectionId)` | `string, string` → `int` | 1-based position of the slot among the pads riding that connection, `0` when it rides none. The same join as `carriedPads`, so the two always agree. |
| `availableConnectionsForSlot(slotId)` | `string` → `list` | Connections this slot may bind to, as `{ connectionId, label, dotColor, glyph }`. Computed by the pure `reducer::connectionsVisibleInPicker`: connections bound to another slot are excluded, live unbound ones are offered, and the slot's own current binding is held over even when offline. Read it once when a chooser opens; there is no NOTIFY. Gate a Bind button on this list being non-empty, not on `connectionModel.count`. |

### Emulation types

Two families: keyed on an existing binding, and keyed on a destination for a pad
that is not bound yet. The setup wizard and the binding editor need the second,
because the slot-keyed reads vend nothing before a binding exists.

| Method | Args | Effect |
|---|---|---|
| `refreshEmulate(slotId)` | `string` | Kick a best-effort catalog refresh for the slot's bound satellite. |
| `emulateTypes(slotId)` | `string` → `list` | Offerable types as `{ type:int, slug, name, shortName, description, known:bool }`. Empty when the slot is unbound or no catalog is cached. |
| `emulateCurrentType(slotId)` | `string` → `int` | The wire type id to pre-select: user override, else hardware class, else Xbox. |
| `refreshEmulateForHost(connectionId, force)` | `string, bool = false` | The destination-keyed refresh. Serves directly from the 30 s fresh cache unless `force` is true (e.g. an explicit Retry click). |
| `emulateTypesForHost(connectionId)` | `string` → `list` | The destination-keyed type list, same shape. |
| `emulateCurrentTypeForHost(connectionId, slotId)` | `string, string` → `int` | The destination-keyed pre-selection. |
| `setControllerType(slotId, type)` | `string, int` | Apply the choice and re-attach the slot so the new descriptor is sent. |

### Discovery, connect, pair

| Method | Args | Effect |
|---|---|---|
| `connectionDetail(connectionId)` | `string` → `map` | PC identity, address, `canEditAddress`, slot occupancy, capabilities and live telemetry. Satellite details include the `hostBackend` and `backendAvailable` roles described below. |
| `liveSessionEntries()` | → `list` | Session popover rows in descending severity. `yourSlots` matches the PC card and details. Moonlight uses local bindings because it sends no occupancy report. |
| `editConnectionAddress(connectionId, rawAddress, udpPort, name)` | `string, string, int = 0, string = ""` → `bool` | Edit a saved Satellite or Moonlight PC. A zero UDP argument selects the Satellite default. False means rejection. Listen for `editAddressSucceeded` and `editAddressStateChanged` for completion. |
| `cancelEditConnectionAddress()` | | Cancel the pending edit and clear the error. |
| `clearEditConnectionAddressState()` | | Clear the address editor error while idle. |
| `startDiscovery()` | | Begin a satellite discovery scan. |
| `isScanning()` | → `bool` | Point-in-time scan flag. Prefer the reactive `scanning` property for bindings. |
| `discoveredServers()` | → `list` | The FOUND list as an explicit re-pull. Prefer the reactive property. |
| `toggleAllMics()` | | The mic chip's click: mutes every armed slot when `micIndicator` is `live`, unmutes every armed slot when it is `muted`, a no-op when `hidden`. All-or-nothing, like the chip's one state; each slot goes through the same door as `toggleSlotMicMute`. |
| `discoverySourceFor(serverId)` | `string` → `string` | The discovery-source label, addressable by id. |
| `connectByServerId(serverId)` | `string` | Connect to the discovered server with that stable id. Resolved out of the live list, so it cannot act on a stale index; a no-op when not found. |
| `reconnectConnection(connectionId)` | `string` | Reconnect a **remembered** satellite without a rescan and without re-pairing; the key persists. If the id is in the current scan it connects the fresh endpoint, otherwise it kicks a discovery relearn and tries the last-known endpoint now. Gate on the row **not** being `liveLink`. |
| `disconnectConnection(connectionId)` | `string` | Graceful disconnect of a live session **without** forgetting: the row and the pairing key survive. Gate on the row's `liveLink`. |
| `forgetConnection(connectionId)` | `string` | Forget a remembered connection: unbinds its slots and drops the key, the PIN and the row. |
| `pairByServerId(serverId, pin)` | `string, string` | Submit the satellite's PIN (`satellitePinDigits` digits) for the discovered server with that stable id. Watch `pairingFailed` and `errorMessage` for failure, `isPairingInFlight` for the spinner. |
| `isPairingInFlight(serverId)` | `string` → `bool` | A pair request is in flight for that server id. |
| `clearPairingTarget()` | | Drop the one-shot pairing trigger. Call before opening the pairing sheet to avoid re-entry. |
| `requestReversePairing(serverId)` | `string` | Start host-initiated pairing: the dish shows a 4-digit PIN and the operator approves on the satellite. Retries mint a distinct fresh code. |
| `cancelReversePairing()` | | Abort an in-flight reverse pair. Safe when idle. |
| `abandonPairing()` | | Cancel in-flight reverse pairing and remove any transient unpaired connection entry. |

### Moonlight hosts

| Method | Args | Effect |
|---|---|---|
| `scanMoonlight()` | | Begin a Moonlight host scan; watch `moonlightScanning`. |
| `addMoonlightHost(address, name)` | `string, string` | Add a host by the IP or host name the user typed, with the standard 47989/47984 ports. `name` is optional. |
| `pairMoonlight(uuid)` | `string` | Start pairing; `moonlightPairingPin` is the PIN the user types into the host's UI. The PIN is minted in C++ because it is security relevant. |
| `cancelMoonlightPairing()` | | Abort a pairing in progress. |
| `forgetMoonlight(uuid)` | `string` | Forget the host. |
| `probeMoonlightHost(uuid)` | `string` | Ask the host whether it is reachable, still paired and still itself. Client-initiated by definition: call it on entering a screen and before starting a session. Nothing polls. |
| `refreshMoonlightApps(uuid)` | `string` | `GET /applist`. HTTPS and paired-only, so an unpaired host reports a failure rather than an empty list. Fires `moonlightAppsChanged`. |
| `moonlightApps(uuid)` | `string` → `list` | The app rows, `{ id, title }`. |
| `setMoonlightApp(uuid, appId, appName)` | `string, string, string` | The app the next session on this host will run. Per host, not per binding: only the binding that creates a session picks one. |
| `quitMoonlightApp(uuid)` | `string` | End whatever the host is running, ours or another device's. The way out of "an app is already running" when the host will not hand it over. |
| `isMoonlightHost(hostId)` | `string` → `bool` | `hostId` names a Moonlight host rather than a satellite. |
| `moonlightSession(uuid, slotId)` | `string, string` → `map` | Everything the Moonlight session section renders for one host seen from one binding (`slotId` may be empty for a binding that does not exist yet): `{ state, blocksApply, hostName, appId, appName, controllers, controllerNumber, trust, pairingReason, refusal }`. `state` is one of the lowercase tokens in `core/moonlight/MoonlightSessionUi.h`, which QML localizes. `pairingReason` is `""` unless `state` is `pairingRefused`, and then it is the `pairingFinished` token that says which refusal it was. |
| `moonlightResolvedType(slotId, candidateType)` | `string, int` → `int` | What Auto resolves to for this pad: a source with a gyro or accelerometer becomes PlayStation, everything else Xbox. Returns the wire type byte. |
| `moonlightBoundHost(slotId)` | `string` → `string` | The Moonlight host this slot drives, or `""`. |
| `moonlightBindingType(hostId, slotId)` | `string, string` → `int` | The type a Moonlight binding sends: the pick stored for this pad on this host, Auto while it has none. Per binding, never the host's last pick. |
| `setMoonlightControllerType(uuid, type)` | `string, int` | The host's own seed for the next binding's type pick. |
| `bindMoonlight(slotId, uuid)` | `string, string` | Route the slot's live input to a Moonlight host. |
| `unbindMoonlight(slotId)` | `string` | Stop routing the slot to its Moonlight host. |

**Both pairing paths run at once.** Forward pairing is the operator reading a
PIN off the dish and typing it here. Reverse pairing is the inverse: the dish
shows a PIN and the operator approves on the satellite. The sheet runs both
simultaneously, and no tap gates either one.

On open it calls `cancelReversePairing()` (a stale phase from an earlier sheet
must not leak in) and then `requestReversePairing(server.id)` immediately, so
the operator is notified the moment the sheet opens. The 4-digit field stays
typeable throughout as the live fallback, submitting through `pairByServerId`.
Show the reverse block only while `reversePairingPhase !== "idle"`: an
unresolvable id leaves the phase idle and the sheet degrades to forward-only,
which is what a parked target whose satellite has left the scan looks like. On
`"approved"`, close. On `"declined"` or `"timedout"`, show the reason and offer
a new code. The poll budget is about two minutes, and a momentary network blip
during the wait does not abort it.

### Input tuning

| Method | Args | Effect |
|---|---|---|
| `deadzoneDevices()` | → `list` | Per-device rows `{ id, name, hasGyro, stickFlat, triggerFlat, forwardMotion }`. Re-pull on `deadzonesChanged`. |
| `setDeadzones(deviceId, stickFlat, triggerFlat)` | `string, int, int` | Persist the per-device override and push it into the live processor. |
| `setMotionEnabled(deviceId, on)` | `string, bool` | Persist motion forwarding, keyed by device id. |
| `motionEnabledFor(slotId)` | `string` → `bool` | The read seam for the same flag. A binding draft seeds from this rather than from the default, so applying cannot silently re-enable gyro the user turned off. |
| `slotRemap(slotId)` | `string` → `map` | The slot's effective raw-joystick remap: the stored override, else the default layout. Returns `{}` for a slot with no resolvable identity, which includes SDL-recognised game controllers and USB-direct synthetics. See the shape below. |
| `assignSlotInput(slotId, target, kind, index)` | `string, string, int, int` | Apply a capture result through the pure `withAssignment` helper and persist it. The store pushes into the live bridge, so it takes effect on the next report with no re-attach. |
| `setSlotInvert(slotId, which, on)` | `string, string, bool` | Flip a stick Y-invert flag. `which` is `"leftY"` or `"rightY"`. |
| `resetSlotRemap(slotId)` | `string` | Drop the stored override and clear it in the live bridge. |
| `startInputCapture(slotId)` | `string` | Arm capture and point the filter at that slot. Calling it for another slot re-points the filter. An axis fires only on a deliberate move, buttons on press, hats on a non-centred direction, so a resting pad never self-assigns. |
| `stopInputCapture()` | | Disarm capture. Call it when the user leaves the page. Safe when idle. |

`slotRemap` returns, with every index a raw source index and `-1` meaning
unassigned:

```js
{
  a, b, x, y,
  dpadUp, dpadDown, dpadLeft, dpadRight,
  leftShoulder, rightShoulder, back, start, leftThumb, rightThumb,   // int
  leftStickX, leftStickY, rightStickX, rightStickY, hatIndex,        // int
  leftTrigger, rightTrigger,        // { kind: "axis"|"button", index: int }
  invertLeftY, invertRightY         // bool
}
```

`assignSlotInput`'s `target` is one of `a`, `b`, `x`, `y`, `dpadUp`,
`dpadDown`, `dpadLeft`, `dpadRight`, `leftShoulder`, `rightShoulder`, `back`,
`start`, `leftThumb`, `rightThumb`, `leftStickX`, `leftStickY`, `rightStickX`,
`rightStickY`, `leftTrigger`, `rightTrigger`. Pass `kind` and `index` through
from `rawInputCaptured` verbatim. A trigger target tags its source from `kind`:
an axis capture becomes an analogue axis, a button capture becomes digital
full-scale-on-press. A hat capture on a dpad target routes the dpad to that hat;
a button capture routes that direction to the button. An unknown `target` is a
no-op, for forward compatibility.

The Configure-controls page drives that set in one shape. On open, read
`slotRemap(slotId)` and render which raw source each output reads plus the
invert toggles; `{}` means this slot takes no raw-joystick remap, so show the
not-remappable note instead. To reassign an output, call
`startInputCapture(slotId)`, prompt for the input, and on
`rawInputCaptured(slotId, kind, index, value)` call
`assignSlotInput(slotId, target, kind, index)` for the output being edited, then
`stopInputCapture()` and re-pull `slotRemap`. Always call `stopInputCapture()`
when leaving the page, or capture keeps streaming.

### Capability

```qml
App.capabilityForCandidate(slotId, type, hostKind, hostId,
                           desiredPath, motionOn, rumbleOn, touchpadMode,
                           micOn, speakerOn)
```

`hostKind` is `"satellite"`, `"bluetooth"` or `"moonlight"` (a Moonlight destination waits on no catalog: the type layer is a fixed table and the host layer always carries). `hostId` is the stable satellite
id, and `""` means no destination chosen. `desiredPath` is `"standard"` or
`"direct"`. `touchpadMode` is `0` off, `1` pad, `2` mouse.

It returns seven rows in the fixed render order
`gamepad · triggers · motion · touchpad · mouse · rumble · lightbar`, each:

```js
{ feature, inOk, linkOk, typeOk, hostOk, verdict, failingLayer, hasFailingLayer }
```

`feature`, `verdict` and `failingLayer` are lowercase tokens. The C++ never
vends a sentence; QML localizes.

| `verdict` | Meaning | Render |
|---|---|---|
| `available` | Every layer carries it and the user has it on. | check, `Theme.success` |
| `unavailable` | A layer refuses it. `failingLayer` names the **first**: `input`, `link`, `type` or `host`. | cross, plus the reason line for that layer |
| `off` | Every layer carries it and the **user** switched it off. | "Off", plus a pointer at the switch |
| `pending` | The host or its catalog is unresolved. | em dash. **Never a cross**: a guessed "unsupported" is worse than no table. |

| Method | Returns |
|---|---|
| `typeFeatureSummary(hostId, type)` | `[{ feature, supported }]` for the type-preview pills. Empty while the catalog is unresolved. |
| `catalogResolvedFor(hostId)` | `false` means every capability row reads `pending`. |

### Host accounting, and the stale-slot-id trap

| Method | Returns |
|---|---|
| `hostBoundSlotCount(connectionId)` | Local bindings, including requests awaiting confirmation. Used for displacement checks and Moonlight occupancy. |
| `hostSlotCapacity()` | `4`. Compose "\<n\> slots free" in QML, and **never assert a slot number before `applyBinding` allocates one**. |
| `displacedSlotName(connectionId)` | The pad a bind would push off a full host; `""` when there is room. |
| `resolveSlotIdForBind(slotId)` | The slot id re-resolved by `(vid, pid)`; `""` when the pad is gone. A Direct claim **retires** the framework slot id and publishes a synthetic twin, so an id a page opened with can be stale by the time the user presses Bind. |
| `isVerifiedModel(slotId)` | The raw-HID report layout for this model is known rather than guessed. Drives the Direct card's "Layout guessed" chip. Always `false` over Bluetooth. |

### Draft settings

| Method | State |
|---|---|
| `touchpadModeFor(connectionId)` → `"off"` / `"pad"` / `"mouse"` | Real. Per-satellite store; `"pad"` when never picked, the routing the runtime forwards then. A stored mouse pick reads `"off"` while mouse mode is unavailable, which it is on this client. |
| `setTouchpadMode(connectionId, mode)` | Real. |
| `steamTrackpadsFor(slotId)` → `"none"` / `"2015"` / `"2026"` | Real. Which Steam Controller's trackpads the slot's pad has (the Direct model table); `"none"` for every other pad. A slot with trackpads shows the Trackpads row instead of the host's Touchpad routing, and its Apply leaves the host's touchpad pick alone. |
| `trackpadPickFor(slotId)` → `"stick"` / `"pad"` / `"mouse"` / `"off"` | Real. The pick in force: the per-slot store where the model offers it, else the model's default (2015 `stick`, 2026 `pad` when the bound type has a touch surface, else `off`), held to what the bound type and host carry. |
| `trackpadPickChoicesFor(slotId)` → list of pick tokens | Real. What the picker lists: the 2015 pad's four, the 2026 pad's three (no `stick`: it has a real right stick), without `mouse` while mouse mode is unavailable on this client. Empty for a pad with no trackpads. |
| `trackpadPickDraftModeFor(slotId)` → `0` / `1` / `2` | Real. The draft `touchpadMode` the pick in force stands for, so the capability matrix shows a Steam slot's surface as its pick says. |
| `setTrackpadPick(slotId, pick)` | Real. Persists the pick, hands it to the pad's decoder and re-declares the slot. A token outside the four is ignored. |
| `touchpadRoutingFor(slotId)` → `"off"` / `"pad"` / `"mouse"` | Real. What the slot's binding declares, from the runtime's own answer: a satellite descriptor's touchpad mode, or for a Moonlight binding whether its arrival carries the touchpad (`"pad"`). The binding strip reads this, never the pick. |
| `rumbleEnabledFor(slotId)` | Real. Per-slot store; `true` when never switched. A draft seeds from it, so applying cannot silently turn rumble back on. |
| `setRumbleEnabled(slotId, on)` | Real. Off stops the slot's motors at once and turns every rumble a host sends it into a stop; the descriptor still offers rumble, as on Android. |
| `micEnabledFor(slotId)` → `bool` | Real. Controller audio, persisted per slot like motion. Defaults **off**: capture is opt-in per binding. |
| `setMicEnabled(slotId, on)` | Real. |
| `speakerEnabledFor(slotId)` → `bool` | Real. Defaults **on**. |
| `setSpeakerEnabled(slotId, on)` | Real. |

### Apply

```qml
App.applyBinding(slotId, connectionId, type, desiredPath,
                 motionOn, rumbleOn, touchpadMode, micOn, speakerOn)
App.cancelApply()
```

`applyBinding` commits the draft from the setup wizard or the binding editor.

1. Resolve the current slot id. Return `"slotGone"` immediately if the pad
   went away.
2. Allow **20 s** for a USB path change. If a Direct claim times out,
   continue on Standard and report `directFellBack`.
3. Save the selected type, motion and touchpad mode before binding. The Xbox
   type is `0`. A type of `-1` leaves the saved selection alone.
   The touchpad mode applies to every pad on the same PC.
   `BindingDraft.touchpadKeep` leaves it unchanged.
4. Allow **8 s** for Satellite to accept that slot's descriptor. A retry
   sends the same descriptor again after a refusal. Moonlight saves the
   binding locally and has no controller acknowledgement.
5. Emit `applyChanged()` on every move and `applyFinished(...)` exactly once.

`cancelApply()` is accepted only while `applyCancellable`. It restores the
previous binding and reverts any Direct claim started by the cancelled run.
On failure, keep the draft open and offer a retry. Home shows Checking
while a connected Satellite is applying the controller.

### Bluetooth, licenses, onboarding, links, settings, updates, crash report

| Method | Effect |
|---|---|
| `refreshBluetoothState()` | Re-probe the radio. Cheap, and emits only on a real change. |
| `openBluetoothSettings()` | Open the desktop's Bluetooth settings, via the XDG settings portal. |
| `licenses()` | The bundled third-party manifest as `{ name, version, license, url }`. Unnamed entries are dropped. |
| `markOnboardingComplete()` | Persist the welcome-completed flag. `onboardingNeeded` then flips false. |
| `openExternalUrl(url)` | Open a URL through the shared `ExternalLink` path; a failure raises `errorMessage`. Not a raw `Qt.openUrlExternally`. |
| `setThemeMode(mode)` | Apply an appearance mode. Also available as the `themeMode` property write. |
| `setCrashReportingEnabled(on)` | Also available as the property write. |
| `setRunInBackground(on)` | Also available as the property write. |
| `requestWindowClose()` | Returns true when the shell should `hide()` the window instead of quitting. **Not a query**: the first call that answers true spends the one-time "Dish is still running" desktop notification. Call it exactly once per close intent. |
| `setWindowVisible(visible)` | Report the window's visibility; the tray item is derived from it. |
| `setRailCollapsed(collapsed)` | Also available as the property write. |
| `setLightbarFollowGame(on)` | Also available as the property write. |
| `setKeepAwakeMode(mode)` | Also available as the property write. |
| `setKeepAwakeTimeoutMinutes(minutes)` | Also available as the property write. |
| `setKeepDisplayAwake(on)` | Also available as the property write. |
| `setKeepAwakeWithLidClosed(on)` | Also available as the property write. |
| `setControllerDbChecksEnabled(on)` | Also available as the property write. |
| `setUpdateChecksEnabled(on)` | Also available as the property write. |
| `checkForUpdatesNow()` | Run one update check now. |
| `skipUpdate()` | Skip the offered version. |
| `openReleaseNotes()` | Open the release notes, or the releases page when the manifest carried no notes URL. |
| `crashReportText()` | The redacted crash report, exactly as it would be sent. Shown before any send so the user approves what leaves the machine. |
| `copyCrashReport()` | Put that same text on the clipboard. |
| `openCrashIssue()` | Open a prefilled GitHub issue in the browser. Nothing is uploaded by Dish itself: the browser is the transport and the user submits. |
| `discardCrashReport()` | Delete the log, which is what makes the crash-report card go away. |

The setter invokables exist alongside the property writes because QML can only
assign a `WRITE` accessor, and the pages call these as functions.

### Diagnostics

Read by the Diagnostics page (Settings, then Diagnostics) and its input
inspector. Every row is tokens and numbers, shaped in
[`DiagnosticsMaps.h`](../src/qml/DiagnosticsMaps.h); the page localizes. The
ack-fed numbers read `-1` until a session's first enriched heartbeat ack, and
epoch and controller agreement read `unknown` until then. An explicit driver
failure can arrive before the first heartbeat.

| Method | Returns / effect |
|---|---|
| `diagnosticsHosts()` | One card per remembered or live satellite, in Connections order: `{ id, label, ip, udpPort, chip, dotColor, live, offeredProtocol, settledProtocol, compat, appliedEpoch, hostEpoch, epoch, confirmedControllers, hostControllers, controllers, backend, activeControllers, missedAcks, rttSamples, rttCapacity, rttP50Ms, rttP99Ms, oneWayMs, mouseControl, hostMic, hostSpeaker, hostHaptics }`. `chip`, `dotColor` and `compat` are the Connections row's tokens. `epoch` compares the host's epoch with the one this client applied and `controllers` the host's active controller indices with the ones it confirmed, each `unknown` / `inStep` / `diverged`. `backend` uses the `hostBackend` vocabulary below. The round trips are the session's 64-ping window; `oneWayMs` is half the median. Re-pull on `telemetryChanged`. |
| `bindingDiagnostics(slotId)` | `{ bound: false }` for an unbound slot, `{}` for an unknown one, else `{ bound, hostKind, hostId, hostLabel, declared, controllerIndex, type, advertised, touchpadMode, confirmed, streaming, touchpadPick, capabilities, solvedType, typeName }`. `hostKind` is `satellite` or `moonlight`. The wire side (`declared` and the fields after it) is a satellite descriptor's: `advertised` is its caps as `capabilityForCandidate` feature tokens plus `hapticAudio` and `extendedButtons`, `touchpadMode` the declared mode (`off` / `ds4` / `mouse`), `confirmed` whether the host applied it, `streaming` `unknown` / `yes` / `no` off the host's bitmap; a Moonlight binding reports nothing back, so it reads undeclared. `capabilities` is `capabilityForCandidate` solved for the binding's own stored type (`solvedType`; for a Moonlight binding the pick stored for the pad on that host, never the host's last pick), path, toggles and touchpad pick (`touchpadPick`, `0` off / `1` pad / `2` mouse). `typeName` is a satellite type's catalog short name, which a type-layer reason names; a Moonlight type is named from `solvedType` by the Moonlight type table. |
| `diagnosticsLog()` | The flight recorder, oldest first, at most 200 events for this run: `{ atMs, kind, subject, from, to, path, failure, host }`. `kind` is `linkAppeared` / `linkChanged` / `linkRemoved` / `padAttached` / `padDetached` / `padNeedsReplug` / `padRestoreStuck` / `padDirectFailed` / `padBound` / `padUnbound`; `subject` is the host's label or the pad's name. `from` and `to` are chip tokens (a link that appeared has only `to`), `path` is `usbStandard` / `usbDirect` / `bluetooth`, `failure` a `directFailure` token, `host` the label a pad was bound to or left. `atMs` is wall-clock milliseconds. |
| `copyToClipboard(text)` | Put the text on the clipboard. |
| `checkControllerDbNow()` | One controller database check now. Refused while `controllerDbChecksEnabled` is off, and both buttons that call it are disabled then. |
| `controllerRecordFacts(slotId)` | The record the slot's pad was matched to at its attach: `{ matched }` and, when matched, `{ recordId, name, hint, family, chip, inert, mismatches, issues }`, plus `{ lastWrite, lastTest }` for every slot. `chip` is `verified` / `guessed` / `flagged`; `inert` means only the name and the notes apply on this PC; `mismatches` are the expect check's lines in the contract's form; `issues` are `{ id, title, body }` for this transport on this PC model and kernel. `lastWrite` is `{}` or `{ route, reportId, ok, err, atMs }` (`interruptOut` / `setReport`, two hex digits, an `errno` name such as `EPIPE` or `""`), `lastTest` `{}` or `{ test, result, atMs }`. Words come from the database's strings in the UI language, English where it has none. Re-pull on `stateChanged`, `telemetryChanged` and `testOutcomesChanged`. |
| `lastTestOutcome(slotId)` | `{}` before any answer, else `{ test, result, atMs }`. |
| `diagnosticsControllers()` | One row per controller for the mail's summary and the report's controller picker: `{ slotId, name, recordId, chip, usbDirect, bluetooth }`, `recordId` and `chip` `""` for a pad no record lists. |
| `saveDiagnostics()` | Writes `dish-diagnostics-dish-linux-<yyyyMMdd-HHmmss>.json` under `~/.local/share/TinkerNorth/Dish/diagnostics` and opens that folder in the file manager. Returns the path, `""` when it could not be written. |
| `prepareReport()` | "Report a problem" / "Ask a question" opened: asks every live Satellite for its own snapshot of the session (`GET /api/connections/{id}/diagnostics`, two seconds at most) and reads the PC's power and thermal facts from sysfs. `reportReady` turns `true` when every answer is in. |
| `reportPreview(category, text, slotId)` | The file as `sendReport` would write it, as text. `category` is `notRecognised` / `noFeedback` / `connection` / `audio` / `other` / `question`, `text` the person's words, `slotId` the controller it concerns or `""`. |
| `captureController(slotId)` | "Capture this controller" for a Direct pad: arms its claim's read loop to keep its next twenty input reports, then polls ten times a second for two seconds at most; the pad's USB descriptors (sysfs `descriptors`), its manufacturer and product strings, its report descriptor and the reports it sent are kept for the run and written, as `capture` in format `usb-descriptors-v1`, only into a report whose `slotId` is this pad. `false` for a pad with no live Direct claim, or while a capture runs. |
| `sendReport(category, categoryWords, text, slotId, summary)` | Writes the file with the report in it, then runs `xdg-email` to open the person's mail app addressed to `support@tinkernorth.com` with the file attached (only Thunderbird attaches it), or the `mailto:` fallback where it cannot, and shows the file's folder either way: subject `Dish support: <categoryWords> · Dish for Linux <version> on <model>`, body `text`, a blank line, then `summary` (the Diagnostics page's summary in the person's language). `false` when the file could not be written or the last mail's `xdg-email` has not answered yet; `diagnosticsMailHandedOff` follows. |
| `startInputInspection(slotId)` | Arm the inspector on one slot: `inputSnapshot` and `stickTest` republish until `stopInputInspection()`. Arming another slot re-points it and drops the last slot's stick test. |
| `stopInputInspection()` | Disarm. Call it when the page goes away. Safe when idle. |
| `startStickTest(kind)` | `"drift"` (hands off the sticks for three seconds) or `"range"` (full circles for eight). Replaces the last result; ignored while nothing is armed. Each is a bench run of its own, `stick.drift` or `stick.range`, asked about once its capture ends; leaving the inspector mid-test drops the run unasked. |
| `benchItems(slotId)` | The items the slot's pad is offered on the path it is on now, by token, in this order: `rumble`, `triggerRumble`, `lightbar`, `playerLeds`, `adaptiveTriggers`, `micLamp`, `speaker`, `haptics`, `microphone`, `sticks`. An item the path cannot carry is absent (`tests/PARITY.md` §5b says why). Re-pull on `stateChanged`. |
| `startBenchTest(slotId, test)` | Starts a test by its outcome name: `rumble.weak` / `rumble.strong` / `rumble.both`, `triggerRumble.left` / `.right` / `.both` (48000 for 400 ms), `lightbar.cycle` (red, green, blue, 400 ms each), `playerLeds.cycle` (masks `01` to `10`, 400 ms each), `trigger.pulse` (full rigid resistance, 2 s), `lamp.on` / `lamp.pulse` (2 s), `tone.play` / `haptics.play` (the 800 ms test tone on the pad's speaker pair or its actuator pair) or `mic.level` (the pad's microphone level, up to 8 s). Straight to the pad, ungated by the binding's switches. A test started while another runs ends that one first, unasked; a state surface goes back to the game's last value, or dark and off where the game never set one. A name the contract does not list, or an item the pad is not offered, starts nothing. |
| `stopBenchTest(slotId)` | Ends the running test now, as if it had run its course: the microphone's level before its 8 s are up. |
| `answerBenchTest(slotId, worked)` | The answer to "Did it work?" for the slot's ended test: kept as `{ test, worked / didNotWork, the time the test ended }`, the last twenty per slot, for this run. One answer per run; ignored while none is awaited. |
| `benchState(slotId)` | `{ running, asking, unavailable, micMeter, micPeak }`: the running test, the ended one awaiting its answer and the last one whose audio endpoint would not open, each an outcome name or `""`; the microphone test's meter and peak as whole percents. Re-pull on `benchChanged`. |

## `SlotListModel`, bound as `App.slotModel`

A `QAbstractListModel`, one row per controller slot. It emits minimal
`rowsInserted` and `rowsRemoved` on a count change, and `dataChanged` scoped to
the moved roles on an in-place update, so a `ListView` never resets on a quiet
telemetry tick.

### Identity and binding

| Role | Type | Meaning |
|---|---|---|
| `slotId` | `string` | Stable slot id. |
| `name` | `string` | Display name, for example "DualSense". |
| `bound` | `bool` | The slot is bound to a connection. |
| `boundConnectionId` | `string` | The bound connection id; `""` when unbound. |
| `boundLabel` | `string` | Bound server label; `""` when unbound. |
| `emulateName` | `string` | Resolved emulation-type short name for the "as DualShock 4" suffix. Empty means omit the suffix. |
| `live` | `bool` | The bound session is connected and Satellite confirmed a live virtual controller for this slot. Moonlight uses the live control stream. |
| `bindingFailure` | `string` | The current controller refusal, one of `"backendUnavailable"`, `"busy"`, `"replugFailed"` or `"bindRejected"`. Empty while pending, after success or when disconnected. A failed type change can leave the previous virtual controller live. |
| `dotColor` | `string` | `"success"` / `"warning"` / `"muted"`. |
| `registering` | `bool` | A connected Satellite has yet to answer this controller's attach. Show Checking until the reply arrives. |
| `bindable` | `bool` | The slot can carry a binding. `false` for the card of a Steam Controller receiver, which stands for the receiver and not for a pad: it carries the path control only, and each connected controller has a card of its own for its binding and type pick. Offer no bind entry, no wizard pick and no "not bound" state on it. |

### Hardware

| Role | Type | Meaning |
|---|---|---|
| `usbDirect` | `bool` | The slot is a USB-direct raw-HID synthetic. |
| `bluetooth` | `bool` | The pad is connected over Bluetooth, classic or BLE, classified at attach from the device path. Swap the card's glyph family to the `bluetooth*` set and show the Bluetooth transport chip. Always `false` for a USB-direct synthetic, and a Bluetooth slot is never `pathSupported`. |
| `remappable` | `bool` | A raw-joystick SDL pad whose DirectInput routing may be remapped. `false` for synthetics, the virtual slot, and SDL-recognised game controllers, which use SDL's own mapping. Gate the Configure-controls entry on this. |
| `hasTriggerEffects` / `hasTriggerRumble` | `bool` | Adaptive trigger effects and trigger motors are separate hardware capabilities. |
| `hasMicRoute` / `hasSpeakerRoute` / `hasHapticRoute` | `bool` | Local microphone, speaker and haptic audio routes for the current transport. |
| `hasMotion` | `bool` | The hardware has a gyro or accelerometer. |
| `hasLightbar` | `bool` | The hardware has an RGB LED. Show the Lightbar chip only when true. |
| `hasTouchpad` | `bool` | The pad reports a touch surface. Gates **both** the touchpad and the mouse capability rows, because mouse is a routing of the touchpad. |
| `verifiedModel` | `bool` | The raw-HID fast lane knows this model's report layout. Always `false` over Bluetooth. |
| `batteryLevel` | `int` | 0 to 100 percent, or `255` for unknown. |
| `batteryStatus` | `int` | Wire status: `2` charging, `3` full, `4` wired; anything else is discharging or unknown. |
| `batteryKnown` | `bool` | `batteryLevel != 255`. Show the battery chip only when true. |

### Rates

| Role | Type | Meaning |
|---|---|---|
| `gamepadHz` | `int` | Report-rate value. |
| `gamepadHzLive` | `bool` | The rate is a live measurement (USB-direct) rather than a peak estimate. |
| `gamepadHzShown` | `bool` | Whether to show the gamepad-rate chip. |
| `motionHz` | `int` | IMU sample rate. |
| `motionHzShown` | `bool` | Whether to show the motion-rate chip. |
| `pollHz` | `int` | Measured USB-direct poll rate (URB completion rate). |
| `pollHzShown` | `bool` | Whether to show the poll-rate chip. |

The `*Shown` and `*Live` booleans come from the pure `SlotLiveStats` mapper.
Do not format the numbers yourself; `Kit.LiveStat` owns rate and latency
formatting for the whole app.

### USB path

| Role | Type | Meaning |
|---|---|---|
| `pathPhase` | `string` | FSM phase token: `"routed"` / `"claiming"` / `"direct"` / `"awaitingFramework"` / `"restoreStuck"` / `"needsReplug"`. |
| `desiredPath` | `string` | The path the toggle reads as selected: `"standard"` or `"direct"`. `"auto"` is a `setSlotPath` input only; it resolves to one of these and never appears here. |
| `pathSupported` | `bool` | The device is raw-HID claimable. Show the path control only when true. An Xbox pad has no such path (xpad publishes no hidraw node), and a Bluetooth-connected pad never does, because the claim is USB-only. |
| `claimInProgress` | `bool` | `pathPhase === "claiming"`. Disable the toggle and show a spinner. |
| `directFailure` | `string` | Last Direct-claim failure token: `"permissionDenied"` / `"busy"` / `"initFailed"` / `"dropped"`, or `""`. Drives the inline note together with the `needsReplug` and `restoreStuck` phases. |
| `waitingForController` | `bool` | A Steam Controller receiver read directly while none of its controllers is connected. Show the waiting note; `claimInProgress` is `false` meanwhile. Each connected controller has a card of its own, and this one leaves while any is. |

### The bound-satellite join

Binding and controller cards join each slot to its destination by
`boundConnectionId`. The Satellite fields are empty or zero when no row matches.

| Role | Type | Meaning |
|---|---|---|
| `isMoonlightBinding` | `bool` | This destination is a Moonlight PC. |
| `bindingSlotOrdinal` | `int` | One-based slot position, zero until known. |
| `bindingHostCapacity` | `int` | Slot limit for this destination. Moonlight has four slots. |
| `satMaxControllers` | `int` | Satellite controller limit. |
| `satYourSlots` / `satOtherSlots` | `int` | Occupancy for this client and for other clients. |
| `satSessionFailure` / `satCloseReason` | `string` | Current session failure and last close reason tokens. |
| `satIp` | `string` | Bound satellite ip. |
| `satLinkState` | `string` | Link-state token. |
| `satChip` | `string` | Status-chip key. |
| `satDotColor` | `string` | `"success"` / `"primary"` / `"warning"` / `"muted"`. |
| `satGlyph` | `string` | `"satelliteBase"` / `"satelliteConnected"` / `"satelliteOff"`. |
| `satLatencyText` | `string` | Pre-formatted latency. |
| `satLatencySamples` | `int` | RTT samples in the window. Gate the wire's latency half on `satLatencySamples > 0 && (satLinkState === "connected" \|\| satChip === "unstable")`. |

The satellite cell's display name is the existing `boundLabel` role.

## `ConnectionListModel`, bound as `App.connectionModel`

One row per derived connection: the remembered set joined with live link state.
Same minimal-signal behaviour as the slot model.

| Role | Type | Meaning |
|---|---|---|
| `connectionId` | `string` | Stable connection id. |
| `label` | `string` | Server name, or the ip when the name is empty. |
| `ip` | `string` | IPv4 address. |
| `udpPort` | `int` | UDP stream port. |
| `linkState` | `string` | `"found"` / `"stale"` / `"saved"` / `"ready"` / `"connecting"` / `"connected"` / `"unstable"`. |
| `chip` | `string` | Status key for `"found"` / `"needsPairing"` / `"offline"` / `"ready"` / `"connecting"` / `"online"` / `"unstable"` / `"driverUnavailable"`. A live PC with `backendAvailable == 0` shows the driver warning and keeps Disconnect available. |
| `dotColor` | `string` | `"success"` / `"primary"` / `"warning"` / `"muted"`. |
| `glyph` | `string` | `"satelliteBase"` / `"satelliteConnected"` / `"satelliteOff"`. |
| `boundSlotId` | `string` | Slot bound to this connection; `""` when unbound. |
| `liveLink` | `bool` | The link is actively streaming (`Connected` or `Unstable`). **Gates the per-row buttons**: enable `disconnectConnection` only when `liveLink`, and `reconnectConnection` only when not. |
| `latencyText` | `string` | Pre-formatted one-way latency, for example `"~3.4 ms"`. Median heartbeat RTT halved, over a sliding 64-ping window, refreshed about 1 Hz. `""` until a live session has samples, and `"<1 ms"` below the millisecond, never `"~0.0 ms"`. |
| `latencySamples` | `int` | RTT samples in the window, 0 to 64. Gate the latency caption on `linkState === "connected" && latencySamples > 0`. |
| `tier` | `string` | The link-tier token, `fastest` for every satellite row (`core/reducer/LinkTier.h`). Resolve the word and tone through `LinkVocabulary.tierText/tierTone`. |
| `hostBackend` | `string` | Bus status for Diagnostics. `unknown` before an enriched heartbeat, `available` when open, `idle` when closed with zero active controllers, `unavailable` on a driver failure or a closed bus with active controllers. |
| `backendAvailable` | `int` | Driver availability for the PC card and details. `1` includes healthy idle, `0` means a confirmed failure, `-1` means no evidence yet. [Session diagnostics](ARCHITECTURE.md#session-diagnostics) describes precedence. |
| `yourSlots` / `otherSlots` | `int` | Controllers Satellite confirms for this client and the aggregate number in use elsewhere. [Session diagnostics](ARCHITECTURE.md#session-diagnostics) describes the first heartbeat. |
| `compat` | `string` | The protocol chip token from the last session negotiation: `unknown` (never negotiated), `current` (settled at this build's version), `satelliteUpdateAvailable` (works at an older protocol, amber), `satelliteUpdateRequired` / `dishUpdateRequired` (the ranges do not overlap, red). `unknown` and `current` render no chip; resolve the rest through `LinkVocabulary.compatText/compatTone`. |

The token vocabularies above are produced by
[`RenderTokens.h`](../src/qml/RenderTokens.h), one switch per enum, shared by
every surface that vends them. QML colours and localizes **from** the tokens and
never re-derives them.

## The shell

[`AppShell.qml`](../src/qml/AppShell.qml) owns navigation. Pages reach it
through `StackView.view.shellApi`, which is the shell itself:

```qml
readonly property var shellApi: StackView.view ? StackView.view.shellApi : null
```

Declare it `var`, not a typed item: `shellApi` is a dynamic property and a typed
read makes `qmllint`'s `missing-property` gate fire.

| Call | Effect |
|---|---|
| `selectDestination(index)` | Switch the rail destination. This **replaces** the content stack, clearing any pushed detail pages. |
| `pushDetail(url, title, props)` | Push a detail page with an explicit breadcrumb title. `props` is optional and is the initial-property map, for a page that needs its id before the component loads. |
| `openSetupWizard(slotId)` | Open the setup wizard. `slotId` is optional; `""` starts at the beginning. |
| `requestNavigation(action)` | Run `action` through the leave guard. |
| `toast(message, severity)` | Raise a transient notice on the shell's one toast host. `severity` is `"error"`, `"warning"` or `"success"`. |
| `currentTitle` | The breadcrumb title, read-mostly. |

`openSetupWizard` always selects Home first and then pushes, so popping on
success or cancel always lands on Home. The wizard's result is a Home row, so it
must never strand the user in Settings.

D-88 uses four destinations in order. Home (0) shows binding cards only,
Controllers (1) owns hardware, Connections (2) owns PCs, and Settings (3)
holds device-wide preferences including Support Dish.

Open `EditBindingPage.qml` from Home, Bind or Open binding on a controller,
or an active binding on a PC. Its draft uses the leave guard and Bind or
Apply. Controller settings open `ControllerPage.qml`, where changes take
effect immediately. `PcDetailPage.qml` edits the connection independently
and can start a binding with this PC already selected.

### Per-page header

The shell draws the header. A page, including a pushed detail, may declare any
of:

```qml
readonly property string headerTitle   // falls back to the rail label
readonly property string headerSub     // falls back to empty
readonly property string headerDot     // a StatusDot token; empty draws no dot
```

The shell owns the session summary, the compact chevron and the armed mic control.
It hides these controls when no session is live or recovering.

### Leave guard

A pushed page may declare:

```qml
readonly property bool suppressBack           // hide the header back chevron
readonly property bool blocksLeave            // ask before the stack is replaced
function requestLeave(proceed) { ... }        // call proceed() to allow it
```

Anything that would replace or unwind the content stack from outside the current
page runs through `requestNavigation()`, so the page gets first refusal. The
window's close handler goes through the same guard before the keep-awake quit
confirm.

`Alt+Left` is bound to the same action as the header chevron and is enabled
exactly when the chevron is visible, because two enabled `Shortcut`s on one
sequence is an ambiguous activation. `F6` cycles the rail and the content pane;
`Ctrl+,` opens Settings.

## Onboarding

`Main.qml` hosts a top-level `StackView` (`appRoot`) filling the window, whose
`initialItem` is the `AppShell`. A first-run flow is shown full-screen **over**
the shell rather than inside it:

```qml
if (App.onboardingNeeded) {
    const flow = appRoot.push(Qt.resolvedUrl("onboarding/OnboardingFlow.qml"));
    flow.completed.connect(function (runSetup) {
        appRoot.pop();
        App.markOnboardingComplete();
        if (runSetup)
            shell.openSetupWizard("");
    });
}
```

`completed(bool runSetup)` fires once. Skip is a completion too, or the welcome
loops forever.

## Appearance

`setThemeMode` forwards to `ThemePreferenceStore`. `ThemeController` resolves
the mode to a concrete appearance, System included, and swaps the active
`dish::ui::Theme` palette off its Observable. The entry point then refreshes the
QML `Theme` singleton, whose tokens are `NOTIFY paletteChanged` so every binding
re-reads. There is no native frame to flip in step: the window manager draws the
decorations and takes their appearance from the desktop, not from Dish.

System mode reads the OS preference at startup and follows it live. The concrete
appearance comes from `QStyleHints::colorScheme()`, which Qt fills from the XDG
`org.freedesktop.appearance` portal, and the view model connects
`QStyleHints::colorSchemeChanged` to re-resolve whenever the desktop flips, but
only while the stored mode is `System`. An explicit Light or Dark pick ignores
the OS.

The window body is always the themed solid `Theme.background`, so no desktop can
show through a rounded corner on a compositing WM.

### Protocol 6 screen, sound and apps (D-91 / D-94 / D-96)

| Property / Method | Signature | Meaning |
|---|---|---|
| `playCards` | `list` (`NOTIFY screenStateChanged`) | Desktop Play cards for Home's top Play section (`connectionId`, `name`, `address`, `statusText`, `statusTone`, `statusSpinner`, `tilesEnabled`, `tiles[]`, `showSoundHere`, `soundHereOn`, `soundHereDisabled`, `soundOffEverywhere`, `showStop`, `actionsEnabled`, `fixText`, `fixFilled`, `showingHere`, `canShowHere`, `canSoundWithScreen`). |
| `playSurfaceOpen` | `bool` (`NOTIFY screenStateChanged`) | True while a local video stream is active in the dedicated `ScreenPlayWindow`. |
| `playSurfaceConnectionId` | `string` (`NOTIFY screenStateChanged`) | Connection id driving the active Play window, or empty. |
| `playSurfaceTitle` | `string` (`NOTIFY screenStateChanged`) | `<App> · <PC>` (or `<PC>`) title for the Play window. |
| `playSurfaceStatus` | `string` (`NOTIFY screenStateChanged`) | Status banner text (`Starting…`, `Stopped responding`, `Screen not available`, `Closing…`, `%1 is still running.`, `Couldn’t play the sound`, `Sound off`) or empty when healthy. |
| `playSurfaceStats` | `string` (`NOTIFY screenStatsChanged`) | Tabular mono readout (`1920 × 1080 · 60 fps · 14 ms`) while showing locally. |
| `playTelemetryHudEnabled` | `bool` (RW, `NOTIFY playTelemetryHudEnabledChanged`) | Opt-in live 2 Hz telemetry HUD toggle (`play_telemetry_hud_enabled`, default `false`). |
| `playTelemetryState` | `QVariantMap` (`NOTIFY screenStatsChanged`) | Structured 2 Hz telemetry HUD payload (`visible`, `line1..line4`, `width`, `height`, `fps`, `rttMs`, `lossPct`, `decodePath`, `captureStrategy`, `audioState`, `soundLabel`). |
| `playWindowState` | `QVariantMap` (`NOTIFY screenStateChanged`) | Structured D-95/D-96 Play window, `PlayCommandOverlay`, `PlayStatusBanner`, and `PlayTelemetryHud` projection (`open`, `pcId`, `pcLabel`, `appId`, `appKind`, `appName`, `title`, `appStarting`, `hasFirstFrame`, `viewerStalled`, `cannotCapture`, `closingApp`, `appStillRunning`, `stillRunningAppId`, `stillRunningAppName`, `stillRunningTransient`, `soundFailedTransient`, `soundOffTransient`, `mutedLocally`, `soundAction`, `pillSoundAction`, `pictureFigures`, `showCloseApp`, `hdrActive`, `telemetryLine1..4`). |
| `preparePlayWindowFormat(window, hdrRequested)` | `void` | Configures the Play window `QSurfaceFormat` for 10-bit BT.2100 PQ HDR10 on 30+ bpp screens when `hdrRequested` is true, or 8-bit sRGB otherwise, before the window is shown. |
| `playWindowWidth`, `playWindowHeight` | `int` (`CONSTANT`) | Saved Wayland-safe Play window size (size only, never coordinates). |
| `clampedPlayWindowSize(availW, availH)` | `QVariantMap` | Returns `{ width, height }` clamped to `1280 × 720` (85% of available work area preserving 16:9 on first open) or the restored clamped size, floored at `480 × 270`. |
| `savePlayWindowSize(w, h)` | `void` | Persists the Play window's windowed size (`ui_play_window_width` / `ui_play_window_height`) without storing coordinates. |
| `resolvePlayEscapeAction(dialogOpen, overlayOpen, fullScreen)` | `string` | Pure D-96 `Escape` precedence (`closeDialog` → `dismissOverlay` → `exitFullScreen` → `summonOverlay`). |
| `raisePlayWindow()` | `void` | Emits `raisePlayWindowRequested()` to restore and activate the open `ScreenPlayWindow`. |
| `prepareQuit()` | `void` | Stops any active screen/sound stream (`POST /api/screen` `video: "none"` or `audio: "none"`) and emits `quitReady()` once dispatched/settled (capped at 250 ms) so `Main.qml` exits cleanly. |
| `screenSectionFor(connId)` | `QVariantMap` | PC detail `Screen and sound` projection (`visible`, `allowed`, `screenWord`, `screenHint`, `statusText`, `statusTone`, `apps[]` with `stillRunning` & `canForceClose`, `currentShowOn`, `targets[]`, `scanningTargets`, `soundSupported`, `currentSound`, `offerSoundHere`, `offerSoundOff`, `hostPipelineVisible`, `hostPipelineDisplay`, `hostPipelineHdr`, `hostPipelineSound`, `hostPipelineSoftwareEncoder`, `showingHere`, `pictureStats`). |
| `playScreenApp(connId, appId)` | `void` | Sends sparse `POST /api/screen` for the app (binding connected unbound pads with an actionable `Undo` toast when the card stays in view; raises the Play window when already showing that PC here). |
| `showScreenHere(connId)` | `void` | Brings the PC's picture to this device (`video: "self"`), or raises the Play window if already showing here. |
| `showScreenOn(connId, target)` | `void` | Routes the PC's picture to a Cast target (`video: "cast:..."`). |
| `stopScreen(connId)` | `void` | Stops the picture (`video: "none"`). |
| `toggleSoundHere(connId)` | `void` | Toggles PC sound between this device (`audio: "self"`) and the picture (`audio: "picture"`). |
| `setScreenSoundRoute(connId, route)` | `void` | Explicit `audio` route (`"picture"`, `"self"`, `"none"`). |
| `closeScreenApp(connId, appId)` | `void` | Sends `DELETE /api/screen/apps/{id}` and arms the 8 s still-running escalation timer. |
| `forceCloseScreenApp(connId, appId)` | `void` | Sends `DELETE /api/screen/apps/{id}?force=true` after the second destructive confirmation. |
| `dismissStillRunningBanner(connId)` | `void` | Dismisses the persistent `{App} is still running.` banner without forcing termination. |
| `refreshScreenTargets(connId)` | `void` | Fetches `GET /api/screen/targets` to refresh Cast targets. |
| `leavePlaySurface()` | `void` | Stops local picture (`video: "none"`) and its attached sound, closing the Play window. |
| `setPlaySurfaceVisible(visible)` | `void` | Driven by `ScreenPlayWindow` visibility (`visible && visibility !== Window.Minimized`) to suspend/resume the 10-minute still-picture display-wake hold without stopping the stream. |
| `cancelPendingPlay(connId)` | `void` | Cancels a tile press queued while the PC was connecting/disconnected. |
| `triggerToastAction(token)` | `void` | Invokes a one-shot per-toast action callback (e.g., `Undo`) registered on `DishNotifications`. |

Signals: `screenStateChanged()`, `screenStatsChanged()`, `playTelemetryHudEnabledChanged()`, `raisePlayWindowRequested()`, `quitReady()`, `toastRequested(message, severity, actionLabel, actionToken)`.

Chrome tokens added for D-94 / D-96:
- `Theme`: `playPillSurface`, `playPillBorder`, `playPillText`, `playPillMuted`, `playPillHover`, `playPillActiveFill`, `playPillPrimary`, `playPillWarning`, `playPillError`, `playPillErrorFill`, `playPillDisabled`, `playTelemetrySurface`, `playTelemetryBorder`, `playOverlayScrim` (always Dish's dark palette, stepping under Linux high contrast).
- `Tokens`: `playWindowDefaultWidth` (`1280`), `playWindowDefaultHeight` (`720`), `playWindowMinWidth` (`480`), `playWindowMinHeight` (`270`), `screenReaderActive` (live via `QAccessible::isActive()` and XDG Settings portal `screen-reader-enabled`).

`ScreenPlayWindow` (`ApplicationWindow`), `PlayCommandOverlay`, `PlayStatusBanner`, `PlayTelemetryHud`, `ScreenPlaySurface`, and `ScreenVideoItem` (`QQuickItem`, registered in `Dish.Chrome`) host live decoded frames from `ScreenSessionManager::frameExchange()` aspect-fitted onto `Theme.pictureGround` (`#000000`) via precompiled BT.709 SDR and BT.2020 PQ HDR10 NV12/P010 `.qsb` shaders and zero-copy DMA-BUF (EGL) or persistent `QRhiTexture` upload. At rest the picture is full-bleed with zero chrome; passive mouse movement only unhides the cursor on a 4 s timer and never reveals overlay controls.

## Examples

Stream a telemetry value:

```qml
Label {
    text: qsTr("events/s %1   sends/s %2").arg(App.eventsPerSec).arg(App.sendsPerSec)
    color: Theme.muted
}
```

Iterate the slot model:

```qml
ListView {
    anchors.fill: parent
    model: App.slotModel
    spacing: Tokens.s4
    delegate: ItemDelegate {
        required property string slotId
        required property string name
        required property bool bound
        required property string boundLabel
        required property string dotColor
        width: ListView.view.width
        contentItem: RowLayout {
            Kit.StatusDot { token: dotColor }
            ColumnLayout {
                Label { text: name; color: Theme.onSurface }
                Label {
                    text: bound ? qsTr("Bound to %1").arg(boundLabel) : qsTr("Unbound")
                    color: Theme.muted
                }
            }
        }
    }
}
```

Submit a pairing PIN:

```qml
Kit.KitTextField { id: pinField; maximumLength: 6 }
Kit.KitButton {
    text: qsTr("Pair")
    enabled: pinField.text.length === 6 && !App.isPairingInFlight(server.id)
    onClicked: App.pairByServerId(server.id, pinField.text)
}
Connections {
    target: App
    function onPairingFailed(serverId, reasonToken) {
        if (serverId === server.id)
            pinField.hasError = true;   // the sheet stays open
    }
}
```
