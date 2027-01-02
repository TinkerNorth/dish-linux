// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#pragma once

#include "ControllerShadow.h"
#include "GamepadInputProcessor.h"
#include "JoystickMapping.h"
#include "core/controllerdb/PadModel.h"
#include "core/input/DirtySet.h"
#include "core/input/HidTransport.h"
#include "core/input/OutputMailbox.h"
#include "core/input/UsbOutputReports.h"
#include "core/input/PumpPacing.h"
#include "core/thread/LatestValue.h"
#include "core/thread/SpscRing.h"
#include "architecture/TrackedMutex.h"
#include "core/thread/WorkerWake.h"

#include <QList>
#include <QObject>
#include <QString>
#include <QTimer>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <unordered_set>
#include <utility>

// SDL's own declarations of the handle and event types named below.
// SDL_events.h is the smallest SDL header that declares both event structs; it
// brings the game-controller and joystick headers with it. Every consumer of
// this header already compiles against SDL.
#include <SDL2/SDL_events.h>

namespace dish::source {
class PriorityRequester;
} // namespace dish::source

namespace dish::input {

// Pumps SDL_GameController events on a dedicated thread and forwards each
// state change to GamepadInputProcessor::publish from that same thread — the
// report flushes straight out of the input callback, never via a Qt event hop.
//
// Every open pad's record belongs to the SDL thread, which takes no lock: the GUI reads the
// device list as a snapshot the SDL thread hands over on attach, detach and battery change, and
// hands the SDL thread its inputs (the twin-suppressed ids, the remaps) the same way back.
class SDLGamepadBridge : public QObject {
    Q_OBJECT
  public:
    // What each pad's family is resolved through when it attaches and pinned for as long as it
    // stays (docs/controller-db.md section 6.5), and what the SDL thread asks for its priority
    // through as it starts (none asks for nothing). Fixed for the bridge's life; both outlive its
    // thread.
    SDLGamepadBridge(GamepadInputProcessor* processor, const controllerdb::PadModelResolver& models,
                     const source::PriorityRequester* priority = nullptr,
                     QObject* parent = nullptr);
    ~SDLGamepadBridge() override;

    // The policy is read once here; the SDL thread is its only reader.
    void start(pump::PumpPolicy policy = {});
    void stop();
    // True once initSdl() completes on the SDL thread; release/acquire synced with teardown.
    bool sdlReady() const { return sdlReady_.load(std::memory_order_acquire); }

    // Test-only opt-in allowing SDL_JoystickAttachVirtualEx pads (HotPathRig /
    // DishLockLawTests / test_sdl_bridge_devices). Production default is false
    // so third-party SDL virtual pads are rejected (DESK-EDGE-01).
    void setAllowSdlVirtualDevicesForTest(bool allow) noexcept {
        allowSdlVirtualForTest_.store(allow, std::memory_order_release);
    }

    // A snapshot of one attached device. Every field is classified once at
    // attach except the battery pair, which pollBatteries() refreshes.
    struct Device {
        QString id;
        QString name;
        bool motionCapable = false;
        bool hasLightbar = false;
        // 0..100 or 0xFF (unknown); `batteryStatus` is a kBatteryStatus*
        // constant. 0xFF / 0 until the first poll completes.
        std::uint8_t batteryLevel = 0xFF;
        std::uint8_t batteryStatus = 0;
        // 0 when SDL could not report it. Lets AppModel pair this device with a
        // USB-direct raw-HID twin of the same model — see setSuppressedDeviceIds.
        int vendorId = 0;
        int productId = 0;
        // Only raw joysticks decode through the mapJoystick / JoystickRemap
        // path, so only they are remappable; a game controller uses SDL's own
        // mapping and ignores any remap.
        bool isRawJoystick = false;
        // A pad with no touch source always declares touchpadMode "off".
        bool hasTouchpad = false;
        // Whether SDL can actually drive this pad's motors (the probe, not the
        // model DB) — what CAP_RUMBLE advertises for a Standard-path slot.
        bool hasRumble = false;
        // Whether SDL's driver drives the pad's trigger motors
        // (SDL_GameControllerHasRumbleTriggers): the bench's trigger rumble, which no host message
        // carries.
        bool hasTriggerRumble = false;
        // Whether SDL's mapping for the pad has a paddle or misc1 (an Elite, an
        // Edge, the Steam Deck's own controls): what the pad sources of the
        // protocol 4 extended-buttons word.
        bool hasExtendedButtons = false;
        // Classified at attach from SDL's device path. Gates the USB-path stamp
        // in AppModel::rebuild — a wireless pad has no USB path to switch.
        // False when SDL reports no path, which leaves
        // the wired presentation in place and so fails safe.
        bool bluetooth = false;
        // Who made the node's HID device (sysfs: HIDP under its HCI connection, or uhid), and the
        // node, which the support report reads the link through. Only the verdict leaves.
        dish::input::BluetoothHidOrigin bluetoothOrigin =
            dish::input::BluetoothHidOrigin::NotBluetooth;
        std::string hidNode;
        // The family its USB identity resolved to at attach, pinned: the effect builders and the
        // capability solve read it, so a database that lands meanwhile applies at its next attach.
        usbparse::HidParser parser = usbparse::HidParser::None;
        // GUID plus the serial where the driver exposes one (a Sony pad's is its
        // Bluetooth address), so a standing binding follows the pad and not the
        // order pads were plugged.
        QString identity{};
    };
    // The latest list the SDL thread handed over, sorted by instance id. Any thread but the SDL
    // thread; readers take bridge.devices among themselves.
    QList<Device> devices() const;

