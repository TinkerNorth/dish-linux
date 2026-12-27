// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/input/GamepadNavBridge.h"

#include "core/model/Protocol.h"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMetaObject>
#include <QWindow>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>

namespace dish::source::nav {

namespace {

// XUSB button bits matching GamepadInputProcessor / Satellite wire format.
constexpr std::uint16_t kBtnDpadUp = 0x0001U;
constexpr std::uint16_t kBtnDpadDown = 0x0002U;
constexpr std::uint16_t kBtnDpadLeft = 0x0004U;
constexpr std::uint16_t kBtnDpadRight = 0x0008U;
constexpr std::uint16_t kBtnStart = 0x0010U;
constexpr std::uint16_t kBtnBack = 0x0020U;
constexpr std::uint16_t kBtnLB = 0x0100U;
constexpr std::uint16_t kBtnRB = 0x0200U;
constexpr std::uint16_t kBtnA = 0x1000U;
constexpr std::uint16_t kBtnB = 0x2000U;
constexpr std::uint16_t kBtnX = 0x4000U;
constexpr std::uint16_t kBtnY = 0x8000U;

constexpr std::int16_t kStickNavThreshold = 16000;
constexpr std::int64_t kRepeatInitialMs = 350;
constexpr std::int64_t kRepeatStepMs = 110;
constexpr std::int64_t kSelectStartHoldMs = 600;
constexpr std::int64_t kStartModeToggleMs = 800;

std::int64_t nowSteadyMs() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

bool containsNoCase(const std::string& hay, const char* needle) noexcept {
    const std::size_t nLen = std::strlen(needle);
    if (nLen == 0U || nLen > hay.size()) { return false; }
    for (std::size_t i = 0; i + nLen <= hay.size(); ++i) {
        bool match = true;
        for (std::size_t j = 0; j < nLen; ++j) {
            if (std::tolower(static_cast<unsigned char>(hay[i + j])) !=
                std::tolower(static_cast<unsigned char>(needle[j]))) {
                match = false;
                break;
            }
        }
        if (match) { return true; }
    }
    return false;
}

} // namespace

ControllerGlyphFamily detectGlyphFamily(int vendorId, int productId,
                                        const std::string& name) noexcept {
    if (vendorId == 0x28DE && productId == 0x1205) { return ControllerGlyphFamily::SteamDeck; }
    if (vendorId == 0x054C || containsNoCase(name, "dualsense") ||
        containsNoCase(name, "dualshock") || containsNoCase(name, "playstation") ||
        containsNoCase(name, "ps4") || containsNoCase(name, "ps5")) {
        return ControllerGlyphFamily::PlayStation;
    }
    if (vendorId == 0x057E || containsNoCase(name, "nintendo") || containsNoCase(name, "switch") ||
        containsNoCase(name, "joy-con")) {
        return ControllerGlyphFamily::Nintendo;
    }
    if (containsNoCase(name, "steam deck") || containsNoCase(name, "neptune")) {
        return ControllerGlyphFamily::SteamDeck;
    }
    return ControllerGlyphFamily::Xbox;
}

GamepadNavBridge::GamepadNavBridge(QObject* parent) : QObject(parent) {}

void GamepadNavBridge::updateActiveFamily(int vendorId, int productId, const QString& name) {
    const auto fam = detectGlyphFamily(vendorId, productId, name.toStdString());
    const auto raw = static_cast<std::uint8_t>(fam);
    if (family_.exchange(raw, std::memory_order_relaxed) != raw) { emit activeFamilyChanged(); }
}

QString GamepadNavBridge::activeFamilyToken() const {
    const auto fam = static_cast<ControllerGlyphFamily>(family_.load(std::memory_order_relaxed));
    return QString::fromLatin1(controllerGlyphFamilyToken(fam));
}

bool GamepadNavBridge::sdlInterceptThunk(void* ctx, std::uint16_t buttons, std::int16_t lx,
                                         std::int16_t ly, std::uint32_t extButtons) noexcept {
    auto* self = static_cast<GamepadNavBridge*>(ctx);
    if (self == nullptr) { return false; }
    return self->processGamepadState(buttons, lx, ly, extButtons, nowSteadyMs());
}

void GamepadNavBridge::dispatchKeyToFocusedWindow(int qtKey) {
    QWindow* win = QGuiApplication::focusWindow();
    if (win == nullptr) {
        const auto windows = QGuiApplication::topLevelWindows();
        for (QWindow* candidate : windows) {
            if (candidate != nullptr && candidate->isVisible()) {
                win = candidate;
                break;
            }
        }
    }
    if (win == nullptr) { return; }
    QKeyEvent press(QEvent::KeyPress, qtKey, Qt::NoModifier);
    QCoreApplication::sendEvent(win, &press);
    QKeyEvent release(QEvent::KeyRelease, qtKey, Qt::NoModifier);
    QCoreApplication::sendEvent(win, &release);
}

bool GamepadNavBridge::processGamepadState(std::uint16_t buttons, std::int16_t lx, std::int16_t ly,
                                           std::uint32_t extButtons, std::int64_t nowMs) noexcept {
    const bool playActive = playSurfaceActive_.load(std::memory_order_acquire);
    const bool overlayOpen = playOverlayOpen_.load(std::memory_order_acquire);
    const bool desktopMode = desktopInputMode_.load(std::memory_order_acquire);
    const bool navMode =
        uiNavActive_.load(std::memory_order_acquire) && (!playActive || overlayOpen);

    // ── 1. Play Surface Chords (active when Play is open) ────────────────────
    if (playActive) {
        // Chord A: LB + RB + Select + Start (immediate)
        constexpr auto kFourChord = static_cast<std::uint16_t>(
            static_cast<unsigned>(kBtnLB) | static_cast<unsigned>(kBtnRB) |
            static_cast<unsigned>(kBtnBack) | static_cast<unsigned>(kBtnStart));
        if ((buttons & kFourChord) == kFourChord) {
            if (!fourBtnChordFired_) {
                fourBtnChordFired_ = true;
                QMetaObject::invokeMethod(
                    this, [this] { emit playOverlayChordTriggered(); }, Qt::QueuedConnection);
            }
            prevButtons_ = buttons;
            prevExtButtons_ = extButtons;
            return true;
        }
        fourBtnChordFired_ = false;

        // Chord B: L5 back paddle on Steam Deck (edge)
        const bool l5Now = (extButtons & proto::kExtButtonLeftPaddle2) != 0U;
        const bool l5Prev = (prevExtButtons_ & proto::kExtButtonLeftPaddle2) != 0U;
        if (l5Now && !l5Prev && !overlayOpen) {
            QMetaObject::invokeMethod(
                this, [this] { emit playOverlayChordTriggered(); }, Qt::QueuedConnection);
            prevButtons_ = buttons;
            prevExtButtons_ = extButtons;
            return true;
        }

        // Chord C: Hold Select + Start for 600 ms
        constexpr std::uint16_t kSelectStart = kBtnBack | kBtnStart;
        if ((buttons & kSelectStart) == kSelectStart) {
            if (selectStartHoldSinceMs_ == 0) {
                selectStartHoldSinceMs_ = nowMs;
                selectStartFired_ = false;
            } else if (!selectStartFired_ &&
                       (nowMs - selectStartHoldSinceMs_) >= kSelectStartHoldMs) {
                selectStartFired_ = true;
                QMetaObject::invokeMethod(
                    this, [this] { emit playOverlayChordTriggered(); }, Qt::QueuedConnection);
                prevButtons_ = buttons;
                prevExtButtons_ = extButtons;
                return true;
            }
        } else {
            selectStartHoldSinceMs_ = 0;
            selectStartFired_ = false;
        }

        // Chord D: Select + Y -> Send Guide button
        constexpr std::uint16_t kGuideChord = kBtnBack | kBtnY;
        if ((buttons & kGuideChord) == kGuideChord) {
            if (!guideChordFired_) {
                guideChordFired_ = true;
                QMetaObject::invokeMethod(
                    this, [this] { emit sendGuideChordTriggered(); }, Qt::QueuedConnection);
            }
            prevButtons_ = buttons;
            prevExtButtons_ = extButtons;
            return true;
        }
        guideChordFired_ = false;

        // Chord E: Hold Start alone for 800 ms -> Game <-> Desktop toggle
        const bool startOnly = (buttons & kBtnStart) != 0U && (buttons & kBtnBack) == 0U;
        if (startOnly && !overlayOpen) {
            if (startHoldSinceMs_ == 0) {
                startHoldSinceMs_ = nowMs;
                startHoldFired_ = false;
            } else if (!startHoldFired_ && (nowMs - startHoldSinceMs_) >= kStartModeToggleMs) {
                startHoldFired_ = true;
                QMetaObject::invokeMethod(
                    this, [this] { emit playModeToggleChordTriggered(); }, Qt::QueuedConnection);
                prevButtons_ = buttons;
                prevExtButtons_ = extButtons;
                return true;
            }
        } else {
            startHoldSinceMs_ = 0;
            startHoldFired_ = false;
        }

        // Unobstructed Game Mode: 100% pass-through (zero UI interference!).
        if (!overlayOpen && !desktopMode) {
            prevButtons_ = buttons;
            prevExtButtons_ = extButtons;
            return false;
        }
    }

    if (!navMode) {
        prevButtons_ = buttons;
        prevExtButtons_ = extButtons;
        return false;
    }

    // ── 2. UI Focus Navigation (D-pad + Left Stick + Face/Shoulder buttons) ──
    int dir = 0;
    if ((buttons & kBtnDpadUp) != 0U || ly > kStickNavThreshold) {
        dir = 1;
    } else if ((buttons & kBtnDpadDown) != 0U || ly < -kStickNavThreshold) {
        dir = 2;
    } else if ((buttons & kBtnDpadLeft) != 0U || lx < -kStickNavThreshold) {
        dir = 3;
    } else if ((buttons & kBtnDpadRight) != 0U || lx > kStickNavThreshold) {
        dir = 4;
    }

    if (dir != 0 && (dir != prevDir_ || nowMs >= nextRepeatMs_)) {
        nextRepeatMs_ = nowMs + (dir != prevDir_ ? kRepeatInitialMs : kRepeatStepMs);
        const int key = dir == 1   ? Qt::Key_Up
                        : dir == 2 ? Qt::Key_Down
                        : dir == 3 ? Qt::Key_Left
                                   : Qt::Key_Right;
        const char* token = dir == 1 ? "up" : (dir == 2 ? "down" : (dir == 3 ? "left" : "right"));
        QMetaObject::invokeMethod(
            this,
            [this, key, token] {
                dispatchKeyToFocusedWindow(key);
                emit navigateDirection(QString::fromLatin1(token));
            },
            Qt::QueuedConnection);
    }
    prevDir_ = dir;

    const auto rising = [this, buttons](std::uint16_t bit) noexcept {
        return (buttons & bit) != 0U && (prevButtons_ & bit) == 0U;
    };

    if (rising(kBtnA)) {
        QMetaObject::invokeMethod(
            this,
            [this] {
                dispatchKeyToFocusedWindow(Qt::Key_Return);
                emit confirmPressed();
            },
            Qt::QueuedConnection);
    }
    if (rising(kBtnB)) {
        QMetaObject::invokeMethod(
            this,
            [this] {
                dispatchKeyToFocusedWindow(Qt::Key_Escape);
                emit backPressed();
            },
            Qt::QueuedConnection);
    }
    if (rising(kBtnX)) {
        QMetaObject::invokeMethod(
            this, [this] { emit secondaryActionPressed(); }, Qt::QueuedConnection);
    }
    if (rising(kBtnY)) {
        QMetaObject::invokeMethod(
            this, [this] { emit tertiaryActionPressed(); }, Qt::QueuedConnection);
    }
    if (rising(kBtnLB)) {
        QMetaObject::invokeMethod(this, [this] { emit prevTabPressed(); }, Qt::QueuedConnection);
    }
    if (rising(kBtnRB)) {
        QMetaObject::invokeMethod(this, [this] { emit nextTabPressed(); }, Qt::QueuedConnection);
    }

    prevButtons_ = buttons;
    prevExtButtons_ = extButtons;
    return true;
}

} // namespace dish::source::nav
