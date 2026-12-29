// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Stateless QVariant projections for controller slots, direct-mode offers,
// carried pads, and raw-joystick remap rows.

#pragma once

#include "Input/JoystickMapping.h"
#include "Models/Models.h"
#include "app/SlotRouter.h"
#include "core/input/HidTransport.h"

#include <QList>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <optional>

namespace dish::qml {

struct SlotHardwareRoutes {
    SlotRouter::SlotHardware hw;
    bool hasMicRoute = false;
    bool hasSpeakerRoute = false;
    bool hasHapticRoute = false;
};

QString defaultPadSlotIdFor(const QList<models::ControllerSlot>& slotList, bool preferBuiltIn);

QString defaultUnboundPadSlotIdFor(const QList<models::ControllerSlot>& slotList,
                                   bool preferBuiltIn);

QVariantMap projectSlotDetail(const models::ControllerSlot* slot, const SlotHardwareRoutes& routes);

QVariantMap projectDirectOffer(const QList<models::ControllerSlot>& slotList);

QVariantList projectCarriedPads(const QList<models::ControllerSlot>& slotList,
                                const QString& connectionId);

QVariantMap projectSlotRemap(const input::JoystickRemap& remap);

std::optional<input::RemapTarget> parseRemapTarget(const QString& target);

} // namespace dish::qml
