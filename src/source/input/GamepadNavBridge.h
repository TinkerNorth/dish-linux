// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Lock-free Gamepad Focus Engine & Play Chord Detector (D-100):
//   - Bridges SDL gamepad D-pad / Left Stick / A / B / X / Y / LB / RB into Qt
//     UI navigation events across EVERY QML page, dialog, drawer, and overlay.
//   - Tracks active controller glyph family ("steamDeck"|"xbox"|"playstation"|"nintendo").
//   - 100% bypassed during unobstructed Game Mode Play EXCEPT for the 3
//     non-conflicting Play chords (never touching STEAM or `...` buttons):
//       * Command Overlay: LB+RB+Select+Start, OR Hold Select+Start 600 ms, OR L5
//       * Game <-> Desktop mode toggle: Hold Start 800 ms
//       * Send Guide button: Select + Y

#pragma once

#include <QObject>
#include <QString>

#include <atomic>
#include <cstdint>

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
    explicit GamepadNavBridge(QObject* parent = nullptr);

    // GUI-thread state setters (stored in atomics for lock-free reads on SdlInput).
    void setUiNavigationActive(bool active) noexcept {
        uiNavActive_.store(active, std::memory_order_release);
    }
    void setPlaySurfaceActive(bool active) noexcept {
        playSurfaceActive_.store(active, std::memory_order_release);
    }
    void setPlayOverlayOpen(bool open) noexcept {
        playOverlayOpen_.store(open, std::memory_order_release);
    }
    void setDesktopInputMode(bool desktopMode) noexcept {
        desktopInputMode_.store(desktopMode, std::memory_order_release);
    }

    // Updates detected glyph family from attached controller metadata.
    void updateActiveFamily(int vendorId, int productId, const QString& name);
    QString activeFamilyToken() const;

    // Hot-path SDL intercept callback (runs on ThreadRole::SdlInput, ZERO locks,
    // ZERO heap allocations). Returns true when UI navigation or a Play chord
    // consumed the frame so it does not leak to the remote game.
    static bool sdlInterceptThunk(void* ctx, std::uint16_t buttons, std::int16_t lx,
                                  std::int16_t ly, std::uint32_t extButtons) noexcept;

    bool processGamepadState(std::uint16_t buttons, std::int16_t lx, std::int16_t ly,
                             std::uint32_t extButtons, std::int64_t nowMs) noexcept;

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

  private:
    static void dispatchKeyToFocusedWindow(int qtKey);

    std::atomic<bool> uiNavActive_{true};
    std::atomic<bool> playSurfaceActive_{false};
    std::atomic<bool> playOverlayOpen_{false};
    std::atomic<bool> desktopInputMode_{false};
    std::atomic<std::uint8_t> family_{static_cast<std::uint8_t>(ControllerGlyphFamily::Xbox)};

    // SdlInput-thread-only edge & chord state (no mutex needed).
    std::uint16_t prevButtons_ = 0U;
    std::uint32_t prevExtButtons_ = 0U;
    int prevDir_ = 0; // 0=none, 1=up, 2=down, 3=left, 4=right
    std::int64_t nextRepeatMs_ = 0;

    std::int64_t selectStartHoldSinceMs_ = 0;
    bool selectStartFired_ = false;
    bool fourBtnChordFired_ = false;
    bool guideChordFired_ = false;
    std::int64_t startHoldSinceMs_ = 0;
    bool startHoldFired_ = false;
};

} // namespace dish::source::nav
