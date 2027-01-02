// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Linked into every test executable (tests/CMakeLists.txt adds it) and the input-path bench
// (tools/bench/CMakeLists.txt). Turns off SDL's HIDAPI and udev joystick backends and hides
// /dev/input from evdev/jsdev directory scans and inotify watches, so no controller plugged into
// the developer's PC can enter a test while SDL virtual pads stay available.

#include "HermeticPads.h"

#include "BeforeStaticObjects.h"

#include <dirent.h>
#include <dlfcn.h>
#include <sys/inotify.h>

#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <string_view>

namespace {

std::atomic<bool> gBlockRealPads{true};

using OpendirFn = DIR* (*)(const char*);
using ScandirFn = int (*)(const char*, struct dirent***, int (*)(const struct dirent*),
                          int (*)(const struct dirent**, const struct dirent**));
using InotifyAddWatchFn = int (*)(int, const char*, uint32_t);
#if defined(__USE_LARGEFILE64)
using Scandir64Fn = int (*)(const char*, struct dirent64***, int (*)(const struct dirent64*),
                            int (*)(const struct dirent64**, const struct dirent64**));
#endif

std::atomic<OpendirFn> gRealOpendir{nullptr};
std::atomic<ScandirFn> gRealScandir{nullptr};
std::atomic<InotifyAddWatchFn> gRealInotifyAddWatch{nullptr};
#if defined(__USE_LARGEFILE64)
std::atomic<Scandir64Fn> gRealScandir64{nullptr};
#endif

template <typename Fn> Fn resolveReal(std::atomic<Fn>& slot, const char* symbol) noexcept {
    Fn fn = slot.load(std::memory_order_acquire);
    if (fn != nullptr) { return fn; }
    void* sym = ::dlsym(RTLD_NEXT, symbol);
    std::memcpy(&fn, &sym, sizeof(fn));
    slot.store(fn, std::memory_order_release);
    return fn;
}

bool isDevInputPath(const char* path) noexcept {
    if (path == nullptr) { return false; }
    const std::string_view sv(path);
    return sv == "/dev/input" || sv.starts_with("/dev/input/");
}

void initPadGuard() {
    static_cast<void>(resolveReal(gRealOpendir, "opendir"));
    static_cast<void>(resolveReal(gRealScandir, "scandir"));
    static_cast<void>(resolveReal(gRealInotifyAddWatch, "inotify_add_watch"));
#if defined(__USE_LARGEFILE64)
    static_cast<void>(resolveReal(gRealScandir64, "scandir64"));
#endif
    // SDL answers a failed assertion of its own with a dialog, and waits for whoever sits at the
    // PC.
    ::setenv("SDL_ASSERT", "abort", 1);
    dish::test::leaveRealPadsAlone();
}

} // namespace

void dish::test::leaveRealPadsAlone() {
    gBlockRealPads.store(true, std::memory_order_release);
    ::setenv("SDL_JOYSTICK_HIDAPI", "0", 1);
    ::setenv("SDL_JOYSTICK_DISABLE_UDEV", "1", 1);
}

void dish::test::letRealPadsIn() {
    gBlockRealPads.store(false, std::memory_order_release);
    ::unsetenv("SDL_JOYSTICK_HIDAPI");
    ::unsetenv("SDL_JOYSTICK_DISABLE_UDEV");
}

extern "C" {

__attribute__((visibility("default"))) DIR* opendir(const char* name) {
    if (gBlockRealPads.load(std::memory_order_acquire) && isDevInputPath(name)) {
        errno = ENOENT;
        return nullptr;
    }
    return resolveReal(gRealOpendir, "opendir")(name);
}

__attribute__((visibility("default"))) int
scandir(const char* dirp, struct dirent*** namelist, int (*filter)(const struct dirent*),
        int (*compar)(const struct dirent**, const struct dirent**)) {
    if (gBlockRealPads.load(std::memory_order_acquire) && isDevInputPath(dirp)) {
        *namelist = nullptr;
        return 0;
    }
    return resolveReal(gRealScandir, "scandir")(dirp, namelist, filter, compar);
}

#if defined(__USE_LARGEFILE64)
__attribute__((visibility("default"))) int
scandir64(const char* dirp, struct dirent64*** namelist, int (*filter)(const struct dirent64*),
          int (*compar)(const struct dirent64**, const struct dirent64**)) {
    if (gBlockRealPads.load(std::memory_order_acquire) && isDevInputPath(dirp)) {
        *namelist = nullptr;
        return 0;
    }
    return resolveReal(gRealScandir64, "scandir64")(dirp, namelist, filter, compar);
}
#endif

__attribute__((visibility("default"))) int inotify_add_watch(int fd, const char* pathname,
                                                             uint32_t mask) {
    if (gBlockRealPads.load(std::memory_order_acquire) && isDevInputPath(pathname)) {
        errno = ENOENT;
        return -1;
    }
    return resolveReal(gRealInotifyAddWatch, "inotify_add_watch")(fd, pathname, mask);
}

} // extern "C"

DISH_BEFORE_STATIC_OBJECTS_PRIO(initPadGuard, 102)
