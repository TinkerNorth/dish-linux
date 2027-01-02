# Architecture

A map of the codebase aimed at people working in it. It says which primitive to
reach for, where the code goes, and what the layering rules are.

Related documents: [`QML_CONTRACT.md`](QML_CONTRACT.md) is the exposure surface
the Qt Quick UI binds against, [`QML_UI_KIT.md`](QML_UI_KIT.md) is the component
kit and design tokens, [`../src/architecture/README.md`](../src/architecture/README.md)
documents the kernel primitives themselves, and [`PACKAGING.md`](PACKAGING.md)
covers how a build becomes an installed Dish.

Data flows one way. A source of truth owns state, pure reducers and composers
derive from it, the UI binds and renders it, and the UI sends commands back to
the source. The UI never owns domain state, and the core never imports Qt Quick.

## The prime directive: core is independent of the UI

The app is split so that you could delete `src/qml/` and write a different
front-end (a CLI, a tray applet, another toolkit) without touching a file under
`src/core/`, `src/source/`, `src/repository/`, or `src/composer/`. That is the
test for every change.

- **Core layers are Qt-Quick-free and mostly Qt-free.** `src/core/` is fully
  Qt-free: it compiles and unit-tests on the host with no Qt, SDL, or sodium.
  The source, repository, and composer layers may use `QObject`, `QString`, and
  `QSettings` for IO and value types, but they never import a QML type or call
  `tr()` on a user-facing string. Localization happens at the UI edge, so those
  layers carry render keys and reason codes as data rather than pre-localized
  text.
- **The UI is a projection.** `src/qml/` is a thin adapter: it maps
  already-derived state onto bindings and forwards user intents verbatim. It
  holds view state (which page is open, which row is expanded) but never domain
  state.

```
        ┌───────────────────────────────────────────────────────────────┐
        │  qml/       projection + intents, swappable                    │
        │             binds state ▲              │ emits commands        │
        └───────────────────┼──────────────────────┼────────────────────┘
                            │                      ▼
        ┌───────────────────┴──────────────────────────────────────────┐
        │  composer/  Composers (pure derive) · Controllers (effects)   │
        │             · Coordinators (imperative command surface)       │
        └───────────────────┬──────────────────────┬───────────────────┘
              reads Observables                  drives
        ┌───────────────────┴──────────┐ ┌────────┴────────────────────┐
        │  source/  StateSources +      │ │  repository/  durable       │
        │           Gateways (IO edge)  │ │  storage (QSettings)        │
        └───────────────────┬──────────┘ └─────────────────────────────┘
                            │ uses
        ┌───────────────────┴──────────────────────────────────────────┐
        │  core/      PURE: reducers (FSMs + mappers), models,          │
        │             AsyncState, wire/crypto, input math. No Qt.       │
        └───────────────────┬──────────────────────────────────────────┘
                            │ built on
        ┌───────────────────┴──────────────────────────────────────────┐
        │  architecture/  the kernel: Observable · StateSource ·         │
        │                 Composer/Combiner · Controller · Repository    │
        └──────────────────────────────────────────────────────────────┘
```

**Dependency rule:** arrows point up. A lower layer never includes a higher one.
`core/` knows nothing of `source/`; `source/` knows nothing of `composer/`;
nothing below `qml/` knows `qml/` exists. [`AppModel`](../src/AppModel.h) is the
composition root and the only place allowed to wire concrete instances of every
layer together.

## The folder map

| Folder | Role | May depend on | Qt? |
|---|---|---|---|
| `src/architecture/` | The kernel primitives | nothing | **No** |
| `src/core/` | Pure domain: reducers and FSMs (`reducer/`), models (`model/`), the type catalog (`catalog/`), input math (`input/`), wire framing and session crypto (`wire/`), certificate trust-on-first-use pinning and address literals (`net/`), the fleet's controller database records, index and check decisions (`controllerdb/`), the levels of Diagnostics and the bundle's JSON (`diagnostics/`), plus `AsyncState` | `architecture/` | **No** |
| `src/source/` | `StateSource`s (owned reactive state) and Gateways (native IO boundary) | `core/`, `repository/` | yes (IO) |
| `src/repository/` | Durable keyed storage over QSettings, dumb and synchronous | `core/` | yes (QSettings) |
| `src/composer/` | Composers (pure derive), Controllers (side effects), Coordinators (command services) | `core/`, `source/`, `repository/` | yes (QObject) |
| `src/qml/` | QML bridge: the `AppViewModel` facade, role models, chrome singletons, and the `.qml` tree | everything | yes (Quick) |
| `src/Models/` | Shared value types (`models::ControllerSlot`, `DiscoveredServer`, notifications) | `core/` | yes (QString) |
| `src/Util/` | Leaf helpers with no domain state: endian, hex, host battery, locale install | nothing | mixed |
| `src/UI/` | The design-token palette (`Theme`), the font-family probes (`FontStacks`), crash handling, the `SlotLiveStats` mapper, `common/ExternalLink`, `licenses/LicenseManifest` | `core/` | yes (Gui) |
| `src/Input/` | The SDL bridge, the input processor, joystick mapping, the controller shadow, the touchpad gate | `core/` | yes |
| `src/Network/` | Sockets and the REST control plane: `SatelliteClient`, `ConnectionHub`, `WifiConnectionManager`, `HTTPClient`, `PairingOutcome` | `core/` | yes |
| `src/update/` | The update checker's IO edge: the manifest gateway (a dedicated QNAM) and `UpdateChecker`. Dish never installs its own update, so there is no download, staging or apply path | `core/`, `source/` | yes |

`src/Input/` and `src/Network/` predate the layer model and keep their
capitalized names. New IO belongs in `src/source/` as a `StateSource` or a
Gateway.

When you add code, the folder is the contract. If it has no Qt and makes a
decision, it belongs in `core/`. If it owns a socket, timer, or cache, it is a
`source/` `StateSource` or a Gateway. If it persists, it is a `repository/`. If
it purely derives one value from others, it is a `composer/` Composer. If it
performs a side effect off a state, it is a `composer/` Controller.

## The kernel primitives

