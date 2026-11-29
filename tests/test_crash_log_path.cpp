// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The XDG ladder runs at install() time and the append runs inside the signal
// handler, so both are checked here against explicit inputs rather than against
// the process environment.

#include "UI/CrashHandler.h"

#include <catch2/catch_test_macros.hpp>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <csignal>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <string>
#include <system_error>

using dish::crash::appendPath;
using dish::crash::kPathMax;
using dish::crash::logPathFor;
using dish::crash::openLogDirectory;
using dish::crash::openLogFile;
using dish::crash::signalName;

namespace {

std::string resolved(const char* xdgStateHome, const char* home) {
    char path[kPathMax] = {};
    logPathFor(path, kPathMax, xdgStateHome, home);
    return path;
}

// Appends into `cap` bytes of a larger buffer and fails if anything past the
// cap moved, which is the overrun the fixed buffer has to rule out.
std::string appended(const char* start, std::size_t cap, const char* part) {
    char buf[32];
    std::memset(buf, '#', sizeof(buf));
    std::strncpy(buf, start, cap - 1);
    buf[cap - 1] = '\0';
    appendPath(buf, cap, part);
    for (std::size_t i = cap; i < sizeof(buf); ++i) { REQUIRE(buf[i] == '#'); }
    return buf;
}

// A fresh directory under the system's temporary one (mkdtemp makes it 0700), removed with
// everything in it.
class ScratchDir {
  public:
    ScratchDir() {
        std::string pattern =
            (std::filesystem::temp_directory_path() / "dish-crash-XXXXXX").string();
        REQUIRE(::mkdtemp(pattern.data()) != nullptr);
        path_ = pattern;
    }
    ~ScratchDir() {
        std::error_code failed;
        std::filesystem::remove_all(path_, failed);
    }
    ScratchDir(const ScratchDir&) = delete;
    ScratchDir& operator=(const ScratchDir&) = delete;

    const std::string& path() const { return path_; }
    std::string child(const char* name) const { return path_ + "/" + name; }

