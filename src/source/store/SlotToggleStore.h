// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Reactive StateSources over durable per-slot boolean switches, hydrated from
// SlotToggleRepository and read zero-copy in place via state().read(...).
// Concrete subclasses keep forward declarations in SlotRouter.h,
// AppSettingsMaps.h, and ControllersViewModel.h compiling and pin each
// feature's default.

#pragma once

#include "architecture/StateSource.h"
#include "repository/SlotToggleRepository.h"

#include <QString>

#include <map>
#include <string>

namespace dish::source {

using SlotToggleMap = std::map<std::string, bool>;
using QtSlotToggleMap = std::map<QString, bool>;

using MotionEnabledMap = SlotToggleMap;
using AudioEnabledMap = SlotToggleMap;
using RumbleEnabledMap = QtSlotToggleMap;

class SlotToggleStore : public arch::StateSource<SlotToggleMap> {
  public:
    SlotToggleStore(repository::SlotToggleRepository* repo, bool defaultEnabled);

    bool isEnabled(const std::string& slotId) const;
    void setEnabled(const std::string& slotId, bool enabled);
    void forget(const std::string& slotId);
    bool defaultEnabled() const noexcept { return defaultEnabled_; }

  private:
    static SlotToggleMap hydrate(repository::SlotToggleRepository* repo);

    repository::SlotToggleRepository* repo_;
    bool defaultEnabled_;
};

class QtSlotToggleStore : public arch::StateSource<QtSlotToggleMap> {
  public:
    QtSlotToggleStore(repository::SlotToggleRepository* repo, bool defaultEnabled);

    bool isEnabled(const QString& slotId) const;
    void setEnabled(const QString& slotId, bool enabled);
    void forget(const QString& slotId);
    bool defaultEnabled() const noexcept { return defaultEnabled_; }

  private:
    static QtSlotToggleMap hydrate(repository::SlotToggleRepository* repo);

    repository::SlotToggleRepository* repo_;
    bool defaultEnabled_;
};

class MotionEnabledStore final : public SlotToggleStore {
  public:
    static constexpr bool kDefaultEnabled = true;
    explicit MotionEnabledStore(repository::SlotToggleRepository* repo)
        : SlotToggleStore(repo, kDefaultEnabled) {}
};

// Privacy stance: microphone capture is opt-in per binding.
class MicEnabledStore final : public SlotToggleStore {
  public:
    static constexpr bool kDefaultEnabled = false;
    explicit MicEnabledStore(repository::SlotToggleRepository* repo)
        : SlotToggleStore(repo, kDefaultEnabled) {}
};

class SpeakerEnabledStore final : public SlotToggleStore {
  public:
    static constexpr bool kDefaultEnabled = true;
    explicit SpeakerEnabledStore(repository::SlotToggleRepository* repo)
        : SlotToggleStore(repo, kDefaultEnabled) {}
};

class RumbleEnabledStore final : public QtSlotToggleStore {
  public:
    static constexpr bool kDefaultEnabled = true;
    explicit RumbleEnabledStore(repository::SlotToggleRepository* repo)
        : QtSlotToggleStore(repo, kDefaultEnabled) {}
};

} // namespace dish::source