    // ── USB-direct twin-dedup seam ───────────────────────────────────────────
    // A pad visible to BOTH SDL and the raw-HID USB-direct gateway must
    // stream via exactly one path. AppModel installs the SDL ids that are twins
    // of an active USB-direct synthetic; the input thread then skips
    // publish()/publishMotion()/publishTouchpad() for them. On claim-failure or
    // detach the set recomputes without that id and SDL resumes. Empty by
    // default, so nothing is suppressed until asked.
    void setSuppressedDeviceIds(const std::unordered_set<std::string>& ids);

    // ── Per-(vid,pid) raw-joystick REMAP seam ────────────────────────────────
    // rebuildJoystickState maps under the remap stored for the device's
    // (vid,pid), or the default JoystickRemap when none is set.
    void setJoystickRemap(int vendorId, int productId, const input::JoystickRemap& remap);
    void clearJoystickRemap(int vendorId, int productId);

    // ── Input-capture seam (the "press a button to assign it" mode) ──────────
    // When ON, the JOY event cases additionally emit rawJoystickInput so the
    // remap page can tell WHICH raw input the user pressed. Streaming continues
    // during capture, and the flag costs a relaxed atomic load when off.
    void setJoystickCaptureEnabled(bool enabled);

    // ── Idle-power pacing gates ──────────────────────────────────────────────
    // The 500 us (2 kHz) pump cadence runs ONLY while at least one non-suppressed
    // open SDL pad is actively streaming, inspected, or capturing raw inputs.
    // When idle, the SDL thread sleeps on idleWake_ at kIdlePollPeriod (100 ms)
    // and wakes immediately via wakeIdle() on any route/inspection/capture/feedback edge.
    void setStreamingActive(bool active);
    void setInspectionActive(bool active);
    bool highRatePumping() const { return highRatePumping_.load(std::memory_order_relaxed); }
    std::uint64_t pumpCycles() const { return pumpCycles_.load(std::memory_order_relaxed); }

    // Feedback for a pad, by its processor device index. Callable from any thread (in practice a
    // SatelliteClient receive thread): the newest value of each kind waits in the device's mailbox
    // and the next pump cycle makes the SDL call on the SDL thread, so a burst collapses to its
    // last value and nothing queues. A device the bridge does not hold drops it there.
    //
    // Rumble is vibration only and never touches the LED. Magnitudes are on the XUSB 16-bit scale
    // so they pass through SDL2 verbatim, and `durationMs == 0` is forwarded as-is because SDL
    // already reads it as "stop". The lightbar is a no-op for pads without an LED.
    void postRumble(GamepadInputProcessor::DeviceIndex device, std::uint16_t strongMagnitude,
                    std::uint16_t weakMagnitude, std::uint16_t durationMs);
    void postLightbar(GamepadInputProcessor::DeviceIndex device, std::uint8_t r, std::uint8_t g,
                      std::uint8_t b);
    // The trigger motors, on the same 16-bit scale and with the same duration rule.
    void postTriggerRumble(GamepadInputProcessor::DeviceIndex device, std::uint16_t left,
                           std::uint16_t right, std::uint16_t durationMs);