  private:
    std::string path_;
};

// A descriptor the test closes however it ends.
struct OpenFd {
    int fd;
    ~OpenFd() {
        if (fd >= 0) { ::close(fd); }
    }
};

std::string contentsOf(const std::string& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

} // namespace

TEST_CASE("an absolute XDG_STATE_HOME wins over HOME", "[crash][logpath]") {
    REQUIRE(resolved("/var/state", "/home/dish") == "/var/state/dish/crash.log");
}

TEST_CASE("a relative XDG_STATE_HOME is ignored in favour of HOME", "[crash][logpath]") {
    // A relative setting is unusable from a handler that has no say over the
    // working directory it would resolve against.
    REQUIRE(resolved("state", "/home/dish") == "/home/dish/.local/state/dish/crash.log");
    REQUIRE(resolved("./state", "/home/dish") == "/home/dish/.local/state/dish/crash.log");
    REQUIRE(resolved("", "/home/dish") == "/home/dish/.local/state/dish/crash.log");
}

TEST_CASE("neither variable set leaves the path empty", "[crash][logpath]") {
    // The handler then writes to stderr only.
    REQUIRE(resolved(nullptr, nullptr).empty());
    REQUIRE(resolved("state", nullptr).empty());
    REQUIRE(resolved(nullptr, "relative/home").empty());
}

TEST_CASE("a path too long for the buffer is truncated, never overrun", "[crash][logpath]") {
    char path[16];
    std::memset(path, '#', sizeof(path));
    logPathFor(path, sizeof(path), "/a/very/long/state/home", nullptr);
    REQUIRE(std::strlen(path) == sizeof(path) - 1);
    REQUIRE(std::string(path) == "/a/very/long/st");
}

TEST_CASE("signalName names every handled signal", "[crash][logpath]") {
    // The trailing newline is part of the value: it goes straight to an fd.
    REQUIRE(std::string(signalName(SIGSEGV)) == "SIGSEGV\n");
    REQUIRE(std::string(signalName(SIGABRT)) == "SIGABRT\n");
    REQUIRE(std::string(signalName(SIGBUS)) == "SIGBUS\n");
    REQUIRE(std::string(signalName(SIGFPE)) == "SIGFPE\n");
    REQUIRE(std::string(signalName(SIGILL)) == "SIGILL\n");
}

TEST_CASE("signalName falls back for a signal it was not armed for", "[crash][logpath]") {
    REQUIRE(std::string(signalName(SIGTERM)) == "signal\n");
    REQUIRE(std::string(signalName(SIGINT)) == "signal\n");
    REQUIRE(std::string(signalName(0)) == "signal\n");
}

TEST_CASE("appendPath fills the buffer exactly at one below the cap", "[crash][append]") {
    // cap bytes hold cap-1 characters plus the terminator.
    REQUIRE(appended("", 8, "abcdefg") == "abcdefg");
}

TEST_CASE("appendPath truncates at the cap and one past it", "[crash][append]") {
    REQUIRE(appended("", 8, "abcdefgh") == "abcdefg");
    REQUIRE(appended("", 8, "abcdefghi") == "abcdefg");
}

TEST_CASE("appendPath truncates against what the buffer already holds", "[crash][append]") {
    REQUIRE(appended("/ho", 8, "/dish") == "/ho/dis");
    REQUIRE(appended("/ho", 8, "/di") == "/ho/di");
}

TEST_CASE("appendPath adds nothing once the buffer is full", "[crash][append]") {
    REQUIRE(appended("abcdefg", 8, "/dish") == "abcdefg");
    REQUIRE(appended("", 1, "/dish").empty());
}

TEST_CASE("the crash log's directory opens when it is this user's and only this user can write it",
          "[crash][logdir]") {
    const ScratchDir scratch;
    const OpenFd dir{openLogDirectory(scratch.path().c_str())};
    CHECK(dir.fd >= 0);
}

TEST_CASE("a log directory someone else can write is refused, since they could plant the log",
          "[crash][logdir]") {
    for (const mode_t mode : {0720U, 0702U, 0770U, 0777U, 01777U}) {
        const ScratchDir scratch;
        REQUIRE(::chmod(scratch.path().c_str(), mode) == 0);
        const OpenFd dir{openLogDirectory(scratch.path().c_str())};
        CHECK(dir.fd == -1);
    }
}

TEST_CASE("a link in the log directory's place is refused", "[crash][logdir]") {
    const ScratchDir scratch;
    const std::string real = scratch.child("real");
    const std::string link = scratch.child("link");
    REQUIRE(::mkdir(real.c_str(), 0700) == 0);
    REQUIRE(::symlink(real.c_str(), link.c_str()) == 0);
    const OpenFd dir{openLogDirectory(link.c_str())};
    CHECK(dir.fd == -1);
}

TEST_CASE("a log directory this user does not own is refused", "[crash][logdir]") {
    // Root owns the root directory, and nobody else can write it.
    if (::geteuid() == 0) { SKIP("running as root, which owns every directory to test against"); }
    const OpenFd dir{openLogDirectory("/")};
    CHECK(dir.fd == -1);
}

TEST_CASE("the crash log is created for this user alone and appended to", "[crash][logdir]") {
    const ScratchDir scratch;
    const OpenFd dir{openLogDirectory(scratch.path().c_str())};
    REQUIRE(dir.fd >= 0);
    for (const char* line : {"one\n", "two\n"}) {
        const OpenFd log{openLogFile(dir.fd)};
        REQUIRE(log.fd >= 0);
        REQUIRE(::write(log.fd, line, std::strlen(line)) == 4);
    }
    const std::string file = scratch.child("crash.log");
    CHECK(contentsOf(file) == "one\ntwo\n");
    struct stat written{};
    REQUIRE(::stat(file.c_str(), &written) == 0);
    CHECK((written.st_mode & 0777U) == 0600U);
}

TEST_CASE("a crash.log that is a link is refused, never followed", "[crash][logdir]") {
    const ScratchDir scratch;
    const std::string victim = scratch.child("victim");
    std::ofstream{victim}.put('v');
    REQUIRE(::symlink(victim.c_str(), scratch.child("crash.log").c_str()) == 0);
    const OpenFd dir{openLogDirectory(scratch.path().c_str())};
    REQUIRE(dir.fd >= 0);
    const OpenFd log{openLogFile(dir.fd)};
    CHECK(log.fd == -1);
    CHECK(contentsOf(victim) == "v");
}
