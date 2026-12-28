// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/input/GamepadNavBridge.h"

#include "core/model/Protocol.h"
#include "source/screen/ScreenMediaSocket.h"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QWindow>

#include <unistd.h>

#include <chrono>
#include <cctype>

namespace dish::source::nav {

namespace {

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
constexpr std::int64_t kRepeatInitialMs = 380;
constexpr std::int64_t kRepeatStepMs = 110;
constexpr std::int64_t kSelectStartHoldMs = 600;
constexpr std::int64_t kStartModeToggleMs = 800;

bool containsFolded(const std::string& haystack, const char* needle) noexcept {
    if (needle == nullptr || needle[0] == '\0') { return false; }
    std::string lower;
    lower.reserve(haystack.size());
    for (const char c : haystack) {
        lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return lower.find(needle) != std::string::npos;
}

std::int64_t steadyNowMs() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

} // namespace

ControllerGlyphFamily detectGlyphFamily(int vendorId, int productId,
                                        const std::string& name) noexcept {
    // Valve Steam Deck Neptune (28de:1205) / Steam Controller
    if (vendorId == 0x28DE && (productId == 0x1205 || containsFolded(name, "steam deck") ||
                               containsFolded(name, "neptune"))) {
        return ControllerGlyphFamily::SteamDeck;
    }
    // Sony DualSense / DualShock (VID 0x054C)
    if (vendorId == 0x054C || containsFolded(name, "dualsense") ||
        containsFolded(name, "dualshock") || containsFolded(name, "playstation")) {
        return ControllerGlyphFamily::PlayStation;
    }
    // Nintendo Switch Pro / Joy-Con (VID 0x057E)
    if (vendorId == 0x057E || containsFolded(name, "nintendo") ||
        containsFolded(name, "switch pro") || containsFolded(name, "joy-con")) {
        return ControllerGlyphFamily::Nintendo;
    }
    return ControllerGlyphFamily::Xbox;
}

GamepadNavBridge::GamepadNavBridge(QObject* parent)
    : QObject(parent), wakeFd_(screen::openWakeFd()) {
    if (wakeFd_ >= 0 && QCoreApplication::instance() != nullptr) {
        wakeNotifier_ = std::make_unique<QSocketNotifier>(wakeFd_, QSocketNotifier::Read, this);
        QObject::connect(wakeNotifier_.get(), &QSocketNotifier::activated, this,
                         [this]() { drainPendingEvents(); });
    }
}

GamepadNavBridge::~GamepadNavBridge() {
    wakeNotifier_.reset();
    if (wakeFd_ >= 0) {
        ::close(wakeFd_);
        wakeFd_ = -1;
    }
}

void GamepadNavBridge::updateActiveFamily(int vendorId, int productId, const QString& name) {
    const ControllerGlyphFamily next = detectGlyphFamily(vendorId, productId, name.toStdString());
    const auto nextU8 = static_cast<std::uint8_t>(next);
    if (family_.exchange(nextU8, std::memory_order_acq_rel) != nextU8) {
        emit activeFamilyChanged();
    }
}

QString GamepadNavBridge::activeFamilyToken() const {
    const auto fam = static_cast<ControllerGlyphFamily>(family_.load(std::memory_order_acquire));
    return QString::fromLatin1(controllerGlyphFamilyToken(fam));
}

bool GamepadNavBridge::sdlInterceptThunk(void* ctx, std::uint16_t buttons, std::int16_t lx,
                                         std::int16_t ly, std::int16_t rx, std::int16_t ry,
                                         std::uint8_t lt, std::uint8_t rt,
                                         std::uint32_t extButtons) noexcept {
    auto* self = static_cast<GamepadNavBridge*>(ctx);
    if (self == nullptr) { return false; }
    return self->processGamepadState(buttons, lx, ly, extButtons, steadyNowMs(), rx, ry, lt, rt);
}

void GamepadNavBridge::signalWake() noexcept {
    if (wakeFd_ >= 0 && !wakeSignalled_.exchange(true, std::memory_order_acq_rel)) {
        screen::signalWakeFd(wakeFd_);
    }
}

void GamepadNavBridge::postEvent(NavEventKind kind) noexcept {
    if (eventQueue_.tryPush(kind)) { signalWake(); }
}

void GamepadNavBridge::dispatchKeyToFocusedWindow(int qtKey) {
    QWindow* win = QGuiApplication::focusWindow();
    if (win == nullptr) {
        const auto windows = QGuiApplication::topLevelWindows();
        for (QWindow* w : windows) {
            if (w != nullptr && w->isVisible()) {
                win = w;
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

void GamepadNavBridge::drainPendingEvents() {
    if (wakeFd_ >= 0) { screen::drainWakeFd(wakeFd_); }
    wakeSignalled_.store(false, std::memory_order_release);

    NavEventKind kind = NavEventKind::None;
    while (eventQueue_.tryPop(kind)) {
        switch (kind) {
        case NavEventKind::None:
            break;
        case NavEventKind::DirUp:
            dispatchKeyToFocusedWindow(Qt::Key_Up);
            emit navigateDirection(QStringLiteral("up"));
            break;
        case NavEventKind::DirDown:
            dispatchKeyToFocusedWindow(Qt::Key_Down);
            emit navigateDirection(QStringLiteral("down"));
            break;
        case NavEventKind::DirLeft:
            dispatchKeyToFocusedWindow(Qt::Key_Left);
            emit navigateDirection(QStringLiteral("left"));
            break;
        case NavEventKind::DirRight:
            dispatchKeyToFocusedWindow(Qt::Key_Right);
            emit navigateDirection(QStringLiteral("right"));
            break;
        case NavEventKind::Confirm:
            dispatchKeyToFocusedWindow(Qt::Key_Return);
            emit confirmPressed();
            break;
        case NavEventKind::Back:
            // Emit backPressed() exclusively so AppShell.handleBack() is the
            // single centralized Back authority (never double-fires Escape).
            emit backPressed();
            break;
        case NavEventKind::Secondary:
            emit secondaryActionPressed();
            break;
        case NavEventKind::Tertiary:
            emit tertiaryActionPressed();
            break;
        case NavEventKind::PrevTab:
            emit prevTabPressed();
            break;
        case NavEventKind::NextTab:
            emit nextTabPressed();
            break;
        case NavEventKind::OverlayChord:
            emit playOverlayChordTriggered();
            break;
        case NavEventKind::ModeToggleChord:
            emit playModeToggleChordTriggered();
            break;
        case NavEventKind::GuideChord:
            emit sendGuideChordTriggered();
            break;
        case NavEventKind::OskRequested:
            emit oskToggleRequested();
            break;
        }
    }

    if (vmDirty_.exchange(false, std::memory_order_acq_rel)) {
        const int dx = vmDx_.exchange(0, std::memory_order_acq_rel);
        const int dy = vmDy_.exchange(0, std::memory_order_acq_rel);
        const int wv = vmWheelV_.exchange(0, std::memory_order_acq_rel);
        const int wh = vmWheelH_.exchange(0, std::memory_order_acq_rel);
        const std::uint8_t btns = vmButtons_.load(std::memory_order_acquire);
        emit virtualMouseMoved(dx, dy, btns, wv, wh);
    }
}

bool GamepadNavBridge::processGamepadState(std::uint16_t buttons, std::int16_t lx, std::int16_t ly,
                                           std::uint32_t extButtons, std::int64_t nowMs,
                                           std::int16_t rx, std::int16_t ry, std::uint8_t lt,
                                           std::uint8_t rt) noexcept {
    const bool playActive = playSurfaceActive_.load(std::memory_order_acquire);
    const bool overlayOpen = playOverlayOpen_.load(std::memory_order_acquire) ||
                             playChromeInteractive_.load(std::memory_order_acquire);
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
                postEvent(NavEventKind::OverlayChord);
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
            postEvent(NavEventKind::OverlayChord);
            prevButtons_ = buttons;
            prevExtButtons_ = extButtons;
            return true;
        }

        // Chord C: Hold Select + Start for 600 ms -> Command Overlay
        constexpr auto kSelectStart = static_cast<std::uint16_t>(static_cast<unsigned>(kBtnBack) |
                                                                 static_cast<unsigned>(kBtnStart));
        if ((buttons & kSelectStart) == kSelectStart) {
            if (selectStartHoldSinceMs_ == 0) {
                selectStartHoldSinceMs_ = nowMs;
                selectStartFired_ = false;
            } else if (!selectStartFired_ &&
                       (nowMs - selectStartHoldSinceMs_) >= kSelectStartHoldMs) {
                selectStartFired_ = true;
                postEvent(NavEventKind::OverlayChord);
                prevButtons_ = buttons;
                prevExtButtons_ = extButtons;
                return true;
            }
        } else {
            selectStartHoldSinceMs_ = 0;
            selectStartFired_ = false;
        }

        // Chord D: Select + Y -> Send Guide button
        constexpr auto kGuideChord = static_cast<std::uint16_t>(static_cast<unsigned>(kBtnBack) |
                                                                static_cast<unsigned>(kBtnY));
        if ((buttons & kGuideChord) == kGuideChord) {
            if (!guideChordFired_) {
                guideChordFired_ = true;
                postEvent(NavEventKind::GuideChord);
            }
            prevButtons_ = buttons;
            prevExtButtons_ = extButtons;
            return true;
        }
        guideChordFired_ = false;

        // Chord E: Hold Start strictly alone for 800 ms -> Game <-> Desktop toggle
        // (excludes Select, LB/RB, and face buttons so simultaneous game inputs
        // never accidentally toggle Desktop Mode).
        constexpr auto kChordEExclusions = static_cast<std::uint16_t>(
            static_cast<unsigned>(kBtnBack) | static_cast<unsigned>(kBtnLB) |
            static_cast<unsigned>(kBtnRB) | static_cast<unsigned>(kBtnA) |
            static_cast<unsigned>(kBtnB) | static_cast<unsigned>(kBtnX) |
            static_cast<unsigned>(kBtnY));
        const bool startOnly = (buttons & kBtnStart) != 0U && (buttons & kChordEExclusions) == 0U;
        if (startOnly && !overlayOpen) {
            if (startHoldSinceMs_ == 0) {
                startHoldSinceMs_ = nowMs;
                startHoldFired_ = false;
            } else if (!startHoldFired_ && (nowMs - startHoldSinceMs_) >= kStartModeToggleMs) {
                startHoldFired_ = true;
                postEvent(NavEventKind::ModeToggleChord);
                prevButtons_ = buttons;
                prevExtButtons_ = extButtons;
                return true;
            }
        } else {
            startHoldSinceMs_ = 0;
            startHoldFired_ = false;
        }

        // Unobstructed Desktop Mode: drive Controller Virtual Mouse lock-free!
        if (!overlayOpen && desktopMode) {
            if (!prevDesktopMode_) {
                virtualMouse_.reset();
                lastVmTickMs_ = nowMs;
                prevDesktopMode_ = true;
            }
            const std::int64_t dtMs =
                (lastVmTickMs_ > 0 && nowMs > lastVmTickMs_) ? (nowMs - lastVmTickMs_) : 8;
            lastVmTickMs_ = nowMs;
            const float dtSec = static_cast<float>(dtMs) * 0.001F;
            dish::input::VirtualMouseConfig vmCfg{};
            vmCfg.swapSticks = vmSwapSticks_.load(std::memory_order_acquire);
            const dish::input::VirtualMouseOutput vm =
                virtualMouse_.step(lx, ly, rx, ry, lt, rt, buttons, dtSec, vmCfg);
            if (vm.oskRequested) { postEvent(NavEventKind::OskRequested); }
            if (vm.anyActivity) {
                if (vm.dx != 0) { vmDx_.fetch_add(vm.dx, std::memory_order_relaxed); }
                if (vm.dy != 0) { vmDy_.fetch_add(vm.dy, std::memory_order_relaxed); }
                if (vm.wheelV != 0) { vmWheelV_.fetch_add(vm.wheelV, std::memory_order_relaxed); }
                if (vm.wheelH != 0) { vmWheelH_.fetch_add(vm.wheelH, std::memory_order_relaxed); }
                vmButtons_.store(vm.buttons, std::memory_order_release);
                vmDirty_.store(true, std::memory_order_release);
                signalWake();
            }
            prevButtons_ = buttons;
            prevExtButtons_ = extButtons;
            return true;
        }
        prevDesktopMode_ = false;

        // Unobstructed Game Mode: 100% pass-through (zero UI interference!).
        if (!overlayOpen) {
            prevButtons_ = buttons;
            prevExtButtons_ = extButtons;
            return false;
        }
    } else {
        prevDesktopMode_ = false;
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
        postEvent(dir == 1   ? NavEventKind::DirUp
                  : dir == 2 ? NavEventKind::DirDown
                  : dir == 3 ? NavEventKind::DirLeft
                             : NavEventKind::DirRight);
    }
    prevDir_ = dir;

    const auto rising = [this, buttons](std::uint16_t bit) noexcept {
        return (buttons & bit) != 0U && (prevButtons_ & bit) == 0U;
    };

    if (rising(kBtnA)) { postEvent(NavEventKind::Confirm); }
    if (rising(kBtnB)) { postEvent(NavEventKind::Back); }
    if (rising(kBtnX)) { postEvent(NavEventKind::Secondary); }
    if (rising(kBtnY)) { postEvent(NavEventKind::Tertiary); }
    if (rising(kBtnLB)) { postEvent(NavEventKind::PrevTab); }
    if (rising(kBtnRB)) { postEvent(NavEventKind::NextTab); }

    prevButtons_ = buttons;
    prevExtButtons_ = extButtons;
    return true;
}

} // namespace dish::source::nav
