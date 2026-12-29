// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Single authority for gamepad ownership & D-99 desktop keyboard/mouse/clipboard
// input forwarding across Satellite and Moonlight sessions:
//   - Drives GamepadOwnershipReducer::resolveGamepadOwnership()
//   - Coordinates GamepadNavBridge (Gamescope UI nav / Virtual Mouse / Play chords)
//     and GamepadInputProcessor::setRemoteGamepadPaused() (+ SlotRouter::zeroAll())
//   - Translates keyboard, UTF-8 text, chunked clipboard, abs/rel pointer, mouse
//     buttons, special key chords, and Guide pulses to Satellite/Moonlight.
// Strictly pure composer layer: ZERO tr(), ZERO QVariantMap, ZERO QML imports.

#pragma once

#include "architecture/Observable.h"
#include "composer/MultiStreamTypes.h"
#include "core/reducer/GamepadOwnershipReducer.h"
#include "source/screen/VideoFrameSurface.h"

#include <QObject>
#include <QSet>
#include <QString>

#include <cstdint>
#include <functional>

namespace dish::input {
class GamepadInputProcessor;
} // namespace dish::input

namespace dish::net {
class WifiConnectionManager;
} // namespace dish::net

namespace dish::source::moon {
class MoonlightManager;
} // namespace dish::source::moon

namespace dish::source::nav {
class GamepadNavBridge;
} // namespace dish::source::nav

namespace dish::composer {

class InputOwnershipCoordinator : public QObject {
    Q_OBJECT

  public:
    using ActiveTarget = ActivePlayTarget;

    InputOwnershipCoordinator(net::WifiConnectionManager* wifi,
                              source::moon::MoonlightManager* moonlight,
                              source::screen::VideoFrameExchange* frameExchange,
                              input::GamepadInputProcessor* processor = nullptr,
                              source::nav::GamepadNavBridge* gamepadNav = nullptr,
                              QObject* parent = nullptr,
                              const arch::Observable<ActivePlayTarget>* targetObs = nullptr);
    ~InputOwnershipCoordinator() override = default;

    InputOwnershipCoordinator(const InputOwnershipCoordinator&) = delete;
    InputOwnershipCoordinator& operator=(const InputOwnershipCoordinator&) = delete;

    void setTargetObservable(const arch::Observable<ActivePlayTarget>* targetObs) noexcept {
        targetObs_ = targetObs;
    }
    void setTargetResolver(std::function<ActiveTarget()> resolver) {
        resolveTarget_ = std::move(resolver);
    }

    // Applies GamepadOwnershipReducer onto GamepadNavBridge + GamepadInputProcessor.
    reducer::GamepadOwnershipDecision applyOwnership(const reducer::GamepadOwnershipInputs& inputs);
    reducer::GamepadOwnershipDecision lastDecision() const noexcept { return lastDecision_; }

    // D-99 Game Mode vs. Desktop Mode.
    QString playInputMode() const { return playInputMode_; }
    bool isDesktopInputMode() const noexcept { return playInputMode_ == QLatin1String("desktop"); }
    bool userOverrodeInputMode() const noexcept { return playInputModeUserOverride_; }
    void setPlayInputMode(const QString& mode, bool userOverride = true);
    void togglePlayInputMode();
    void syncAutoModeFromApp(bool isDesktopApp);
    void resetSessionInputState();

    // D-99 Desktop keyboard, UTF-8 text, clipboard, pointer, mouse & chords.
    void sendPlayKeyEvent(int qtKey, std::uint32_t qtModifiers, bool pressed,
                          bool autoRepeat = false, std::uint32_t nativeScanCode = 0U);
    void sendPlayTextCommit(const QString& text);
    void sendPlayClipboard(const QString& text);
    void sendPlayPointerAbs(double normX, double normY, std::uint8_t buttons, int wheelV = 0,
                            int wheelH = 0);
    void sendPlayPointerRel(int dx, int dy, std::uint8_t buttons, int wheelV = 0, int wheelH = 0,
                            bool includeButtons = true);
    void sendPlayMouseButton(std::uint8_t buttonMask, bool pressed, int moonlightBtn = 0);
    void sendPlaySpecialKey(const QString& chordId);
    void sendPlayGuideButton(const QString& explicitConnectionId = QString());
    void releaseAllPlayKeys();

  Q_SIGNALS:
    void inputModeChanged();
    void ownershipChanged(dish::reducer::GamepadOwnershipDecision decision);

  private:
    ActiveTarget currentTarget() const;

    net::WifiConnectionManager* wifi_ = nullptr;
    source::moon::MoonlightManager* moonlight_ = nullptr;
    source::screen::VideoFrameExchange* frameExchange_ = nullptr;
    input::GamepadInputProcessor* processor_ = nullptr;
    source::nav::GamepadNavBridge* gamepadNav_ = nullptr;
    const arch::Observable<ActivePlayTarget>* targetObs_ = nullptr;
    std::function<ActiveTarget()> resolveTarget_;

    reducer::GamepadOwnershipDecision lastDecision_{};
    QString playInputMode_ = QStringLiteral("game");
    bool playInputModeUserOverride_ = false;
    std::uint16_t playInputSeq_ = 0U;
    std::uint8_t playPointerButtons_ = 0U;
    QSet<std::uint16_t> heldMoonlightKeys_;
    std::uint32_t clipboardTransferId_ = 0U;
};

} // namespace dish::composer
