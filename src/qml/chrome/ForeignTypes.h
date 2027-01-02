// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Explicit QML_FOREIGN type identities for all view-model facades and role
// models in dish_app_qml (ERR-R4-08: spelled out explicitly without wrapper
// macros so Qt6 moc and qmltyperegistrar emit complete qmltypes metadata).

#pragma once

#include "qml/AppLibraryModel.h"
#include "qml/AppLibraryViewModel.h"
#include "qml/AppViewModel.h"
#include "qml/ApplyBindingViewModel.h"
#include "qml/BindingSetupViewModel.h"
#include "qml/ConnectionListModel.h"
#include "qml/ConnectionsViewModel.h"
#include "qml/ControllersViewModel.h"
#include "qml/DiagnosticsViewModel.h"
#include "qml/PlayInputViewModel.h"
#include "qml/PlayOverlayController.h"
#include "qml/PlayTelemetryModel.h"
#include "qml/PlayViewModel.h"
#include "qml/SettingsViewModel.h"
#include "qml/SlotListModel.h"
#include "qml/StreamSettingsViewModel.h"
#include "qml/UpdateViewModel.h"

#include <QPointer>
#include <QtQml/qqmlregistration.h>

class QJSEngine;
class QQmlEngine;

namespace dish::chrome {

struct AppViewModelForeign {
    Q_GADGET
    QML_FOREIGN(dish::qml::AppViewModel)
    QML_NAMED_ELEMENT(App)
    QML_SINGLETON

  public:
    static void setInstance(dish::qml::AppViewModel* instance) { s_instance = instance; }
    static dish::qml::AppViewModel* create(QQmlEngine*, QJSEngine*) { return s_instance; }

  private:
    inline static QPointer<dish::qml::AppViewModel> s_instance;
};

struct SlotListModelForeign {
    Q_GADGET
    QML_FOREIGN(dish::qml::SlotListModel)
    QML_NAMED_ELEMENT(SlotListModel)
    QML_UNCREATABLE("SlotListModel is owned by ControllersViewModel")
};

struct ConnectionListModelForeign {
    Q_GADGET
    QML_FOREIGN(dish::qml::ConnectionListModel)
    QML_NAMED_ELEMENT(ConnectionListModel)
    QML_UNCREATABLE("ConnectionListModel is owned by ConnectionsViewModel")
};

struct AppLibraryModelForeign {
    Q_GADGET
    QML_FOREIGN(dish::qml::AppLibraryModel)
    QML_NAMED_ELEMENT(AppLibraryModel)
    QML_UNCREATABLE("AppLibraryModel is owned by AppLibraryViewModel")
};

struct ConnectionsViewModelForeign {
    Q_GADGET
    QML_FOREIGN(dish::qml::ConnectionsViewModel)
    QML_NAMED_ELEMENT(ConnectionsViewModel)
    QML_UNCREATABLE("ConnectionsViewModel is owned by AppViewModel")
};

struct ControllersViewModelForeign {
    Q_GADGET
    QML_FOREIGN(dish::qml::ControllersViewModel)
    QML_NAMED_ELEMENT(ControllersViewModel)
    QML_UNCREATABLE("ControllersViewModel is owned by AppViewModel")
};

struct BindingSetupViewModelForeign {
    Q_GADGET
    QML_FOREIGN(dish::qml::BindingSetupViewModel)
    QML_NAMED_ELEMENT(BindingSetupViewModel)
    QML_UNCREATABLE("BindingSetupViewModel is owned by AppViewModel")
};

struct ApplyBindingViewModelForeign {
    Q_GADGET
    QML_FOREIGN(dish::qml::ApplyBindingViewModel)
    QML_NAMED_ELEMENT(ApplyBindingViewModel)
    QML_UNCREATABLE("ApplyBindingViewModel is owned by AppViewModel")
};

struct SettingsViewModelForeign {
    Q_GADGET
    QML_FOREIGN(dish::qml::SettingsViewModel)
    QML_NAMED_ELEMENT(SettingsViewModel)
    QML_UNCREATABLE("SettingsViewModel is owned by AppViewModel")
};

struct StreamSettingsViewModelForeign {
    Q_GADGET
    QML_FOREIGN(dish::qml::StreamSettingsViewModel)
    QML_NAMED_ELEMENT(StreamSettingsViewModel)
    QML_UNCREATABLE("StreamSettingsViewModel is owned by AppViewModel")
};

struct AppLibraryViewModelForeign {
    Q_GADGET
    QML_FOREIGN(dish::qml::AppLibraryViewModel)
    QML_NAMED_ELEMENT(AppLibraryViewModel)
    QML_UNCREATABLE("AppLibraryViewModel is owned by AppViewModel")
};

struct PlayViewModelForeign {
    Q_GADGET
    QML_FOREIGN(dish::qml::PlayViewModel)
    QML_NAMED_ELEMENT(PlayViewModel)
    QML_UNCREATABLE("PlayViewModel is owned by AppViewModel")
};

struct PlayTelemetryModelForeign {
    Q_GADGET
    QML_FOREIGN(dish::qml::PlayTelemetryModel)
    QML_NAMED_ELEMENT(PlayTelemetryModel)
    QML_UNCREATABLE("PlayTelemetryModel is owned by PlayViewModel")
};

struct PlayOverlayControllerForeign {
    Q_GADGET
    QML_FOREIGN(dish::qml::PlayOverlayController)
    QML_NAMED_ELEMENT(PlayOverlayController)
    QML_UNCREATABLE("PlayOverlayController is owned by PlayViewModel")
};

struct PlayInputViewModelForeign {
    Q_GADGET
    QML_FOREIGN(dish::qml::PlayInputViewModel)
    QML_NAMED_ELEMENT(PlayInputViewModel)
    QML_UNCREATABLE("PlayInputViewModel is owned by PlayViewModel")
};

struct DiagnosticsViewModelForeign {
    Q_GADGET
    QML_FOREIGN(dish::qml::DiagnosticsViewModel)
    QML_NAMED_ELEMENT(DiagnosticsViewModel)
    QML_UNCREATABLE("DiagnosticsViewModel is owned by AppViewModel")
};

struct UpdateViewModelForeign {
    Q_GADGET
    QML_FOREIGN(dish::qml::UpdateViewModel)
    QML_NAMED_ELEMENT(UpdateViewModel)
    QML_UNCREATABLE("UpdateViewModel is owned by AppViewModel")
};

} // namespace dish::chrome
