// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Lock-free Gamepad Focus Engine, Play Chord Detector, and Desktop Mode
// Controller Virtual Mouse (D-99, D-100, D-113):
//   - Runs on ThreadRole::SdlInput and ThreadRole::UsbReader with ZERO locks,
//     ZERO heap allocations, and ZERO QMetaObject::invokeMethod calls:
//     * Discrete nav/chord events coalesce via wait-free atomic bitmask + eventfd wake.
//     * Per-device edge/chord/virtual-mouse state lives in a fixed 64-slot
//       array indexed by DeviceIndex (strictly single-writer per device -> TSan-clean!).
//     * 2 kHz Desktop Mode Virtual Mouse deltas coalesce via lock-free atomics.
//   - `uiNavActive_` defaults strictly to `false` (never steals Desktop Linux pads!).
//   - 100% bypassed during unobstructed Game Mode Play EXCEPT for the 3
//     non-conflicting Play chords (never touching STEAM or `...` buttons):
//       * Command Overlay: LB+RB+Select+Start, OR Hold Select+Start 600 ms, OR L5
//       * Game <-> Desktop mode toggle: Hold Start 800 ms
//       * Send Guide button: Select + Y

#pragma once

#include "core/input/VirtualMouseController.h"

#include <QObject>
#include <QSocketNotifier>
#include <QString>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace dish::source::nav {

enum class ControllerGlyphFamily : std::uint8_t {
    Xbox = 0,
    PlayStation = 1,
    Nintendo = 2,
    SteamDeck = 3,
};

inline constexpr const char* controllerGlyphFamilyToken(ControllerGlyphFamily f) noexcept {
    switch (f) {
    case ControllerGlyphFamily::SteamDeck:
        return "steamDeck";
    case ControllerGlyphFamily::PlayStation:
        return "playstation";
    case ControllerGlyphFamily::Nintendo:
        return "nintendo";
    case ControllerGlyphFamily::Xbox:
    default:
        return "xbox";
    }
}

// Pure classifier from VID/PID/name -> glyph family for dynamic prompt bars.
ControllerGlyphFamily detectGlyphFamily(int vendorId, int productId,
                                        const std::string& name) noexcept;

class GamepadNavBridge : public QObject {
    Q_OBJECT

  public:
    static constexpr std::size_t kMaxNavPads = 64U;

    explicit GamepadNavBridge(QObject* parent = nullptr);
    ~GamepadNavBridge() override;

    // GUI-thread state setters (stored in atomics for lock-free reads on SdlInput/UsbReader).
    void setUiNavigationActive(bool active) noexcept {
        uiNavActive_.store(active, std::memory_order_release);
    }
    bool uiNavigationActive() const noexcept {
        return uiNavActive_.load(std::memory_order_acquire);
    }
    void setPlaySurfaceActive(bool active) noexcept {
        playSurfaceActive_.store(active, std::memory_order_release);
    }
    void setPlayOverlayOpen(bool open) noexcept {
        playOverlayOpen_.store(open, std::memory_order_release);
    }
    void setPlayChromeInteractive(bool interactive) noexcept {
        playChromeInteractive_.store(interactive, std::memory_order_release);
    }
    void setDesktopInputMode(bool desktopMode) noexcept {
        desktopInputMode_.store(desktopMode, std::memory_order_release);
    }
    void setVirtualMouseSwapSticks(bool swap) noexcept {
        vmSwapSticks_.store(swap, std::memory_order_release);
    }

    // Updates detected glyph family from attached controller metadata.
    void updateActiveFamily(int vendorId, int productId, const QString& name);
    QString activeFamilyToken() const;

    // Hot-path intercept callbacks (ZERO locks, ZERO heap allocations, ZERO QMetaObject calls).
    // Returns true when UI navigation, a Play chord, or Desktop Mode Virtual Mouse consumed
    // the frame.
    static bool sdlInterceptThunk(void* ctx, std::uint32_t padKey, std::uint16_t buttons,
                                  std::int16_t lx, std::int16_t ly, std::int16_t rx,
                                  std::int16_t ry, std::uint8_t lt, std::uint8_t rt,
                                  std::uint32_t extButtons) noexcept;
    static bool sdlInterceptThunk(void* ctx, std::uint16_t buttons, std::int16_t lx,
                                  std::int16_t ly, std::int16_t rx, std::int16_t ry,
                                  std::uint8_t lt, std::uint8_t rt,
                                  std::uint32_t extButtons) noexcept;

