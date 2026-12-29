// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Pure Qt-free C++20 stack reducer for Play surface chrome shared by BOTH
// Desktop ScreenPlayWindow and SteamOS Gamescope inlinePlay (D-111, NAV-LIN-1..11).

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace dish::reducer {

enum class PlayLayerKind : std::uint8_t {
    None = 0,
    CommandOverlay = 1,
    SubDrawer = 2,
    SubMenu = 3,
    ConfirmDialog = 4,
};

enum class PlaySubDrawerKind : std::uint8_t {
    None = 0,
    VideoStream,
    AudioStream,
    Roster,
    Destination,
    VirtualKeyboard,
};

enum class PlayConfirmKind : std::uint8_t {
    None = 0,
    CloseApp,
    ForceClose,
};

enum class OverlayControlToken : std::uint8_t {
    None = 0,
    VideoBtn,
    SoundBtn,
    RosterBtn,
    KeyboardBtn,
    DestinationBtn,
    CloseAppBtn,
    LeaveBtn,
};

enum class PlayBackSource : std::uint8_t {
    Escape,
    GamepadB,
    MouseBack,
    ScrimClick,
    DrawerDone,
};

enum class PlayBackEffect : std::uint8_t {
    NoOp,
    PoppedToOverlay,
    PoppedToVideo,
    ExitFullScreen,
    SummonOverlay,
};

struct PlayOverlayEntry {
    PlayLayerKind kind = PlayLayerKind::None;
    PlaySubDrawerKind drawer = PlaySubDrawerKind::None;
    PlayConfirmKind confirm = PlayConfirmKind::None;
    OverlayControlToken returnFocusControl = OverlayControlToken::None;

    bool operator==(const PlayOverlayEntry&) const = default;
};

struct PlayOverlayStackState {
    static constexpr std::size_t kMaxDepth = 5U;

    std::array<PlayOverlayEntry, kMaxDepth> entries{};
    std::uint8_t depth = 0U;
    OverlayControlToken pendingOverlayFocus = OverlayControlToken::None;
    bool focusRootVideo = false;

    bool operator==(const PlayOverlayStackState&) const = default;

    constexpr bool isChromeInteractive() const noexcept { return depth > 0U; }

    constexpr PlayLayerKind topKind() const noexcept {
        return depth > 0U ? entries[depth - 1U].kind : PlayLayerKind::None;
    }

    constexpr bool hasCommandOverlay() const noexcept {
        for (std::uint8_t i = 0U; i < depth; ++i) {
            if (entries[i].kind == PlayLayerKind::CommandOverlay) { return true; }
        }
        return false;
    }

    // Command overlay stays visibly mounted while a SubMenu sits above it, and hidden while a
    // SubDrawer sits above it; it is only interactive when it is the top-most layer.
    constexpr bool commandOverlayOpen() const noexcept {
        if (!hasCommandOverlay()) { return false; }
        const PlayLayerKind top = topKind();
        return top == PlayLayerKind::CommandOverlay || top == PlayLayerKind::SubMenu ||
               top == PlayLayerKind::ConfirmDialog;
    }

    constexpr bool commandOverlayInteractive() const noexcept {
        return topKind() == PlayLayerKind::CommandOverlay;
    }

    constexpr PlaySubDrawerKind activeSubDrawer() const noexcept {
        for (std::uint8_t i = depth; i > 0U; --i) {
            if (entries[i - 1U].kind == PlayLayerKind::SubDrawer) { return entries[i - 1U].drawer; }
        }
        return PlaySubDrawerKind::None;
    }

    constexpr PlayConfirmKind activeConfirm() const noexcept {
        if (topKind() == PlayLayerKind::ConfirmDialog) { return entries[depth - 1U].confirm; }
        return PlayConfirmKind::None;
    }

    constexpr bool specialKeysMenuOpen() const noexcept {
        for (std::uint8_t i = depth; i > 0U; --i) {
            if (entries[i - 1U].kind == PlayLayerKind::SubMenu) { return true; }
        }
        return false;
    }

    constexpr bool autoHideOverlayPaused() const noexcept { return depth > 1U; }
};

struct PlayOverlayStepResult {
    PlayOverlayStackState next;
    PlayBackEffect effect = PlayBackEffect::NoOp;

    bool operator==(const PlayOverlayStepResult&) const = default;
};

constexpr PlayOverlayStackState resetPlayOverlayStack(bool focusVideo = true) noexcept {
    PlayOverlayStackState next;
    next.focusRootVideo = focusVideo;
    return next;
}

constexpr PlayOverlayStackState
summonPlayOverlay(const PlayOverlayStackState& cur,
                  OverlayControlToken focusControl = OverlayControlToken::None) noexcept {
    if (cur.depth > 0U) {
        PlayOverlayStackState next = cur;
        next.focusRootVideo = false;
        if (focusControl != OverlayControlToken::None) { next.pendingOverlayFocus = focusControl; }
        return next;
    }
    PlayOverlayStackState next;
    next.entries[0] = PlayOverlayEntry{PlayLayerKind::CommandOverlay, PlaySubDrawerKind::None,
                                       PlayConfirmKind::None, OverlayControlToken::None};
    next.depth = 1U;
    next.pendingOverlayFocus = focusControl;
    next.focusRootVideo = false;
    return next;
}

constexpr PlayOverlayStackState
openPlaySubDrawer(const PlayOverlayStackState& cur, PlaySubDrawerKind drawer,
                  OverlayControlToken opener = OverlayControlToken::None) noexcept {
    if (drawer == PlaySubDrawerKind::None) { return cur; }
    PlayOverlayStackState next = cur;
    next.pendingOverlayFocus = OverlayControlToken::None;
    next.focusRootVideo = false;

    // Pop any existing SubMenu or SubDrawer above CommandOverlay so sub-drawers never stack
    // on top of each other, while preserving CommandOverlay underneath if it was open.
    while (next.depth > 0U && (next.entries[next.depth - 1U].kind == PlayLayerKind::SubMenu ||
                               next.entries[next.depth - 1U].kind == PlayLayerKind::SubDrawer)) {
        next.entries[next.depth - 1U] = PlayOverlayEntry{};
        --next.depth;
    }
    if (next.depth < PlayOverlayStackState::kMaxDepth) {
        next.entries[next.depth] =
            PlayOverlayEntry{PlayLayerKind::SubDrawer, drawer, PlayConfirmKind::None, opener};
        ++next.depth;
    }
    return next;
}

constexpr PlayOverlayStackState openPlaySubMenu(const PlayOverlayStackState& cur) noexcept {
    PlayOverlayStackState next = cur;
    next.focusRootVideo = false;
    if (next.topKind() == PlayLayerKind::SubMenu) { return next; }
    if (next.depth < PlayOverlayStackState::kMaxDepth) {
        next.entries[next.depth] =
            PlayOverlayEntry{PlayLayerKind::SubMenu, PlaySubDrawerKind::None, PlayConfirmKind::None,
                             OverlayControlToken::None};
        ++next.depth;
    }
    return next;
}

constexpr PlayOverlayStackState
openPlayConfirm(const PlayOverlayStackState& cur, PlayConfirmKind confirm,
                OverlayControlToken opener = OverlayControlToken::CloseAppBtn) noexcept {
    if (confirm == PlayConfirmKind::None) { return cur; }
    PlayOverlayStackState next = cur;
    next.focusRootVideo = false;
    if (next.topKind() == PlayLayerKind::ConfirmDialog) {
        next.entries[next.depth - 1U].confirm = confirm;
        return next;
    }
    if (next.depth < PlayOverlayStackState::kMaxDepth) {
        next.entries[next.depth] = PlayOverlayEntry{PlayLayerKind::ConfirmDialog,
                                                    PlaySubDrawerKind::None, confirm, opener};
        ++next.depth;
    }
    return next;
}

// Atomic chord / Ctrl+Shift+O toggle (NAV-LIN-4): closes ALL chrome when depth > 0;
// summons CommandOverlay when depth == 0. Never stacks overlay behind an open drawer!
constexpr PlayOverlayStackState togglePlayChromeChord(const PlayOverlayStackState& cur) noexcept {
    if (cur.depth > 0U) { return resetPlayOverlayStack(/*focusVideo=*/true); }
    return summonPlayOverlay(cur);
}

// Strict Z-order back unwind (NAV-LIN-1..3, NAV-LIN-8):
// ConfirmDialog > SubMenu > SubDrawer > CommandOverlay > Layer-0 (Escape only!).
constexpr PlayOverlayStepResult handlePlayBack(const PlayOverlayStackState& cur,
                                               PlayBackSource source,
                                               bool isFullScreen = false) noexcept {
    if (cur.depth == 0U) {
        if (source == PlayBackSource::Escape) {
            if (isFullScreen) { return PlayOverlayStepResult{cur, PlayBackEffect::ExitFullScreen}; }
            return PlayOverlayStepResult{summonPlayOverlay(cur), PlayBackEffect::SummonOverlay};
        }
        return PlayOverlayStepResult{cur, PlayBackEffect::NoOp};
    }

    PlayOverlayStackState next = cur;
    const PlayOverlayEntry popped = next.entries[next.depth - 1U];
    next.entries[next.depth - 1U] = PlayOverlayEntry{};
    --next.depth;

    if (next.depth == 0U) {
        next.pendingOverlayFocus = OverlayControlToken::None;
        next.focusRootVideo = true;
        return PlayOverlayStepResult{next, PlayBackEffect::PoppedToVideo};
    }

    next.focusRootVideo = false;
    if (next.entries[next.depth - 1U].kind == PlayLayerKind::CommandOverlay) {
        next.pendingOverlayFocus = popped.returnFocusControl;
        return PlayOverlayStepResult{next, PlayBackEffect::PoppedToOverlay};
    }
    return PlayOverlayStepResult{next, PlayBackEffect::PoppedToOverlay};
}

// DESK-EDGE-21: Pointer-locked clicks NEVER summon or alter Play chrome.
// Un-locked clicks on the picture dismiss ONLY the top SubDrawer/SubMenu, preserving Overlay.
constexpr PlayOverlayStepResult handlePlayPictureClick(const PlayOverlayStackState& cur,
                                                       bool pointerLocked) noexcept {
    if (pointerLocked) { return PlayOverlayStepResult{cur, PlayBackEffect::NoOp}; }
    if (cur.depth > 1U &&
        (cur.topKind() == PlayLayerKind::SubDrawer || cur.topKind() == PlayLayerKind::SubMenu)) {
        return handlePlayBack(cur, PlayBackSource::ScrimClick, false);
    }
    return PlayOverlayStepResult{cur, PlayBackEffect::NoOp};
}

} // namespace dish::reducer