Five header-only C++17 primitives in [`src/architecture/`](../src/architecture/README.md),
ported from the `StateFlow` / `AbstractStateSource` / `AbstractComposer` /
`AbstractController` / `Repository` set in
[dish-android](https://github.com/TinkerNorth/dish-android).

| You have… | Use |
|---|---|
| a value that changes over time, observed by others | `Observable<S>` |
| state owned from a socket, timer, cache, or setting | `StateSource<S>` |
| one value purely derived from other Observables | `Composer<Out, Ins...>` / `Combiner` |
| a side effect driven by a state | `Controller<S>` |
| durable keyed storage | `Repository<K,V>` |

The kernel README covers their semantics (distinct-until-changed, subscription
lifetime, teardown policy, the repository property tests). Three more
conventions are classes you write per feature rather than base classes:

- **Reducer / Mapper.** A pure free function in `core/` for a
  `(state, event) -> result` decision or a domain-to-UI shape. This is the unit
  of testability.
- **Coordinator.** A plain `QObject` service for imperative cross-cutting
  commands over several sources. It re-exposes a child's `Observable` by
  reference and never mirrors it, because a mirror is a second writer. See
  [`ConnectionCoordinator`](../src/composer/ConnectionCoordinator.h).
- **Gateway.** An IO or native boundary with no domain state, for example
  [`HidrawGateway`](../src/source/usb/HidrawGateway.h) or
  [`MdnsDiscovery`](../src/source/connection/MdnsDiscovery.h).

## <a name="async-state"></a>Capturing async state: `AsyncState<T>`

Every asynchronous operation has four states, and the UI must be able to bind
all four. A `bool busy`, a `QSet<id> inFlight`, or an `std::optional<T>` that
silently drops failures cannot tell *empty* from *still loading*, and cannot say
why something failed.

[`core/AsyncState.h`](../src/core/AsyncState.h) is the container:

```cpp
template <class T, class E = std::string>
struct AsyncState {
    AsyncPhase phase;            // Idle | Loading | Success | Error
    std::optional<T> data;       // last good value, RETAINED across refresh/error
    std::optional<E> error;      // populated iff Error: a typed reason, not a string
    bool stale;                  // data carried from a prior success
};
```

Transitions are pure: `asyncIdle()`, `toLoading(prev)`, `toLoadingFresh()`,
`toSuccess(prev, value)`, `toRevalidated(prev)` (HTTP 304), and
`toError(prev, reason)`. It is `==`-comparable, so it drops straight into an
`Observable<AsyncState<T>>` and gets distinct-until-changed for free.

Two properties make it the right tool:

1. **Stale-while-revalidate is built in.** `toLoading` and `toError` keep the
   prior `data` and flag it `stale`. A refresh shows a spinner over the
   last-known content; a failed refresh shows that content with an error chip,
   never a blank screen.
2. **Failure carries a typed reason.** `E` defaults to `std::string`, but prefer
   an enum (`CatalogError`, `PairFailure`) so the UI localizes a code, matching
   the render-keys-not-strings rule.

The worked example is the catalog fetch.
[`SatelliteCatalogRepository`](../src/source/http/SatelliteCatalogRepository.h)
delivers `AsyncState<CatalogDto, CatalogError>`: a fresh 200 becomes `Success`,
a 304 becomes `Success(stale)`, and an unreachable, 5xx, or malformed reply
becomes `Error(reason)` still carrying the cached catalog.
[`AppModel::refreshCatalogForSlot`](../src/AppModel.cpp) flips it to `Loading`
before the GET and stores the terminal state, so the Emulate picker binds a
spinner, a typed error, and an empty-versus-content distinction. `AppViewModel`
projects that as `emulateLoading` / `emulateError` / `emulateStale`.

**Use `AsyncState<T>`** for a request and response with a clear in-flight to
terminal shape: a catalog fetch, a discovery scan, a one-shot connect attempt, a
forward-pairing submit. **Do not use it** for a multi-state domain lifecycle
with more than four states or domain-specific terminals (a live session that
goes Linking, Live, Faltering, Stale, Reconnecting). That is a reducer FSM.

## <a name="reducer-fsm"></a>Capturing lifecycles: the reducer FSM

For a lifecycle richer than Idle/Loading/Success/Error, model it as a pure,
total reducer FSM. The reference implementation is
[`core/reducer/UsbPathMachine.h`](../src/core/reducer/UsbPathMachine.h), which
drives USB input-path switching.

The shape:

```cpp
// state + event  ->  next state + effects (as DATA, not performed here)
struct Reduction { std::optional<UsbController> next; std::vector<UsbEffect> effects; };
Reduction reduce(const UsbController& c, const UsbEvent& event);
```

The rules that make it robust:

1. **Pure and total.** `reduce` performs no IO and is defined for every
   (phase × event) pair, so a weird or failed transition can never silently drop
   state the way scattered imperative branches can. Events go in as a
   `std::variant`; effects come out as one.
2. **Effects are returned as data.** `reduce` decides what should happen
   (`Claim`, `Release`, `Notify{reason}`, `MarkRestoreStuck`). The coordinator,
   [`UsbGamepadManager`](../src/source/usb/UsbGamepadManager.h), turns world
   signals into events, runs `reduce`, and executes the effects against real
   subsystems. Decisions are testable without hardware, and IO lives in one
   place.
3. **One unidirectional notify.** After every state-changing event the
   coordinator fires a single "state moved" signal and the UI rebuilds from the
   fresh snapshot. Granular per-effect callbacks are the alternative, and they
   miss transitions that produce no effect (a held-synthetic phase change), so
   the list never rebuilds and a toggle appears stuck.
4. **Loading and error are derived state, not events.** "Switching" is a pure
   predicate over the phase (`slotPathSwitching`, surfaced as the
   `claimInProgress` role). Failure is a phase (`RestoreStuck`, `NeedsReplug`)
   plus a reason (`DirectClaimFailure`) carried on the controller and stamped
   onto the slot. Only the transient "what just happened" banner (`UsbNotice`)
   is routed to a toast.
5. **Exhaustively unit-tested.** One assertion per (phase × event); see
   `tests/test_usb_path_machine.cpp` and `test_usb_path_machine_edge_cases.cpp`.
   Because `reduce` is pure, the whole decision space is pinned with no mocks.

Machines that follow this pattern and are wired into the running app:

| Machine | Coordinator |
|---|---|
| [`UsbPathMachine`](../src/core/reducer/UsbPathMachine.h) | `UsbGamepadManager` |
| [`ApplyBindingMachine`](../src/core/reducer/ApplyBindingMachine.h) | `AppViewModel::applyBinding` |
| [`BindingPresence`](../src/core/reducer/BindingPresence.h) | `AppModel::rebuild` |
| [`CapabilitySolver`](../src/core/reducer/CapabilitySolver.h) | `AppViewModel::capabilityForCandidate` |
| [`UpdateMachine`](../src/core/reducer/UpdateMachine.h) | [`UpdateChecker`](../src/update/UpdateChecker.h) |

Three more exist as pure, tested specifications with no live coordinator yet;
see [Not yet implemented](#not-yet-implemented).

`UpdateMachine` is the most conventional application of the pattern, and the
smallest, because Dish for Linux never installs its own update: a distribution
package or the Flatpak owns the binary. Its phases are Disabled, Idle,
Checking, UpToDate, Available and Failed; it stops at Available and the UI
links out, so there is no download, no staging and no apply arm. Events cover
every arrival from the manifest fetch, the preferences and the connectivity
probe, and the effects (`FetchManifest`, `ScheduleNextCheck`,
`PersistLastCheck`, `Notify`) are executed by `update/UpdateChecker` against
its manifest gateway and timers on the main thread. Scheduling constants live
on the machine, not in the checker, so the startup delay, the interval and the
backoff are pinned by unit tests rather than observed by waiting.

### Choosing between them

| | `AsyncState<T>` | Reducer FSM |
|---|---|---|
| Shape | request, in-flight, one terminal | many domain states and transitions |
| States | exactly Idle/Loading/Success/Error | bespoke (Routed/Claiming/Direct/AwaitingFramework/…) |
| Effects | the caller performs them inline | returned as data, executed by a coordinator |
| Examples | catalog fetch, discovery scan, connect attempt | USB path switch, binding apply, binding presence |

## Unidirectional flow: the rules

1. **One owner per piece of state.** It lives in exactly one `StateSource` or
   FSM and is exposed read-only. Nobody else stores a copy. A Coordinator
   re-exposes `composer.state()` by reference; it does not mirror it, because
   mirroring is a two-writer race.
2. **Derive, do not mutate.** Downstream values are produced by a pure
   `Composer` from upstream Observables and recomputed on change. Do not
   hand-patch a derived field in place from an event handler.
3. **Effects as data, executed at the edge.** A reducer returns what to do; a
   coordinator or Controller does it.
4. **One notify, then rebuild.** State change, single signal, UI rebuilds from
   the snapshot. No granular per-field back-channels that can miss a transition.
5. **Distinct-until-changed everywhere.** Every state value is `==`-comparable
   so a no-op emit is suppressed. This is why `AsyncState`, every composer row,
   and every FSM state implement `operator==`.
6. **Commands flow the other way, explicitly.** The UI calls an intent
   (`bindSlot`, `pairByServerId`, `setSlotPath`); that becomes an event or
   effect; the resulting state flows back out. The UI never writes state
   directly.

## <a name="ui-contract"></a>The UI binding contract: bind all the states

A screen that can load, fail, or be empty must render all four. The kit
components in [`src/qml/kit/`](../src/qml/kit/) exist so every page does this
the same way.

| State | Kit component | Source |
|---|---|---|
| Loading / in-flight | `LoadingSpinner`, `DishProgressBar` | `AsyncState::isLoading()` or a `*InProgress` role |
| Error / failure | `ErrorBanner` (message, detail, optional Retry) | `AsyncState::isError()` plus a typed reason localized in QML |
| Empty | `EmptyState` (title, body, optional action) | `Success && data.empty()` |
| Success / content | the real content | `AsyncState::data` |
| Transient event | `NotificationToastHost`, one host at the shell | `App.errorMessage` and other one-shots |

Doctrine for QML pages:

- **Never represent a result as the absence of content.** "No rows" must
  distinguish loading (spinner) from empty (`EmptyState`) from failed
  (`ErrorBanner`). Bind the phase, not just the list length.
- **One toast host, at the shell.** `NotificationToastHost` is dropped once in
  `AppShell.qml` and listens to `App.errorMessage`. Pages raise a transient
  notice through `shellApi.toast(message, severity)` rather than dropping a
  second host into their own tree.
- **Bind reactive properties, not polling getters.** Expose a `Q_PROPERTY` with
  a `NOTIFY` folded off the owning Observable or signal. Do not make QML call a
  point-in-time `isFooInFlight()` and hope a broad signal re-evaluates it.
- **Worked example:** [`ControllersPage.qml`](../src/qml/pages/ControllersPage.qml)
  with [`SlotListModel`](../src/qml/SlotListModel.h). The `claimInProgress` role
  drives the spinner and the disabled toggle; the phase drives the error note.

[`AppViewModel`](../src/qml/AppViewModel.h) is the seam: it maps C++ state onto
`Q_PROPERTY` and role models and forwards intents verbatim. It stays thin, with
no derivation, no edge detection, and no domain logic. Derivation that creeps in
here belongs in a `core/` mapper or a `composer/` Composer, where it is
unit-testable without the Quick stack.

## Threading and the hot path

The kernel notifies on the thread that called `set`. When binding from a
background thread, marshal to the GUI loop with `Qt::QueuedConnection` or
`QMetaObject::invokeMethod`.

The threads in the app:

| Thread | Owner | What runs on it |
|---|---|---|
| GUI | `QGuiApplication` | Everything in `qml/`, `composer/`, the stores, `AppModel::rebuild` |
| SDL input | [`SDLGamepadBridge`](../src/Input/SDLGamepadBridge.h) | The pump cycle (every 500 us while a pad is open), every open pad's record, the publish and the `sendto` that follows it, and the pads' feedback mailboxes |
| USB direct | `UsbGamepadManager` per claimed device | Raw-HID reads, feeding the same publish path |
| USB output | [`OutputWorker`](../src/source/usb/OutputWorker.h) per claimed device | The claim's OUT reports, built from its mailbox and written to its hidraw node |
| Heartbeat | [`SatelliteClient`](../src/Network/SatelliteClient.h) | Per-session keepalive sends and ping arming |
| Sender | [`SatelliteSender`](../src/Network/SatelliteSender.h), one per session | The datagrams a sending thread left past its bound; asleep otherwise |
| Receive | `SatelliteClient` | Ack decode, RTT sampling, the feedback callbacks (rumble, lightbar, trigger effects, player LEDs, mic LED), the hand-off of speaker and haptics frames to the playout thread, close-notify |
| Playout | [`SpeakerPlayoutEngine`](../src/source/audio/SpeakerPlayoutEngine.h) | The reorder window, the Opus decode and the capped queue to the pad's own endpoint, off the receive thread |
| Session reaper | [`ClientReaper`](../src/Network/ClientReaper.h), one per `WifiConnectionManager` | Closing a session client the GUI let go of, which joins its heartbeat, receive and sender threads |
| Moonlight control | [`MoonlightControlStream`](../src/source/moonlight/MoonlightControlStream.h), one per host session | Sleeps in `poll()` outside the `TurnQueue` turn, enters `alone()` to pump `enet_host_service(..., 0)`, periodic keepalives, and overflow/deferred outbound items, then decrypts inbound packets (dedicated `decCtx_`) and dispatches host rumble, LED, and motion requests through `SlotRouter` strictly outside the turn, plus discards unused RTP sockets |
| Mic capture | [`SdlAudioGateway`](../src/source/audio/SdlAudioGateway.h), one per open capture | The 20 ms window, the Opus encode and the send through the slot's mic sender, which reads the published table |

The SDL input, USB direct, receive and sender threads ask rtkit for nice -10 as
they start, and inside a Flatpak the realtime portal, which maps the sandbox's
thread ids for rtkit ([`ThreadPriority`](../src/source/system/ThreadPriority.h));
a refusal changes nothing and is logged once.

**The input hot path is intentionally not routed through the kernel.** The
input, decode, encode, `sendto` path is plain C++ on one thread, with no other
thread to wake, no Qt event hop and no cross-thread signal, and the SDL input,
USB direct and receive threads take no lock and allocate nothing per report or
message; the mic capture thread sends its frames without a lock too. What
another thread changes reaches them in one of five ways, each with one owner:

- **A published table.** [`SlotRouter`](../src/SlotRouter.h) is the routing:
  the GUI builds one immutable table per rebuild (by device index, the session
  client and controller index a pad's reports go to; by slot, the same for its
  mic frames; by session, where each feedback kind lands) and swaps it in with
  an atomic pointer. Readers bracket each use in a grace epoch
  ([`GraceEpoch`](../src/core/thread/GraceEpoch.h), the satellite's), and the
  GUI frees the table it replaced once no bracket can hold it. A mic sender
  brackets on a participant of its own in an epoch it shares with the router,
  so one kept past the router reads no table and sends nothing.
- **A seqlock.** The key and token the receive thread opens datagrams with
  ([`SatelliteClient`](../src/Network/SatelliteClient.h)), a device's record in
  the processor (which the inspector copies), and a pad's
  [`OutputMailbox`](../src/core/input/OutputMailbox.h). The words are stored
  with release and read with acquire, and the grace epoch is four seq_cst
  operations, never a standalone fence: GCC refuses `atomic_thread_fence` under
  ThreadSanitizer, which is the arbiter of every one of these structures.
- **A turn.** What a session sends with, its socket, key and counter
  ([`SatelliteSender`](../src/Network/SatelliteSender.h), over
  [`TurnQueue`](../src/core/thread/TurnQueue.h)): the next section.
- **A single-consumer handoff.** The bridge's device list goes to the GUI and
  the GUI's suppressed ids and remaps go to the SDL thread through
  [`LatestValue`](../src/core/thread/LatestValue.h); a session's handlers reach
  its receive thread the same way.
- **A bounded queue.** Speaker and haptic frames go to the playout thread
  through [`MpscQueue`](../src/core/thread/MpscQueue.h), round trips to the
  latency readers through [`SpscRing`](../src/core/thread/SpscRing.h), and a
  worker sleeps on [`WorkerWake`](../src/core/thread/WorkerWake.h).

[`tests/test_lock_laws.cpp`](../tests/test_lock_laws.cpp) runs every hot thread
at once over the production objects and fails if one of these three, or the
mic capture thread's send, takes any tracked lock;
[`tools/bench`](../tools/bench/README.md) measures the path, and
[`measurements.yml`](../.github/workflows/measurements.yml) runs it on every
pull request that touches the path and on every release, failing either when
a lock-statistics run shows one of those four roles taking a lock.

### Sending a report: one thread, and nobody waits

A session's datagrams have to leave in the order their counters are drawn, or
the satellite's replay guard drops them, so one thread at a time may send. It is
whichever thread has something to send while nobody else does:

1. The thread that made a report writes it into the session's ring.
2. It tries to take the turn, one atomic exchange.
3. If the turn was free, it seals and sends what the ring holds, its own report
   included, gives the turn back with another exchange, and looks at the ring
   once more.
4. If the turn was taken, it goes on at once. The thread that has the turn sees
   the report in the ring, at the latest in that second look.

So a report leaves on the thread that made it, with one system call and no
other thread to wake. A thread held up inside its `sendto` holds up no other
thread, only the reports left with it, which the counter order would hold back
anyway. One call sends at most `kMostPerCall` datagrams; what is left past that
goes to the session's sender thread, which sleeps until then. A re-key, a socket
change and a close wait for the turn and keep it for the change, so none of
them falls inside a send, and a report made before a re-key is dropped rather
than sealed under the key that followed. Every `sendto` is `MSG_DONTWAIT`.

Between #142 and this design every report was handed to the sender thread, and
the wake-up more than doubled the time from a report in hand to its datagram
sent; beside busy threads it made milliseconds of it
([`tools/bench`](../tools/bench/README.md) has the numbers).
[`tests/test_turn_queue.cpp`](../tests/test_turn_queue.cpp) and
[`tests/test_satellite_sender.cpp`](../tests/test_satellite_sender.cpp) pin each
sentence above, and
[`tests/test_syscall_laws.cpp`](../tests/test_syscall_laws.cpp) that a report
makes no system call but its `sendto`.

A report for a Moonlight host uses the same [`TurnQueue`](../src/core/thread/TurnQueue.h)
protocol over its bidirectional ENet engine: input threads (`SdlInput`,
`UsbReader`, desktop input) leave a command in the ring, take the turn when it
is free, seal with `ControlCipher`, allocate ENet command/packet structs from
the lock-free [`FixedSlabPool`](../src/core/thread/FixedSlabPool.h) installed on
`ENetCallbacks` (zero steady-state heap allocations), and issue one coalesced
`enet_host_flush` per turn (`sendmsg` on ENet's non-blocking UDP socket) with no
`wakeFd_` write. When another thread or `MoonlightRx` holds the turn, the
producer returns immediately with zero syscalls. Overflow past `kMostPerCall`
and cold/low-priority callers (battery, arrival, replug, IDR/FEC control) wake
`MoonlightRx` through `wakeFd_` without stealing the turn from input threads.
`MoonlightRx` polls strictly outside the turn, enters `alone()` to service ENet
and drain outbound work, and runs inbound decryption and callbacks strictly
outside the turn. [`tests/test_syscall_laws.cpp`](../tests/test_syscall_laws.cpp)
and [`tests/test_allocation_laws.cpp`](../tests/test_allocation_laws.cpp) pin
both the zero-allocation and syscall contracts for Moonlight alongside
Satellite.

### The feedback path: one owner for "may I" and "where to"

Feedback runs the other way down the same seams, and it has one rule: **a
capability is advertised if and only if a dispatch would land**. The satellite
gates its return paths on the descriptor's caps, so an advertised capability
with no target is a message sent into a hole, and a target with no capability is
an actuator the satellite will never drive.

[`FeedbackRouting`](../src/core/reducer/FeedbackRouting.h) answers both
questions from the same inputs, and both `ConnectionHub`'s capability functions
and [`SlotRouter`](../src/SlotRouter.h) go through it: the router resolves every
bound session's targets when it builds its table. The two paths carry different amounts:

| Path | Rumble | Lightbar | Adaptive triggers | Player LEDs | Mic-mute lamp |
|---|---|---|---|---|---|
| Standard (SDL) | yes | yes | DualSense under SDL's HIDAPI driver† | same† | same† |
| Direct (raw HID) | yes | yes | yes | yes | yes* |

SDL has a rumble call and an LED call, and one more: `SDL_GameControllerSendEffect`,
a raw effect body that only SDL's own HIDAPI drivers implement (the evdev
backend refuses it). For a DualSense that body is its OUT report
0x02 minus the report id, so the last three columns are reachable on Standard
exactly when SDL's HIDAPI driver owns the pad, on USB or Bluetooth alike. The
bytes are built by [`UsbOutputReports`](../src/core/input/UsbOutputReports.h),
which is pure and host-tested, and serve both paths: the Direct claim writes
the whole report and the gateway adds only the framing the platform itself
demands (on hidraw, none: the builder's length is the transfer length),
from the claim's own output worker, which owns its `FeedbackState`
shadow; the SDL bridge builds the same report on the SDL thread (its shadow
lives in the pad's record there) and hands SDL the body, which SDL frames
for the link, including the Bluetooth report id and CRC. A Direct claim that
has gone away carries nothing: there is deliberately no fallback to Standard,
because a pad on the Direct path is not open on the SDL path at the same time.

† `SlotFeedbackInputs::standardEffects`. SDL names no driver publicly, but it
reports a DualSense's LED only from the HIDAPI driver, so "DualSense family and
`SDL_GameControllerHasLED`" is the honest answer; a DualShock 4 has the LED from
the same driver but its effect body is a different report with none of these
fields, hence the family gate. The same fact is `linkStandardEffects` in the
capability solver, so the table's Link column agrees with the wire. Whether
SDL's HIDAPI driver gets the pad at all is a hidraw-permissions question: the
shipped udev rule opens the USB nodes for the Direct path and, since the
Bluetooth clause, the Bluetooth nodes of the same vendors for exactly this
(see PACKAGING.md); under evdev the Standard path carries rumble alone and the
table says so at the Link layer. The bridge also asks SDL
for enhanced reports on Bluetooth Sony pads
(`SDL_HINT_JOYSTICK_HIDAPI_PS5_RUMBLE` / `PS4_RUMBLE`), which hid-playstation
usually has already switched on; without it a Bluetooth DualSense in simple
mode is buttons and sticks to SDL, with no rumble, LED, gyro, touchpad or
effects reported.

\* `MSG_MIC_LED` (0x0014) resolves through the same router into the DS5
mute-lamp builder, whose state lives in the claim's `FeedbackState` shadow:
every DS5 report starts from a fresh memset and the firmware applies whatever
the valid flags claim, so each builder re-asserts the last lamp or an unrelated
colour change would be a lamp-off write. The lamp is also driven locally the
moment mute toggles (the button must never feel dead waiting on a host
round-trip); a later host write repaints it; last writer wins on the PAD,
while the app UI always shows the local mute truth (`MicMuteStore`).

### Controller audio: routes, verdict, engines

The controller-audio caps (`mic`/`speaker`) go through the same "advertised iff
it lands" rule but are keyed on the pad's AUDIO routes
(`slotCarriesMicCapture` / `slotCarriesSpeakerPlayout`) rather than the HID
path: the streams ride the pad's own USB-audio endpoints, a separate USB
interface the OS keeps whichever path owns HID, so a Standard (SDL) pad on USB
routes exactly like a Direct-claimed one and only a Bluetooth pad has no route.
The routes come from [`PadAudioMatcher`](../src/core/audio/PadAudioMatcher.h),
which matches the pad's USB product string (iProduct, read from sysfs by the
hidraw gateway's enumeration, which lists every USB pad, not just claimed ones;
the same string pipewire and pulse embed in the pad's audio device names)
against the endpoint names SDL enumerates, and resolves EVERY ambiguity to "no
route" (two DualSenses share a string, and so does a DS4: a wrong route is worse
than none). `AppModel::resolveAudioRoutes` re-runs it on USB and claim changes
and on SDL's audio hotplug events (pumped by the bridge's event loop, forwarded
as `audioDevicesChanged`), and a changed route re-binds the bound slots so
their descriptors re-fold and re-PUT. An SDL slot resolves its pad through the
bridge's vendor:product, refusing a Bluetooth link first so a BT pad can never
borrow a USB twin's endpoint.

The haptic lanes have a PipeWire-side precondition the app does not manage:
the pad's card must be on a 4-channel profile ("Analog Surround 4.0 Output" in
pavucontrol / `wpctl`). On the default stereo profile the node SDL sees is
2-channel, the matcher finds no lanes, the slot advertises no `hapticAudio`,
and the host reduces the lanes to rumble instead; switch the profile and the
next audio hotplug event re-resolves.

The host's live verdict is a third layer: `WifiConnectionManager::probeHostCapabilities`
reads `GET /api/server/capabilities` after every session PUT and folds it via
[`HostAudioVerdict`](../src/core/reducer/HostAudioVerdict.h) into per-session
connection state: conservative "no audio" until a probe answers, reset with
the session. The descriptor's three audio caps read it too, with the route,
the slot's switch and the engines' refusal ledger
([`AudioRefusal`](../src/core/audio/AudioRefusal.h)), because a cap is a
promise the host streams on alone (`audioCapAdvertised` in
`AudioEnginePolicy`): a moved verdict, the reset at teardown included, raises
`hostControllerAudioChanged`, which AppModel answers by re-binding the slots
bound to that connection so their descriptors re-fold and re-PUT, and an open
the audio stack refuses takes the lane's cap off until the endpoint changes or
the device departs and returns, and is not asked for again meanwhile.

The engines execute the pure rules in
[`AudioEnginePolicy`](../src/core/audio/AudioEnginePolicy.h) and nothing else:
`MicCaptureEngine` opens one capture device per eligible slot (streaming AND
toggled on AND route matched AND host verdict AND not muted), windows the
callback stream to exact 20 ms frames, Opus-encodes and sends `MSG_MIC_AUDIO`
with one seq per slot that advances on failed encodes too and never restarts
while the engine lives; `SpeakerPlayoutEngine` holds one playback device per
eligible slot, fed on its own playout thread through the reorder window and the
Opus decoder's FEC/PLC, with a two-frame start cushion that is rebuilt as
silence when a suppressed-silence stretch drains the queue, an eight-frame
ceiling past which windows drop rather than queue, and a fresh window primed
when ten late frames in a row say the stream restarted beneath the voice. Protocol 3 adds the DualSense's HD-haptics lanes
(`MSG_HAPTIC_AUDIO`, cap `hapticAudio`): the same engine holds a SECOND voice
on the same endpoint for them, because the two lanes arrive as independent
streams (own seq, own silence suppression) and pairing their windows would
need a clock the push model has not got. Each voice opens the endpoint at its
own channel count (the matcher reads it off the audio stack; 4 on a DualSense)
and writes only its lane pair, the other pair at zero, and the platform mixes
the two streams. That is also what keeps stereo speaker audio off the actuator
lanes of a 4-channel pad, rather than leaving them to whatever channel
conversion SDL and the audio stack apply. The haptic cap rides the speaker toggle and the speaker route
(`slotCarriesHapticPlayout` = speaker route AND the endpoint has the lanes AND
the family has actuators); a slot that cannot play the waveform leaves the cap
off and the host reduces the lanes to rumble for it instead. Both talk SDL
only through
[`AudioDeviceGateway`](../src/source/audio/AudioDeviceGateway.h);
`SdlAudioGateway` owns `SDL_INIT_AUDIO`'s lifecycle, deliberately NOT the SDL
bridge, whose gamepad subsystems stop and start without taking a live stream
down. THE PRIVACY INVARIANT: muted or ineligible means the capture device is
CLOSED and zero `sendMicAudio` calls happen, not silence sent in their place,
enforced structurally by the reconcile and per-window by the session's enabled
flag, and pinned by the engine tests. The DualSense's own mute button is a
decoder-owned latch (`MicMuteLatch`) folded into `wButtons` as `kXusbMicMute`
on the read thread, mirrored up on the edge, and stripped from every Moonlight
button word by `moonmap::toMoonlightButtons`, whose explicit per-bit map has no
row for it (a pin test keeps it that way).

**Not reachable on this platform, with the reason:** the Xbox One / Series pad's
impulse-trigger motors. xpad binds an Xbox-class pad as evdev-only and publishes
no hidraw node for it, so it never enumerates for a claim, and no other family
has trigger motors at all. A
Moonlight host's `RUMBLE_TRIGGERS` is therefore folded onto the body motors
([`MoonlightTriggerRumble`](../src/core/moonlight/MoonlightTriggerRumble.h)) and
advertised, so the effect lands somewhere rather than being silently dropped.

Do not add Observables, `tr()`, or QML to that path. Everything around it
(device hotplug, capability, capture mode, path switching) is modelled state and
goes through the kernel.

## Session diagnostics

`SatelliteClient` publishes the enriched heartbeat acknowledgement as one
atomic snapshot of the bus flag, active controller count, epoch and bitmap.
The receive thread does one store. Each consumer reads once so an idle flag
cannot be paired with the active count from another heartbeat. The snapshot
is empty before the first enriched acknowledgement and after reset or close.
Saved diagnostic reports preserve the original wire values.

`WifiConnection` counts registered controllers until Satellite sends an
enriched heartbeat acknowledgement. From then on, the active bitmap gives
the local count, including zero. The total minus that count gives occupancy
elsewhere. Both counts reset on disconnect. Local binding requests can still
be pending or refused, so they cannot establish Satellite occupancy.

[`SessionDiagnostics.h`](../src/core/reducer/SessionDiagnostics.h) derives
the bus state and driver availability separately. A closed bus with zero
active controllers is idle. A closed bus with active controllers is a failure.
A negative driver probe or an explicit `backendUnavailable` controller result
takes precedence over idle. An apply failure lasts until a live apply succeeds
without a backend failure in the same batch, or the session ends.

`WifiConnection` keeps display metadata across disconnects but clears the live
driver verdict. Retargeting an address also clears the cached capabilities.
`WifiConnectionManager` accepts a capabilities reply only for the live client
that requested it and only for its latest probe. A failed apply, recovery
or a live slot overtaking a pending probe prompts a fresh read.

Controller PUT and DELETE replies share a sequence per PC and controller index.
The latest request must still own the index when its reply arrives. An
unreadable controller result ends that slot's pending apply with an unknown
failure and leaves the session epoch alone.

A session renewal snapshots the owner, descriptor and request revision of
each index. When the answer arrives, only unchanged slots take its results.
Dish sends the latest descriptor for any changed slot and removes slots that
disappeared. Renewing also retires the earlier reconciliation GET, even if the
client and connection id stay the same. A refusal can revoke only the session
that requested it. The loopback tests in
[`test_session_open_flow.cpp`](../tests/test_session_open_flow.cpp) hold and
reorder replies to exercise these transitions.

## One front-end

The Qt Quick app is the app: `src/qml/`, entry point `runQmlApp`, hosted by
`QGuiApplication`. There is no build option to select a front-end and no widget
tree anywhere in the binary.

`src/UI/` keeps its name but holds only shared non-view infrastructure: the
`Theme` palettes (plain `QColor` data plus the OS appearance reader),
`FontStacks`, `CrashHandler`, the `SlotLiveStats` mapper,
`common/ExternalLink`, and `licenses/LicenseManifest`. None of it draws.

The view model and both role models live in the `dish_core` library rather than
in the Quick target, which is what keeps them unit-testable without standing up
a QML engine.

## How to add a feature

1. **Name the state.** What changes over time? Is it a request (use
   `AsyncState<T>`) or a lifecycle (use a reducer FSM in `core/reducer/`)?
   Define the value type with `operator==`, and reasons and render keys as data.
2. **Write the pure core first.** The reducer or mapper plus its exhaustive
   test. No Qt. It must be green before any wiring exists.
3. **Own it in a `source/` `StateSource`**, or a Coordinator for cross-cutting
   commands. Feed world signals in; expose `state()` out.
4. **Derive UI shape in a `composer/` Composer** if more than one upstream
   contributes. Side effects become a `Controller`.
5. **Project it in `AppViewModel`** as a reactive `Q_PROPERTY` with a `NOTIFY`,
   plus the intent invokables. Keep it thin, and record it in
   [`QML_CONTRACT.md`](QML_CONTRACT.md).
6. **Bind all states in QML** using the kit. No result-as-absence.
7. **Wire it once in `AppModel`**, the only composition root.

## <a name="not-yet-implemented"></a>Known limitations and not yet implemented

Each entry names the decided shape, so a future change lands on it rather than
re-litigating it.

**Pure specifications with no live coordinator.** These are exhaustively unit
tested and describe the target behaviour, but nothing feeds them events yet.
Wiring them rewrites the live UDP session loop and the SDL input threading,
which the unit suite cannot exercise (no socket, no satellite, no controller in
CI), so each needs a device-in-the-loop test pass.

- [`SatelliteSessionMachine`](../src/core/reducer/SatelliteSessionMachine.h):
  Discovered, Pairing, Linking, Live, Faltering, Reconnecting, Stale,
  Failed(reason), modelled on `UsbPathMachine`, with `retryAttempt` and
  `nextRetryAtMs` on the state so the UI can show "Reconnecting (n)". It exists
  because `WifiConnectionManager` currently has a `Faltering` state nothing
  reaches, invisible reconnect backoff, and no captured failure reason.
  `WifiConnectionManager` is meant to become its coordinator.
- [`PairingMachine`](../src/core/reducer/PairingMachine.h): Idle, Submitting,
  Succeeded, Failed(reason), consuming the existing pure `classifyPair` verdict.
  `Succeeded` is reached only on a real `SessionConfirmedLive` event, replacing
  the "infer success from a rising online count" heuristic.
- [`CaptureMode`](../src/core/input/CaptureMode.h): Idle and
  Capturing(slot, target), a single owner for the press-to-assign lifecycle,
  reusing the bridge's capture-threshold predicates. Today the state is split
  between an atomic flag on `SDLGamepadBridge` and `AppViewModel`'s
  `capturingSlotId_`.

**Composition and ownership.**

- `MainUiState` is hand-mutated on `AppModel` and patched in a second place by
  `onInputRatesChanged`, which is a two-writer arrangement. It should be a
  top-level Composer over the slot, connection, pairing, and USB Observables,
  carrying a per-flow `AsyncState` rather than one `busy` bool.
- [`MotionCapabilityComposer`](../src/composer/MotionCapabilityComposer.h)
  exists and is tested but nothing consumes it. It needs the device-list
  Observable fed in.
- `AppModel` still performs work that belongs in dedicated coordinators: USB
  framework-presence driving, the catalog and Emulate flow, and the remap,
  deadzone, and rumble pushes. Extracting them would leave it a pure
  composition root; the hot-path routing already lives in `SlotRouter`.

**Product gaps.**

- **High contrast.** Needs a third palette plus a bridge onto the desktop's
  high-contrast setting, an `Appearance::HighContrast` arm, and a pass over
  every place the kit derives a wash from the accent, since high contrast
  forbids alpha washes. A partial pass is worse than none, because a
  high-contrast user cannot tell which surfaces to trust.
- **Toast actions.** `NotificationToastHost` is a queue with no per-toast action
  channel, so there is no Undo. Adding one needs an action slot on
  `models::DishNotification` and the queue, plus a callback lifetime story for a
  toast that outlives the page that raised it.
- **No positive bind-accepted edge.** `ConnectionHub::bind` applies the binding
  locally and the satellite answers asynchronously; only the failure is typed
  (`slotRegistrationFailed`). `ApplyBindingMachine` therefore reads success as
  "the binding held and the session is live" on a 250 ms tick inside an 8 s
  budget. A slow satellite can still reject after the overlay closes, which the
  rollback toast covers. The fix is a per-controller accepted signal out of
  `WifiConnectionManager`'s controller PUT, fed in as `BindAccepted`.
- **SDL type slugs are absent from the emulation-type ladder.**
  `reducer::seedControllerType` matches a catalog `emulates` hint on either the
  pad's USB `vid:pid` or an SDL type slug (`ps4`, `ps5`, `switchpro`,
  `xbox360`). `SDLGamepadBridge::Device` carries no type slug, so only the
  `vid:pid` half ever answers. A pad absent from the catalog's hint list
  degrades to the catalog's first offered type, which is correct by fallback
  rather than by identity. The fix is `SDL_GameControllerGetType` to a slug on
  the bridge's `Device`, threaded into `currentTypeForConnection` as the second
  key; the reducer already takes both.

## Performance, idle-power & hot-path invariants

The input, network, D-Bus, and QML layers enforce explicit performance invariants
that are pinned by automated tests (`DishLockLawTests` and `DishTests`):

- **Zero hot-path locks on both Satellite and Moonlight.** [`SlotRouter`](../src/SlotRouter.h)
  publishes both Satellite and Moonlight input/feedback routes inside one RCU
  `RouteTable` reclaimed through `GraceEpoch`. `SdlInput` and `UsbReader` never
  acquire a mutex on report/motion/touchpad/battery delivery. On Moonlight,
  [`MoonlightControlStream`](../src/source/moonlight/MoonlightControlStream.h)
  gives its `MoonlightRx` thread exclusive ownership of the ENet host, peer, and
  cipher (requesting `PriorityRequest::High`), while producer threads push
  commands into a bounded lock-free `MpscQueue` and wake `poll()` via an
  `eventfd`. `tests/test_lock_laws.cpp` (Law 7) enforces zero hot-path locks on
  `SdlInput`, `UsbReader`, and `MoonlightRx`.
- **Idle-gated input pacing and event-driven USB hotplug.**
  [`SDLGamepadBridge`](../src/Input/SDLGamepadBridge.h) engages its 500 µs
  (2 kHz) pump cadence only while at least one non-suppressed open SDL pad is
  actively streaming, inspected, or capturing raw inputs; otherwise it sleeps on
  `WorkerWake` at a 100 ms idle cadence and wakes immediately on any route,
  inspection, capture, or feedback edge. [`HidrawGateway`](../src/source/usb/HidrawGateway.h)
  watches `/dev/hidraw*` arrival/removal off the main thread via Linux
  `NETLINK_KOBJECT_UEVENT` (with 50 ms coalescing and a 5 s fallback), reads
  report descriptors in a single bulk read, and wakes per-claim reader threads
  immediately via `eventfd` on release.
- **Targeted UI reactivity without 1 Hz churn.** 1 Hz live input rates
  (`gamepadHz`/`motionHz`/`directPollHz`) flow over a dedicated
  `AppModel::slotRatesChanged()` -> `SlotListModel::updateLiveRates()` channel
  instead of full `stateChanged()`, and the 1 Hz rate timer pauses whenever the
  window is hidden and nothing is streaming or inspecting. `SlotListModel::setState()`
  short-circuits unchanged slots (`oldSlot == newSlot`), `deadzonesChanged()` is
  distinct-until-changed, `SatelliteCatalogRepository` deduplicates concurrent
  in-flight fetches with a 30 s fresh TTL cache, and `MoonlightManager::probe()` /
  `refreshApps()` carry synchronous re-entrancy guards.
- **Non-blocking startup and Alt-Tab.** XDG portal appearance, contrast, accent,
  and text-scale reads share one `org.freedesktop.portal.Settings.ReadAll`
  snapshot with negative-caching when the portal is absent and deduplicated
  async refresh on window activation. System D-Bus clients (`LogindSleepMonitor`,
  `FreedesktopWakeInhibitor`, `SecretServiceStore`) use direct
  `QDBusMessage::createMethodCall` with bounded timeouts or async watchers
  instead of blocking `QDBusInterface` introspection. [`ControllerDbStore::load()`](../src/source/controllerdb/ControllerDbStore.cpp)
  inspects manifests first and verifies/parses only the winning catalog once on
  startup (loading the bundled copy lazily if a newer cache won).
- **Minimal per-packet and SceneGraph overhead.** `SatelliteSender` writes a
  payload once, into the ring, and seals it where it lies; `WireLine.qml` renders animated dashes on the SceneGraph GPU rather
  than software `Canvas`; `BrandGlyphImageProvider` caches parsed SVG renderers
  and rasterized pixmaps safely; and Release/RelWithDebInfo builds enable hidden
  visibility, `--gc-sections`, and LTO (with optional `DISH_QML_AOT_CPP=ON` for
  self-contained AppImage builds that bundle immutable Qt libraries).

## Testing

- **Pure core is the contract.** Every reducer, mapper, and `AsyncState`
  transition has a Catch2 test that pins the full decision space with no mocks
  (`test_async_state`, `test_usb_path_machine`, `test_pairing_machine`,
  `test_catalog_repository`, `test_capability_solver`,
  `test_apply_binding_machine`, `test_binding_presence`, `test_capture_mode`,
  `test_satellite_session_machine`). If logic is not testable without standing
  up a live `QObject`, socket, or SDL, it is in the wrong layer: move the
  decision into `core/`.
- **The design system is tested.** `test_theme_store` pins palette completeness
  (every dark role has a light value, and they differ). `test_theme_contrast`
  computes WCAG 2.1 ratios over the real palette values in both palettes, so a
  token that reads on dark and vanishes on light fails the build rather than a
  screenshot. `test_font_stacks` pins the family probe that keeps mono off
  Courier New. `scripts/qml-lint-literals.sh` keeps raw pixel values inside
  `src/qml/kit/`.
- **Translations are tested.** `test_translations` pins locale fallback, the
  per-language `numerusform` order, and placeholder integrity across every
  catalogue. `scripts/check-translations.sh` re-runs `lupdate` in CI and fails
  on any diff, so a new string cannot land without its catalogue entry, and
  fails again if any catalogue still has an unfinished entry, so it cannot land
  without its words either.
- **The update checker is tested the same way.** Test names are prefixed so
  `ctest -R update` selects them: the exhaustive reducer table for
  `UpdateMachine`, the manifest grammar, the preference schema, and
  `UpdateChecker` driven against a fake gateway with an injected clock.
- **Probes for the kernel.** `StateSourceProbe`, `ComposerProbe`, and
  `ControllerProbe` capture emission sequences rather than just final values.
  `RepositoryContract` runs the property tests every repository must pass.
- **Architectural boundary guards (`scripts/check-architecture.py`).**
  `ARCH-9` ensures `AppModel::Surroundings::ofThisPc()` is called only in
  `src/main.cpp` so tests always inject hermetic surroundings. `ARCH-10`
  enforces an inverted allowlist on Qt network classes (`QTcpSocket`,
  `QSslSocket`, `QUdpSocket`, `QNetworkAccessManager`, `QHostInfo`): LAN
  sockets must go through `src/source/net/LanSocket.h` (`QNetworkProxy::NoProxy`)
  and bounded host lookups through `src/source/net/HostLookup.h`; only the
  explicit internet gateways (`ControllerDbGateway.cpp`, `HttpGateways.cpp`)
  use the system proxy.
- One `DishTests` executable links `dish_core`. `scripts/build.sh test` builds
  and runs it. Keep it green at every step.
</content>
</invoke>
