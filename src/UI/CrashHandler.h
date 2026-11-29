// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Arms handlers for the fatal signals that carry a usable stack and writes a
// backtrace to $XDG_STATE_HOME/dish/crash.log. Nothing is transmitted anywhere
// — the file is the user's to send.
//
// The handler must never recurse or allocate, so it uses only
// async-signal-safe calls and re-raises on the default disposition afterwards
// so the shell and any core-dump collector still see the real signal.
//
// The path ladder, the two opens, the signal names and the fixed-buffer append
// are inline here rather than in the .cpp: the .cpp is compiled into the exe,
// which the tests cannot link, and each can be checked against explicit inputs.

#pragma once

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <csignal>
#include <cstddef>
#include <cstring>

namespace dish::crash {

// The resolved path lives in a fixed buffer; the handler may not allocate.
inline constexpr std::size_t kPathMax = 512;

// Truncates rather than overruns: the caller is a signal handler, where an
// overrun would be a crash inside the crash handler.
inline void appendPath(char* dst, std::size_t cap, const char* part) {
    const std::size_t used = std::strlen(dst);
    if (used + 1 >= cap) { return; }
    std::strncat(dst + used, part, cap - used - 1);
}

// A bounded copy that always terminates. strncpy's pad-to-capacity contract is
// what -Wstringop-truncation objects to; this copies at most cap - 1 bytes and
// stops. Both calls are async-signal-safe, like everything else the handler
// touches.
inline void copyBounded(char* dst, std::size_t cap, const char* src) {
    if (cap == 0) { return; }
    const std::size_t n = ::strnlen(src, cap - 1);
    std::memcpy(dst, src, n);
    dst[n] = '\0';
}

// $XDG_STATE_HOME/dish, else $HOME/.local/state/dish. Empty when neither is an
// absolute path, which leaves the handler writing to stderr only.
inline void logDirFor(char* dst, std::size_t cap, const char* xdgStateHome, const char* home) {
    if (cap == 0) { return; }
    dst[0] = '\0';
    if (xdgStateHome != nullptr && xdgStateHome[0] == '/') {
        copyBounded(dst, cap, xdgStateHome);
    } else {
        // A relative setting is unusable: by the time the handler runs, nothing
        // guarantees the working directory it was written against.
        if (home == nullptr || home[0] != '/') { return; }
        copyBounded(dst, cap, home);
        appendPath(dst, cap, "/.local/state");
    }
    appendPath(dst, cap, "/dish");
}

// The crash log inside that directory; empty when the directory is.
inline void logPathFor(char* dst, std::size_t cap, const char* xdgStateHome, const char* home) {
    logDirFor(dst, cap, xdgStateHome, home);
    if (cap == 0 || dst[0] == '\0') { return; }
    appendPath(dst, cap, "/crash.log");
}

// The log's directory, opened once at install() so the handler resolves no path of its own.
// -1 unless `dir` is a directory rather than a link to one, this user's, and writable by this
// user alone: anyone else who can write it could plant the log the handler opens.
inline int openLogDirectory(const char* dir) {
    const int fd = ::open(dir, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) { return -1; }
    constexpr mode_t kWritableByOthers = S_IWGRP | S_IWOTH;
    struct stat described {};
    const bool statted = ::fstat(fd, &described) == 0;
    const bool ours = statted && described.st_uid == ::geteuid();
    const bool othersCanWrite = (described.st_mode & kWritableByOthers) != 0U;
    if (!ours || othersCanWrite) {
        ::close(fd);
        return -1;
    }
    return fd;
}

// The log inside that directory, for appending. openat and its flags are async-signal-safe, so
// the handler calls this, and a link in the log's place is refused rather than followed.
inline int openLogFile(int dirFd) {
    return ::openat(dirFd, "crash.log", O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC | O_NOFOLLOW,
                    0600);
}

// Trailing newline included: the handler writes the result straight to an fd.
inline const char* signalName(int sig) {
    switch (sig) {
    case SIGSEGV:
        return "SIGSEGV\n";
    case SIGABRT:
        return "SIGABRT\n";
    case SIGBUS:
        return "SIGBUS\n";
    case SIGFPE:
        return "SIGFPE\n";
    case SIGILL:
        return "SIGILL\n";
    default:
        return "signal\n";
    }
}

// Idempotent; call early in main().
void install();

} // namespace dish::crash
