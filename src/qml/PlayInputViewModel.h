// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Remote desktop/game input & pointer-lock leaf exposed at `App.play.input`.
// Holds LinuxPointerLock and forwards keyboard/pointer/clipboard events into
// composer::InputOwnershipCoordinator without pulling AppModel into QML.

#pragma once

#include "composer/InputOwnershipCoordinator.h"
#include "source/input/LinuxPointerLock.h"

#include <QObject>
#include <QString>

#include <functional>
#include <optional>

namespace dish::qml {

class PlayInputViewModel : public QObject {
    Q_OBJECT

    Q_PROPERTY(bool pointerLocked READ pointerLocked NOTIFY pointerLockedChanged)
    Q_PROPERTY(QString playInputMode READ playInputMode NOTIFY playInputModeChanged)

  public:
    explicit PlayInputViewModel(composer::InputOwnershipCoordinator* input = nullptr,
                                std::function<void()> onOwnershipChanged = {},
                                QObject* parent = nullptr);
    ~PlayInputViewModel() override = default;

    PlayInputViewModel(const PlayInputViewModel&) = delete;
    PlayInputViewModel& operator=(const PlayInputViewModel&) = delete;

    bool pointerLocked() const noexcept {
        return pointerLockedOverride_.value_or(pointerLock_.isLocked());
    }
    QString playInputMode() const;

    void setPointerLockedForTest(bool locked);
    void setInputModeForTest(const QString& mode);
    void setPlayInputMode(const QString& mode);
    void clearTestOverrides();
    void releaseIfLocked();

    Q_INVOKABLE bool togglePlayPointerLock(QObject* windowObj);
    Q_INVOKABLE void releasePlayPointerLock();
    Q_INVOKABLE void togglePlayInputMode();
    Q_INVOKABLE void sendPlayKeyEvent(int qtKey, int qtModifiers, bool pressed,
                                      bool autoRepeat = false, int nativeScanCode = 0);
    Q_INVOKABLE void sendPlayTextCommit(const QString& text);
    Q_INVOKABLE void sendPlayClipboard();
    Q_INVOKABLE void sendPlayPointerAbs(double normX, double normY, int buttons, int wheelV = 0,
                                        int wheelH = 0);
    Q_INVOKABLE void sendPlayPointerRel(int dx, int dy, int buttons, int wheelV = 0,
                                        int wheelH = 0);
    Q_INVOKABLE void sendPlayMouseButton(int buttonMask, bool pressed, int moonlightBtn = 0);
    Q_INVOKABLE void sendPlaySpecialKey(const QString& chordId);
    Q_INVOKABLE void sendPlayGuideButton(const QString& connectionId = QString());
    Q_INVOKABLE void releaseAllPlayKeys();

  Q_SIGNALS:
    void pointerLockedChanged();
    void playInputModeChanged();

  private:
    composer::InputOwnershipCoordinator* input_ = nullptr;
    std::function<void()> onOwnershipChanged_;
    source::LinuxPointerLock pointerLock_;
    std::optional<bool> pointerLockedOverride_;
    std::optional<QString> inputModeOverride_;
};

} // namespace dish::qml
