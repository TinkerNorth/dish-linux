// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// HermeticPads.cpp from the inside: no real controller plugged into this PC enters a test.

#include "HermeticPads.h"
#include "Input/GamepadInputProcessor.h"
#include "Input/SDLGamepadBridge.h"
#include "core/controllerdb/PadModel.h"

#include <catch2/catch_test_macros.hpp>

#include <SDL.h>
#include <dirent.h>
#include <sys/inotify.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <string_view>

namespace {

bool hidapiOn() { return SDL_GetHintBoolean(SDL_HINT_JOYSTICK_HIDAPI, SDL_TRUE) == SDL_TRUE; }

bool udevDisabled() {
    return SDL_GetHintBoolean("SDL_JOYSTICK_DISABLE_UDEV", SDL_FALSE) == SDL_TRUE;
}

} // namespace

TEST_CASE("SDL finds no real controller of this PC and /dev/input is hidden", "[hermetic]") {
    dish::input::GamepadInputProcessor processor;
    const dish::controllerdb::PadModelResolver models;
    dish::input::SDLGamepadBridge bridge(&processor, models);
    bridge.start();
    bridge.stop();

    CHECK_FALSE(hidapiOn());
    CHECK(udevDisabled());
    const char* sdlAssert = std::getenv("SDL_ASSERT");
    REQUIRE(sdlAssert != nullptr);
    CHECK(std::string_view(sdlAssert) == "abort");

    errno = 0;
    CHECK(::opendir("/dev/input") == nullptr);
    CHECK(errno == ENOENT);

    struct dirent** list = reinterpret_cast<struct dirent**>(0x1);
    CHECK(::scandir("/dev/input", &list, nullptr, nullptr) == 0);
    CHECK(list == nullptr);

    const int inotifyFd = ::inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
    if (inotifyFd >= 0) {
        errno = 0;
        CHECK(::inotify_add_watch(inotifyFd, "/dev/input", IN_CREATE) == -1);
        CHECK(errno == ENOENT);
        ::close(inotifyFd);
    }

    REQUIRE(SDL_InitSubSystem(SDL_INIT_JOYSTICK) == 0);
    CHECK(SDL_NumJoysticks() == 0);
    SDL_QuitSubSystem(SDL_INIT_JOYSTICK);
}

TEST_CASE("A measurement gets SDL's real pad drivers back when it asks", "[hermetic]") {
    dish::test::letRealPadsIn();
    const bool back = hidapiOn() && !udevDisabled();
    dish::test::leaveRealPadsAlone();
    CHECK(back);
    CHECK_FALSE(hidapiOn());
    CHECK(udevDisabled());
    const char* sdlAssert = std::getenv("SDL_ASSERT");
    REQUIRE(sdlAssert != nullptr);
    CHECK(std::string_view(sdlAssert) == "abort");
}
