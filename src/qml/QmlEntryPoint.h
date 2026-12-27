// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Registers the QML singletons, loads Main.qml and runs. Kept out of main.cpp
// so the QML headers stay clear of its core init (crash handler, libsodium).

#pragma once

#include "core/reducer/DeepLink.h"

#include <optional>

namespace dish {
class AppModel;
}

namespace dish::source {
class SingleInstance;
}

namespace dish::qml {

struct QmlLaunchOptions {
    bool startInBackground = false;
    bool handheldMode = false;
    std::optional<reducer::DeepLink> initialDeepLink;
    source::SingleInstance* singleInstance = nullptr;
};

// Returns the exec() code. `model` must already be started, and must outlive
// the engine: the AppViewModel wrapping it is the `App` singleton.
int runQmlApp(dish::AppModel& model, const QmlLaunchOptions& options = {});

} // namespace dish::qml
