// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure deterministic screen-stream restart backoff ladder
// ([250, 500, 1000, 2000, 2000] ms). Zero Qt!

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace dish::reducer {

class ScreenRestartBackoff {
  public:
    static constexpr std::array<std::int64_t, 5> kLadderMs{250, 500, 1000, 2000, 2000};

    [[nodiscard]] constexpr std::int64_t nextDelayMs() noexcept {
        const std::size_t idx = attempts_ < kLadderMs.size() ? attempts_ : (kLadderMs.size() - 1U);
        ++attempts_;
        return kLadderMs[idx];
    }

    constexpr void reset() noexcept { attempts_ = 0U; }
    [[nodiscard]] constexpr std::size_t attempts() const noexcept { return attempts_; }

  private:
    std::size_t attempts_ = 0U;
};

} // namespace dish::reducer