    // The DualSense surfaces SDL has no typed call for. Each is built into the
    // family's own OUT report by core/input/UsbOutputReports.h on the SDL
    // thread (the per-pad FeedbackState shadow lives there) and handed to
    // SDL_GameControllerSendEffect, which only SDL's HIDAPI drivers implement:
    // every other backend refuses it, and the router never routes here for one
    // of those (SlotFeedbackInputs::standardEffects).
    void
    postTriggerEffects(GamepadInputProcessor::DeviceIndex device,
                       const std::array<std::uint8_t, usbout::kTriggerEffectBlockBytes>& left,
                       const std::array<std::uint8_t, usbout::kTriggerEffectBlockBytes>& right);
    void postPlayerLeds(GamepadInputProcessor::DeviceIndex device, std::uint8_t ledMask);
    void postMicLed(GamepadInputProcessor::DeviceIndex device, std::uint8_t state);
    // Stops any running motors (and optionally releases stiff DualSense triggers) for `device`.
    // No-op if the pad's mailbox is already at rest.
    void stopMotors(GamepadInputProcessor::DeviceIndex device, bool releaseTriggers = false);

    // Optional lock-free observer invoked on SdlInput for controller navigation
    // and chords (D-100 GamepadNavBridge). Installed once before start().
    struct RawButtonState {
        int vendorId = 0;
        int productId = 0;
        std::uint16_t buttons = 0;
        std::uint32_t extButtons = 0;
        std::uint8_t lt = 0;
        std::uint8_t rt = 0;
        std::int16_t lx = 0;
        std::int16_t ly = 0;
        std::int16_t rx = 0;
        std::int16_t ry = 0;
        bool suppressed = false;
    };
    using NavInterceptFn = bool (*)(void* ctx, const RawButtonState& state) noexcept;
    void setNavIntercept(NavInterceptFn fn, void* ctx) noexcept {
        navInterceptCtx_.store(ctx, std::memory_order_relaxed);
        navInterceptFn_.store(fn, std::memory_order_release);
    }
    void setInsideGamescope(bool inside) noexcept {
        insideGamescope_.store(inside, std::memory_order_release);
    }

  signals:
    void devicesChanged();

    // An audio ENDPOINT appeared or vanished (SDL_AUDIODEVICEADDED/REMOVED).
    // The bridge owns the one SDL event pump, so the events surface here, but
    // SDL_INIT_AUDIO's lifecycle belongs to SdlAudioGateway — this signal only
    // tells the pad-to-endpoint route resolver to re-run. Queued to the GUI
    // thread; no payload, since the resolver re-enumerates wholesale anyway.
    void audioDevicesChanged();

    // A raw joystick input observed while capture is enabled. `deviceId` is the
    // "sdl:<iid>" id; `kind` is 0=axis / 1=button / 2=hat; `index` is the raw
    // source index; `value` is the axis int16 / 1 for a button press / the
    // SDL_HAT_* bitmask for a hat. The GUI thread (AppModel → AppViewModel) maps
    // the deviceId to a slot and routes it to the output being assigned. Emitted
    // via QueuedConnection so it crosses from the SDL thread to the GUI thread.
    void rawJoystickInput(QString deviceId, int kind, int index, int value);

  private:
    using TimePoint = std::chrono::steady_clock::time_point;

    void runLoop();
    // One pump cycle: every queued SDL event, then the output queue, then the batteries when their
    // sweep is due.
    void pumpOnce(TimePoint now);
    bool needsHighRate() const;
    void wakeIdle() noexcept;

    // Coarse idle wait when no non-suppressed SDL pad is streaming, inspected, or capturing:
    // avoids both the 2 kHz active pump and SDL2's internal 1 ms SDL_WaitEventTimeout spin.
    static constexpr std::chrono::milliseconds kIdlePollPeriod{100};
    static constexpr int kPeepBatch = 32;
    static constexpr std::chrono::seconds kBatterySweepInterval{1};
    static constexpr std::size_t kMaxPads = 32;

    // What the GUI hands the SDL thread.
    struct Inputs {
        std::unordered_set<std::string> suppressed;
        std::map<std::pair<int, int>, JoystickRemap> remaps;
    };

    enum class PadKind : std::uint8_t { Free, Controller, Joystick };
    struct AccelCache {
        float ax = 0.0f;
        float ay = 0.0f;
        float az = 0.0f;
    };
    // `id` is the protocol's monotonic per-finger tracking id: it is bumped
    // once on every fresh contact (the SDL_CONTROLLERTOUCHPADDOWN false→true
    // edge) so the receiver can correlate a finger across frames even when the
    // other finger lifts. It wraps freely (uint8). `x`/`y` are already scaled to
    // the wire int16.
    struct TouchFinger {
        bool active = false;
        std::uint8_t id = 0;
        std::int16_t x = 0;
        std::int16_t y = 0;
    };
    struct TouchState {
        std::array<TouchFinger, 2> fingers{};
    };

