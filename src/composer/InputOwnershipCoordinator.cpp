// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "composer/InputOwnershipCoordinator.h"

#include "Input/GamepadInputProcessor.h"
#include "Network/SatelliteClient.h"
#include "Network/WifiConnection.h"
#include "Network/WifiConnectionManager.h"
#include "core/input/DesktopInputMap.h"
#include "core/model/Protocol.h"
#include "source/input/GamepadNavBridge.h"
#include "source/moonlight/MoonlightManager.h"
#include "source/moonlight/MoonlightSession.h"

#include <QByteArray>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>

namespace dish::composer {

namespace {

std::int64_t steadyNowMs() noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

} // namespace

InputOwnershipCoordinator::InputOwnershipCoordinator(
    net::WifiConnectionManager* wifi, source::moon::MoonlightManager* moonlight,
    source::screen::VideoFrameExchange* frameExchange, input::GamepadInputProcessor* processor,
    source::nav::GamepadNavBridge* gamepadNav, QObject* parent,
    const arch::Observable<ActivePlayTarget>* targetObs)
    : QObject(parent), wifi_(wifi), moonlight_(moonlight), frameExchange_(frameExchange),
      processor_(processor), gamepadNav_(gamepadNav), targetObs_(targetObs) {}

InputOwnershipCoordinator::ActiveTarget InputOwnershipCoordinator::currentTarget() const {
    if (targetObs_ != nullptr) { return targetObs_->value(); }
    return resolveTarget_ ? resolveTarget_() : ActiveTarget{};
}

reducer::GamepadOwnershipDecision
InputOwnershipCoordinator::applyOwnership(const reducer::GamepadOwnershipInputs& inputs) {
    const reducer::GamepadOwnershipDecision dec = reducer::resolveGamepadOwnership(inputs);
    if (processor_ != nullptr) { processor_->setRemoteGamepadPaused(dec.pauseRemoteGamepad); }
    if (gamepadNav_ != nullptr) {
        gamepadNav_->setUiNavigationActive(dec.enableGamepadUiNav);
        gamepadNav_->setPlaySurfaceActive(inputs.playSurfaceOpen);
        gamepadNav_->setPlayOverlayOpen(inputs.playChromeInteractive);
        gamepadNav_->setPlayChromeInteractive(inputs.playChromeInteractive);
        gamepadNav_->setDesktopInputMode(dec.enableVirtualMouse);
    }
    if (dec != lastDecision_) {
        lastDecision_ = dec;
        Q_EMIT ownershipChanged(dec);
    }
    return dec;
}

void InputOwnershipCoordinator::setPlayInputMode(const QString& mode, bool userOverride) {
    const QString norm =
        (mode == QLatin1String("desktop")) ? QStringLiteral("desktop") : QStringLiteral("game");
    playInputMode_ = norm;
    playInputModeUserOverride_ = userOverride;
    const ActiveTarget tgt = currentTarget();
    if (tgt.isSatellite && wifi_ != nullptr && !tgt.satelliteConnId.isEmpty()) {
        if (auto* conn = wifi_->get(tgt.satelliteConnId);
            conn != nullptr && conn->client() != nullptr) {
            const std::uint8_t modeByte = (norm == QLatin1String("desktop"))
                                              ? proto::kSessionModeDesktop
                                              : proto::kSessionModeGame;
            conn->client()->sendSessionMode(modeByte, userOverride
                                                          ? proto::kSessionModeReasonUserOverride
                                                          : proto::kSessionModeReasonAutoApp);
        }
    }
    Q_EMIT inputModeChanged();
}

void InputOwnershipCoordinator::togglePlayInputMode() {
    setPlayInputMode(playInputMode_ == QLatin1String("game") ? QStringLiteral("desktop")
                                                             : QStringLiteral("game"),
                     true);
}

void InputOwnershipCoordinator::syncAutoModeFromApp(bool isDesktopApp) {
    if (playInputModeUserOverride_) { return; }
    const QString next = isDesktopApp ? QStringLiteral("desktop") : QStringLiteral("game");
    if (playInputMode_ != next) {
        playInputMode_ = next;
        Q_EMIT inputModeChanged();
    }
}

void InputOwnershipCoordinator::resetSessionInputState() {
    heldMoonlightKeys_.clear();
    playPointerButtons_ = 0U;
    playInputModeUserOverride_ = false;
}

void InputOwnershipCoordinator::sendPlayKeyEvent(int qtKey, std::uint32_t qtModifiers, bool pressed,
                                                 bool autoRepeat, std::uint32_t nativeScanCode) {
    const dish::input::MappedDesktopKey mapped =
        dish::input::mapQtKeyToDesktopKey(qtKey, nativeScanCode);
    const std::uint8_t hidMods = dish::input::qtModifiersToHid(qtModifiers);
    const auto nowUs = static_cast<std::uint32_t>(steadyNowMs() * 1000LL);
    const ActiveTarget tgt = currentTarget();

    if (tgt.isMoonlight && moonlight_ != nullptr && !tgt.moonlightHostUuid.isEmpty()) {
        if (auto* s = moonlight_->session(tgt.moonlightHostUuid);
            s != nullptr && mapped.winVk != 0U) {
            if (pressed) {
                heldMoonlightKeys_.insert(mapped.winVk);
            } else {
                heldMoonlightKeys_.remove(mapped.winVk);
            }
            s->sendKeyboard(pressed, mapped.winVk, dish::input::hidModifiersToMoonlight(hidMods));
        }
        return;
    }
    if (tgt.isSatellite && wifi_ != nullptr && !tgt.satelliteConnId.isEmpty() &&
        mapped.hidUsage != 0U) {
        if (auto* conn = wifi_->get(tgt.satelliteConnId);
            conn != nullptr && conn->client() != nullptr) {
            std::uint8_t flags = pressed ? proto::kKeyFlagDown : 0U;
            if (autoRepeat) { flags |= proto::kKeyFlagAutoRepeat; }
            conn->client()->sendKeyboard(mapped.hidUsage, flags, hidMods, ++playInputSeq_, nowUs);
        }
    }
}

void InputOwnershipCoordinator::sendPlayClipboard(const QString& text) {
    if (text.isEmpty()) { return; }
    const ActiveTarget tgt = currentTarget();
    if (tgt.isMoonlight && moonlight_ != nullptr) {
        sendPlayTextCommit(text);
        return;
    }
    if (!tgt.isSatellite || wifi_ == nullptr || tgt.satelliteConnId.isEmpty()) { return; }
    auto* conn = wifi_->get(tgt.satelliteConnId);
    if (conn == nullptr || conn->client() == nullptr) { return; }
    const QByteArray utf8 = text.toUtf8();
    constexpr qsizetype kChunkBytes = 1024;
    const auto totalChunks = static_cast<std::uint16_t>(
        std::min<qsizetype>((utf8.size() + kChunkBytes - 1) / kChunkBytes, 64));
    const std::uint32_t transferId = ++clipboardTransferId_;
    for (std::uint16_t i = 0U; i < totalChunks; ++i) {
        const qsizetype off = static_cast<qsizetype>(i) * kChunkBytes;
        const qsizetype len = std::min(kChunkBytes, utf8.size() - off);
        const std::uint8_t flags = (i + 1U == totalChunks) ? 0x01U : 0x00U;
        conn->client()->sendClipboardChunk(
            transferId, i, totalChunks, flags,
            reinterpret_cast<const std::uint8_t*>(utf8.constData() + off),
            static_cast<std::size_t>(len));
    }
}

void InputOwnershipCoordinator::sendPlayTextCommit(const QString& text) {
    if (text.isEmpty()) { return; }
    const ActiveTarget tgt = currentTarget();
    if (tgt.isMoonlight && moonlight_ != nullptr && !tgt.moonlightHostUuid.isEmpty()) {
        if (auto* s = moonlight_->session(tgt.moonlightHostUuid)) { s->sendUtf8Text(text); }
        return;
    }
    if (tgt.isSatellite && wifi_ != nullptr && !tgt.satelliteConnId.isEmpty()) {
        if (auto* conn = wifi_->get(tgt.satelliteConnId);
            conn != nullptr && conn->client() != nullptr) {
            const QByteArray utf8 = text.toUtf8();
            conn->client()->sendText(++playInputSeq_, utf8.constData(),
                                     static_cast<std::size_t>(utf8.size()));
        }
    }
}

void InputOwnershipCoordinator::sendPlayPointerAbs(double normX, double normY, std::uint8_t buttons,
                                                   int wheelV, int wheelH) {
    const double cx = std::clamp(normX, 0.0, 1.0);
    const double cy = std::clamp(normY, 0.0, 1.0);
    playPointerButtons_ = buttons;
    const ActiveTarget tgt = currentTarget();
    if (tgt.isMoonlight && moonlight_ != nullptr && !tgt.moonlightHostUuid.isEmpty()) {
        if (auto* s = moonlight_->session(tgt.moonlightHostUuid)) {
            const source::screen::PictureStats pic = frameExchange_ != nullptr
                                                         ? frameExchange_->stats()
                                                         : source::screen::PictureStats{};
            const std::int16_t rw = pic.width > 0U ? static_cast<std::int16_t>(pic.width) : 1920;
            const std::int16_t rh = pic.height > 0U ? static_cast<std::int16_t>(pic.height) : 1080;
            s->sendMouseMoveAbs(static_cast<std::int16_t>(std::lround(cx * rw)),
                                static_cast<std::int16_t>(std::lround(cy * rh)), rw, rh);
            if (wheelV != 0) {
                s->sendMouseScroll(static_cast<std::int16_t>(std::clamp(wheelV, -32767, 32767)));
            }
            if (wheelH != 0) {
                s->sendMouseHScroll(static_cast<std::int16_t>(std::clamp(wheelH, -32767, 32767)));
            }
        }
        return;
    }
    if (tgt.isSatellite && wifi_ != nullptr && !tgt.satelliteConnId.isEmpty()) {
        if (auto* conn = wifi_->get(tgt.satelliteConnId);
            conn != nullptr && conn->client() != nullptr) {
            std::uint8_t flags = proto::kPointerAbsFlagMove | proto::kPointerAbsFlagButtons;
            if (wheelV != 0 || wheelH != 0) { flags |= proto::kPointerAbsFlagScroll; }
            conn->client()->sendPointerAbs(
                static_cast<std::uint16_t>(std::lround(cx * 65535.0)),
                static_cast<std::uint16_t>(std::lround(cy * 65535.0)), buttons, flags,
                static_cast<std::int16_t>(std::clamp(wheelV, -32767, 32767)),
                static_cast<std::int16_t>(std::clamp(wheelH, -32767, 32767)), ++playInputSeq_,
                static_cast<std::uint32_t>(steadyNowMs() * 1000LL));
        }
    }
}

void InputOwnershipCoordinator::sendPlayPointerRel(int dx, int dy, std::uint8_t buttons, int wheelV,
                                                   int wheelH, bool includeButtons) {
    if (includeButtons) { playPointerButtons_ = buttons; }
    const ActiveTarget tgt = currentTarget();
    if (tgt.isMoonlight && moonlight_ != nullptr && !tgt.moonlightHostUuid.isEmpty()) {
        if (auto* s = moonlight_->session(tgt.moonlightHostUuid)) {
            if (dx != 0 || dy != 0) {
                s->sendMouseMoveRel(static_cast<std::int16_t>(std::clamp(dx, -32767, 32767)),
                                    static_cast<std::int16_t>(std::clamp(dy, -32767, 32767)));
            }
            if (wheelV != 0) {
                s->sendMouseScroll(static_cast<std::int16_t>(std::clamp(wheelV, -32767, 32767)));
            }
            if (wheelH != 0) {
                s->sendMouseHScroll(static_cast<std::int16_t>(std::clamp(wheelH, -32767, 32767)));
            }
        }
        return;
    }
    if (tgt.isSatellite && wifi_ != nullptr && !tgt.satelliteConnId.isEmpty()) {
        if (auto* conn = wifi_->get(tgt.satelliteConnId);
            conn != nullptr && conn->client() != nullptr) {
            const auto flags = static_cast<std::uint8_t>(
                (playInputMode_ == QLatin1String("game") ? proto::kPointerRelFlagRawGameDelta
                                                         : 0U) |
                (includeButtons ? proto::kPointerRelFlagButtons : 0U));
            const std::uint8_t wireButtons = includeButtons ? buttons : playPointerButtons_;
            conn->client()->sendPointerRel(
                static_cast<std::int16_t>(std::clamp(dx, -32767, 32767)),
                static_cast<std::int16_t>(std::clamp(dy, -32767, 32767)), wireButtons, flags,
                static_cast<std::int16_t>(std::clamp(wheelV, -32767, 32767)),
                static_cast<std::int16_t>(std::clamp(wheelH, -32767, 32767)),
                static_cast<std::uint32_t>(steadyNowMs() * 1000LL));
        }
    }
}

void InputOwnershipCoordinator::sendPlayMouseButton(std::uint8_t buttonMask, bool pressed,
                                                    int moonlightBtn) {
    playPointerButtons_ = buttonMask;
    const ActiveTarget tgt = currentTarget();
    if (tgt.isMoonlight && moonlight_ != nullptr && !tgt.moonlightHostUuid.isEmpty() &&
        moonlightBtn > 0) {
        if (auto* s = moonlight_->session(tgt.moonlightHostUuid)) {
            s->sendMouseButton(pressed, static_cast<std::uint8_t>(moonlightBtn));
        }
        return;
    }
    sendPlayPointerRel(0, 0, buttonMask, 0, 0, true);
}

void InputOwnershipCoordinator::sendPlaySpecialKey(const QString& chordId) {
    const auto* chord = dish::input::findSpecialKeyChord(chordId.toStdString());
    if (chord == nullptr) { return; }
    const auto nowUs = static_cast<std::uint32_t>(steadyNowMs() * 1000LL);
    const ActiveTarget tgt = currentTarget();
    if (tgt.isMoonlight && moonlight_ != nullptr && !tgt.moonlightHostUuid.isEmpty()) {
        if (auto* s = moonlight_->session(tgt.moonlightHostUuid)) {
            const std::uint8_t mMods = dish::input::hidModifiersToMoonlight(chord->hidModifiers);
            s->sendKeyboard(true, chord->winVk, mMods);
            s->sendKeyboard(false, chord->winVk, 0U);
        }
        return;
    }
    if (tgt.isSatellite && wifi_ != nullptr && !tgt.satelliteConnId.isEmpty()) {
        if (auto* conn = wifi_->get(tgt.satelliteConnId);
            conn != nullptr && conn->client() != nullptr) {
            conn->client()->sendKeyboard(chord->hidUsage, proto::kKeyFlagDown, chord->hidModifiers,
                                         ++playInputSeq_, nowUs);
            conn->client()->sendKeyboard(chord->hidUsage, 0U, 0U, ++playInputSeq_, nowUs + 4000U);
        }
    }
}

void InputOwnershipCoordinator::sendPlayGuideButton(const QString& explicitConnectionId) {
    const ActiveTarget tgt = currentTarget();
    if (explicitConnectionId.isEmpty() && tgt.isMoonlight && moonlight_ != nullptr &&
        !tgt.moonlightHostUuid.isEmpty()) {
        if (auto* s = moonlight_->session(tgt.moonlightHostUuid)) {
            s->sendControllerState(0, 0x0400U, 0, 0, 0, 0, 0, 0);
            s->sendControllerState(0, 0x0000U, 0, 0, 0, 0, 0, 0);
        }
        return;
    }
    const QString targetConnId =
        !explicitConnectionId.isEmpty() ? explicitConnectionId : tgt.satelliteConnId;
    if (!targetConnId.isEmpty() && wifi_ != nullptr) {
        if (auto* conn = wifi_->get(targetConnId); conn != nullptr && conn->client() != nullptr) {
            conn->client()->sendReport(0, 0x0400U, 0, 0, 0, 0, 0, 0, 0);
            conn->client()->sendReport(0, 0x0000U, 0, 0, 0, 0, 0, 0, 0);
        }
    }
}

void InputOwnershipCoordinator::releaseAllPlayKeys() {
    const ActiveTarget tgt = currentTarget();
    if (tgt.isMoonlight && moonlight_ != nullptr && !tgt.moonlightHostUuid.isEmpty()) {
        if (auto* s = moonlight_->session(tgt.moonlightHostUuid); s != nullptr) {
            for (const std::uint16_t vk : heldMoonlightKeys_) { s->sendKeyboard(false, vk, 0U); }
        }
        heldMoonlightKeys_.clear();
        return;
    }
    if (tgt.isSatellite && wifi_ != nullptr && !tgt.satelliteConnId.isEmpty()) {
        if (auto* conn = wifi_->get(tgt.satelliteConnId);
            conn != nullptr && conn->client() != nullptr) {
            conn->client()->sendKeyboard(0U, proto::kKeyFlagReleaseAll, 0U, ++playInputSeq_,
                                         static_cast<std::uint32_t>(steadyNowMs() * 1000LL));
        }
    }
}

} // namespace dish::composer