    bool processGamepadStateForPad(std::uint32_t padKey, std::uint16_t buttons, std::int16_t lx,
                                   std::int16_t ly, std::uint32_t extButtons, std::int64_t nowMs,
                                   std::int16_t rx = 0, std::int16_t ry = 0, std::uint8_t lt = 0,
                                   std::uint8_t rt = 0) noexcept;

    bool processGamepadState(std::uint16_t buttons, std::int16_t lx, std::int16_t ly,
                             std::uint32_t extButtons, std::int64_t nowMs, std::int16_t rx = 0,
                             std::int16_t ry = 0, std::uint8_t lt = 0,
                             std::uint8_t rt = 0) noexcept {
        return processGamepadStateForPad(0U, buttons, lx, ly, extButtons, nowMs, rx, ry, lt, rt);
    }

    // Drains queued lock-free events on the GUI thread (called automatically by
    // QSocketNotifier on wakeFd_, or synchronously in headless unit tests).
    void drainPendingEvents();

  signals:
    void activeFamilyChanged();
    void navigateDirection(const QString& dir); // "up"|"down"|"left"|"right"
    void confirmPressed();                      // A
    void backPressed();                         // B
    void secondaryActionPressed();              // X
    void tertiaryActionPressed();               // Y
    void prevTabPressed();                      // LB
    void nextTabPressed();                      // RB
    void playOverlayChordTriggered();           // LB+RB+Select+Start | Hold Select+Start 600ms | L5
    void playModeToggleChordTriggered();        // Hold Start 800ms
    void sendGuideChordTriggered();             // Select + Y
    void oskToggleRequested();                  // Desktop Mode Virtual Mouse Y button
    void virtualMouseMoved(int dx, int dy, std::uint8_t buttons, int wheelV, int wheelH);

  private:
    enum class NavEventKind : std::uint8_t {
        None = 0,
        DirUp = 1,
        DirDown = 2,
        DirLeft = 3,
        DirRight = 4,
        Confirm = 5,
        Back = 6,
        Secondary = 7,
        Tertiary = 8,
        PrevTab = 9,
        NextTab = 10,
        OverlayChord = 11,
        ModeToggleChord = 12,
        GuideChord = 13,
        OskRequested = 14,
    };

    // Single-writer per DeviceIndex slot: guarantees zero cross-pad chord clobbering
    // and zero TSan races when SdlInput and UsbReader publish simultaneously.
    struct PadNavState {
        std::uint16_t prevButtons = 0U;
        std::uint32_t prevExtButtons = 0U;
        int prevDir = 0; // 0=none, 1=up, 2=down, 3=left, 4=right
        std::int64_t nextRepeatMs = 0;
        std::int64_t lastVmTickMs = 0;
        bool prevDesktopMode = false;
        dish::input::VirtualMouseController virtualMouse{};
        std::int64_t selectStartHoldSinceMs = 0;
        bool selectStartFired = false;
        bool fourBtnChordFired = false;
        bool guideChordFired = false;
        std::int64_t startHoldSinceMs = 0;
        bool startHoldFired = false;
    };

    void postEvent(NavEventKind kind) noexcept;
    void signalWake() noexcept;
    static void dispatchKeyToFocusedWindow(int qtKey);

    // Strictly false by default (LH-XPLAT-02): Desktop Linux pads pass through unless
    // InputOwnershipCoordinator explicitly enables Handheld UI navigation.
    std::atomic<bool> uiNavActive_{false};
    std::atomic<bool> playSurfaceActive_{false};
    std::atomic<bool> playOverlayOpen_{false};
    std::atomic<bool> playChromeInteractive_{false};
    std::atomic<bool> desktopInputMode_{false};
    std::atomic<bool> vmSwapSticks_{false};
    std::atomic<std::uint8_t> family_{static_cast<std::uint8_t>(ControllerGlyphFamily::Xbox)};

    // Wait-free multi-producer (SdlInput + UsbReader) -> GUI atomic event bitmask + eventfd wake.
    std::atomic<std::uint32_t> pendingEvents_{0U};
    int wakeFd_ = -1;
    std::atomic<bool> wakeSignalled_{false};
    std::unique_ptr<QSocketNotifier> wakeNotifier_;

    // Lock-free coalescing Virtual Mouse accumulator.
    std::atomic<int> vmDx_{0};
    std::atomic<int> vmDy_{0};
    std::atomic<int> vmWheelV_{0};
    std::atomic<int> vmWheelH_{0};
    std::atomic<std::uint8_t> vmButtons_{0U};
    std::atomic<bool> vmDirty_{false};

    std::array<PadNavState, kMaxNavPads> padStates_{};
};

} // namespace dish::source::nav