    // One open pad, everything the SDL thread knows about it.
    struct Pad {
        int iid = -1;
        PadKind kind = PadKind::Free;
        SDL_GameController* gc = nullptr;
        SDL_Joystick* js = nullptr;
        std::string id;
        std::optional<GamepadInputProcessor::DeviceIndex> index;
        Device device;
        bool suppressed = false;
        JoystickRemap remap{};
        ControllerShadow shadow;
        std::optional<AccelCache> accel;
        TouchState touch;
        TimePoint lastBatteryPoll{};
        usbout::FeedbackState effectState{};
    };

    void dispatchSdlEvent(const SDL_Event& ev);
    void onRawJoystickInput(int iid, CaptureKind kind, int index, int value, bool deliberate);
    void closeAllDevices();

    void applySdlHints();
    bool initSdl();
    void onControllerAdded(const SDL_Event& ev);
    usbparse::HidParser resolvedFamily(int vendorId, int productId) const;
    void onControllerRemoved(const SDL_Event& ev);
    void onJoystickAdded(const SDL_Event& ev);
    void onJoystickRemoved(const SDL_Event& ev);
    // A free record for a pad that just opened, or null when the table is full.
    Pad* claimPad(int iid, PadKind kind);
    void releasePad(Pad& pad);
    // Registers the pad with the processor and installs its default dead zones.
    void registerPad(Pad& pad);
    Pad* padFor(int iid);
    std::optional<std::size_t> slotOf(int iid) const;
    bool isRawJoystick(int iid) const;
    void markDirty(int iid);
    void rebuildDirty();
    // Takes the GUI's newest inputs, when it handed any over, into every open pad.
    void adoptInputs();
    void applyInputs(Pad& pad) const;
    // Hands the GUI a fresh device list and tells it so.
    void publishDevices();

    // Dedicated off-thread feedback worker so blocking SDL HID rumble/LED/effect
    // writes never stall the 2 kHz SdlInput loop (D-101 P1-L5).
    struct FeedbackSlot {
        // bit 0: active handle present; bits 1..31: in-flight reader refcount.
        std::atomic<std::uint32_t> state{0U};
        PadKind kind = PadKind::Free;
        SDL_GameController* gc = nullptr;
        SDL_Joystick* js = nullptr;
        usbparse::HidParser parser = usbparse::HidParser::None;
        usbout::FeedbackState effectState{};
        // 12 ms feedback cadence & dedup guard (feedbackThread_ only).
        std::int64_t lastRumbleUs = 0;
        std::uint16_t lastRumbleStrong = 0;
        std::uint16_t lastRumbleWeak = 0;
        std::int64_t lastLedUs = 0;
        std::uint8_t lastLedR = 0;
        std::uint8_t lastLedG = 0;
        std::uint8_t lastLedB = 0;
        bool hasLastLed = false;
    };

    void feedbackLoop();
    void publishFeedbackSlot(const Pad& pad);
    void retireFeedbackSlot(std::optional<GamepadInputProcessor::DeviceIndex> index);
    void drainFeedbackMailboxes(bool forceFlush = false);
    static void applyFeedbackOutput(FeedbackSlot& slot, const OutputMailbox::Taken& taken);
    static void applyFeedbackControllerOutput(FeedbackSlot& slot,
                                              const OutputMailbox::Taken& taken);
    static void applyFeedbackJoystickOutput(FeedbackSlot& slot, const OutputMailbox::Taken& taken);
    static void sendEffect(SDL_GameController* gc, std::size_t reportBytes,
                           const std::array<std::uint8_t, usbout::kMaxOutputReportBytes>& report);
    void rebuildState(Pad& pad);
    // RAW-joystick twin of rebuildState: reads an open SDL_Joystick's current
    // raw axis/button/hat state, runs the SDL-free JoystickMapping default
    // layout, and publishes the resulting report — the SAME processor path the
    // game-controller rebuildState uses. Only for pads SDL does NOT recognise
    // as game controllers.
    void rebuildJoystickState(Pad& pad);

    // Fixed caps, so the per-event read allocates nothing. A pad with more inputs than a cap is
    // truncated, which loses nothing because the layouts reference only low indices.
    static constexpr int kMaxJoystickAxes = 32;
    static constexpr int kMaxJoystickButtons = 64;
    static constexpr int kMaxJoystickHats = 8;
    static JoystickSnapshot readJoystick(SDL_Joystick* js, std::int16_t (&axes)[kMaxJoystickAxes],
                                         bool (&buttons)[kMaxJoystickButtons],
                                         std::uint8_t (&hats)[kMaxJoystickHats]);
    void handleSensorEvent(const SDL_ControllerSensorEvent& ev);
    void handleTouchpadEvent(const SDL_ControllerTouchpadEvent& ev);
    static void applyTouchFinger(TouchState& ts, const SDL_ControllerTouchpadEvent& ev);
    void pollBatteries(TimePoint now);
    void hostBatteryLoop();
    void drainRetiredInputs() const;
    void maybeEmitCapture(int iid, int kind, int index, int value);

    GamepadInputProcessor* processor_;
    std::thread thread_;
    std::thread feedbackThread_;
    std::thread hostBatteryThread_;
    thread::WorkerWake feedbackWake_;
    thread::WorkerWake hostBatteryWake_;
    std::atomic<bool> started_{false};
    std::atomic<bool> running_{false};
    std::atomic<bool> feedbackRunning_{false};
    std::atomic<bool> feedbackPending_{false};
    bool shouldRejectSdlDevice(int deviceIndex, int vid, int pid, const char* name,
                               const char* devPath) const;
    std::atomic<bool> insideGamescope_{false};
    std::atomic<bool> allowSdlVirtualForTest_{false};
    std::atomic<bool> sdlReady_{false};
    std::atomic<NavInterceptFn> navInterceptFn_{nullptr};
    std::atomic<void*> navInterceptCtx_{nullptr};
    pump::PumpPolicy policy_{};
    const source::PriorityRequester* const priority_;
    const controllerdb::PadModelResolver& resolver_;

    // Host battery sampled off-thread (never on nice -10 SdlInput): high byte =
    // level (0..100 or 0xFF), low byte = status.
    std::atomic<std::uint16_t> hostBatteryPacked_{0xFF00U};

    // Per-pad battery readings written lock-free by SdlInput and overlaid onto
    // devices() on the GUI thread, eliminating heap allocs and QMetaObject calls
    // from pollBatteries().
    struct PadBatterySlot {
        std::atomic<int> iid{-1};
        std::atomic<std::uint16_t> packed{0xFF00U};
    };
    std::array<PadBatterySlot, kMaxPads> padBatteries_{};
    std::atomic<bool> batteryChanged_{false};
    QTimer* batteryNotifyTimer_ = nullptr;

    // SDL thread only.
    std::array<Pad, kMaxPads> pads_{};
    DirtySet<kMaxPads> dirty_;
    int openPads_ = 0;
    TimePoint lastBatterySweep_{};
    std::unique_ptr<const Inputs> inputs_ = std::make_unique<const Inputs>();
    mutable thread::SpscRing<const Inputs*, 16> retiredInputs_;
    // Serializes non-SDL consumers draining retiredInputs_ (never taken by the
    // SDL input thread and never nested with inputsMtx_ or devicesMtx_).
    mutable thread::TrackedMutex retiredInputsMtx_{"bridge.retiredInputs"};

    // The device list, from the SDL thread to devices(); readers keep the latest under devicesMtx_.
    mutable thread::LatestValue<QList<Device>> devicesBox_;
    mutable thread::TrackedMutex devicesMtx_{"bridge.devices"};
    mutable QList<Device> devices_;

    // The GUI's inputs to the SDL thread: the setters edit their copy under inputsMtx_ and hand
    // the SDL thread an immutable one, which it adopts at the top of its next cycle.
    thread::TrackedMutex inputsMtx_{"bridge.inputs"};
    Inputs inputsDraft_;
    thread::LatestValue<const Inputs> inputsBox_;

    // Capture mode flag (see setJoystickCaptureEnabled). A relaxed atomic so the
    // JOY event cases can gate the emit with no lock when capture is off (the
    // overwhelmingly common case).
    std::atomic<bool> captureEnabled_{false};

    // High-rate cadence gates + lock-free idle wakeup semaphore.
    std::atomic<bool> streamingActive_{false};
    std::atomic<bool> inspectionActive_{false};
    std::atomic<bool> wakePending_{false};
    std::atomic<bool> highRatePumping_{false};
    std::atomic<std::uint64_t> pumpCycles_{0};
    thread::WorkerWake idleWake_;

    // One mailbox and lock-free handle slot per processor device index: written
    // by whoever routes feedback to the device and consumed on feedbackThread_.
    std::array<OutputMailbox, GamepadInputProcessor::kMaxDevices> mailboxes_;
    std::array<FeedbackSlot, GamepadInputProcessor::kMaxDevices> feedbackSlots_;
};

} // namespace dish::input
