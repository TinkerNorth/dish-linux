// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Linked into every test executable (tests/CMakeLists.txt adds it). Before anything else runs, the
// process gets private HOME, XDG_*, XDG_RUNTIME_DIR, QML_DISK_CACHE_PATH, TMPDIR, and disconnected
// D-Bus/PulseAudio addresses, so no test can read or write the settings, keyring, cache, or desktop
// session of the person running it.

#include "HermeticProcess.h"

#include "BeforeStaticObjects.h"

#ifdef QT_CORE_LIB
#include <QStandardPaths>
#endif

#include <dlfcn.h>
#include <fcntl.h>
#include <pwd.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>

namespace {

namespace fs = std::filesystem;

constexpr std::string_view kFolderPrefix = "dish-tests-";
constexpr const char* kAliveLock = "alive.lock";
constexpr std::size_t kStaticPathCap = 4096;

using GetpwuidRFn = int (*)(uid_t, struct passwd*, char*, size_t, struct passwd**);
std::atomic<bool> gReady{false};
std::atomic<GetpwuidRFn> gRealGetpwuidR{nullptr};
// Written once in constructor(101) before any thread starts, never mutated or freed at exit so
// background threads in uninstrumented system libraries (libdbus/Qt) can read them race-free.
char gRootBuf[kStaticPathCap]{};
std::size_t gRootLen = 0;
char gHomeBuf[kStaticPathCap]{};

void publishStaticPath(char (&dst)[kStaticPathCap], const std::string& src, std::size_t* outLen) {
    const std::size_t len = src.size();
    if (len + 1U > kStaticPathCap) {
        std::fputs("HermeticProcess: path exceeds static buffer capacity\n", stderr);
        std::_Exit(1);
    }
    std::memcpy(dst, src.data(), len + 1U);
    if (outLen != nullptr) { *outLen = len; }
}

void requireStep(bool done, const char* step) {
    if (done) { return; }
    std::fprintf(stderr, "HermeticProcess: %s failed; refusing to test on the real settings\n",
                 step);
    std::_Exit(EXIT_FAILURE);
}

// Whether the process that made `folder` is gone, removing `folder` while holding the lock if so.
// Each live test process locks its file BEFORE atomically renaming it to `alive.lock`, so
// `alive.lock` never exists unlocked while its owner is alive. A folder without `alive.lock` is
// either still being created or half-cleared, and one minute separates those.
void removeIfNobodys(const fs::path& folder) {
    const fs::path lockPath = folder / kAliveLock;
    const int fd = ::open(lockPath.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        if (::flock(fd, LOCK_EX | LOCK_NB) == 0) {
            std::error_code rmErr;
            fs::remove_all(folder, rmErr);
            ::flock(fd, LOCK_UN);
        }
        ::close(fd);
        return;
    }
    if (errno != ENOENT) { return; }
    std::error_code error;
    const auto touched = fs::last_write_time(folder, error);
    if (!error && fs::file_time_type::clock::now() - touched > std::chrono::minutes(1)) {
        std::error_code rmErr;
        fs::remove_all(folder, rmErr);
    }
}

void clearAwayTheDead(const fs::path& temp) {
    std::error_code error;
    const fs::directory_iterator end;
    for (fs::directory_iterator it(temp, error); !error && it != end; it.increment(error)) {
        const fs::path folder = it->path();
        const std::string name = folder.filename().string();
        if (!name.starts_with(kFolderPrefix)) { continue; }
        std::error_code statErr;
        if (it->symlink_status(statErr).type() != fs::file_type::directory) { continue; }
        removeIfNobodys(folder);
    }
}

void setEnvRequired(const char* name, const std::string& value, const char* step) {
    requireStep(::setenv(name, value.c_str(), 1) == 0, step);
}

fs::path readOuterTempDir() {
    // Honour TMPDIR explicitly so a test passing an invalid TMPDIR fails fast rather than silently
    // falling back to /tmp.
    if (const char* envTmp = std::getenv("TMPDIR"); envTmp != nullptr && envTmp[0] != '\0') {
        std::error_code ec;
        const fs::path candidate(envTmp);
        requireStep(fs::exists(candidate, ec) && fs::is_directory(candidate, ec),
                    "finding the temporary folder");
        return candidate;
    }
    std::error_code ec;
    const fs::path temp = fs::temp_directory_path(ec);
    requireStep(!ec && !temp.empty(), "finding the temporary folder");
    return temp;
}

class HermeticProcess {
  public:
    HermeticProcess() {
        void* sym = ::dlsym(RTLD_NEXT, "getpwuid_r");
        GetpwuidRFn fn = nullptr;
        std::memcpy(&fn, &sym, sizeof(fn));
        gRealGetpwuidR.store(fn, std::memory_order_release);

        ownerPid_ = ::getpid();
        const fs::path temp = readOuterTempDir();
        clearAwayTheDead(temp);

        std::string tmpl =
            (temp / (std::string(kFolderPrefix) + std::to_string(ownerPid_) + "-XXXXXX")).string();
        requireStep(::mkdtemp(tmpl.data()) != nullptr, "creating a profile folder");
        root_ = tmpl;

        // Acquire LOCK_EX on a temporary filename first and atomically rename it into place as
        // `alive.lock`, so concurrent clearAwayTheDead() sweeps never observe an unlocked
        // `alive.lock` and delete our live folder before we lock it.
        const fs::path stagingLockPath = root_ / ".alive.lock.init";
        const fs::path lockPath = root_ / kAliveLock;
        lockFd_ = ::open(stagingLockPath.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
        requireStep(lockFd_ >= 0 && ::flock(lockFd_, LOCK_EX | LOCK_NB) == 0 &&
                        ::rename(stagingLockPath.c_str(), lockPath.c_str()) == 0,
                    "locking the profile folder");

        std::error_code ec;
        const fs::path homeDir = root_ / "home";
        const fs::path configDir = root_ / "config";
        const fs::path dataDir = root_ / "data";
        const fs::path stateDir = root_ / "state";
        const fs::path cacheDir = root_ / "cache";
        const fs::path runtimeDir = root_ / "run";
        const fs::path qmlCacheDir = root_ / "qmlcache";
        const fs::path tmpDir = root_ / "tmp";

        for (const fs::path* dir : {&homeDir, &configDir, &dataDir, &stateDir, &cacheDir,
                                    &runtimeDir, &qmlCacheDir, &tmpDir}) {
            requireStep(fs::create_directory(*dir, ec), "creating the profile subfolders");
        }
        requireStep(::chmod(runtimeDir.c_str(), 0700) == 0, "securing XDG_RUNTIME_DIR");

        const std::string rootStr = root_.native();
        const std::string homeStr = homeDir.string();
        publishStaticPath(gRootBuf, rootStr, &gRootLen);
        publishStaticPath(gHomeBuf, homeStr, nullptr);

        setEnvRequired("HOME", homeStr, "redirecting HOME");
        setEnvRequired("XDG_CONFIG_HOME", configDir.string(), "redirecting XDG_CONFIG_HOME");
        setEnvRequired("XDG_DATA_HOME", dataDir.string(), "redirecting XDG_DATA_HOME");
        setEnvRequired("XDG_STATE_HOME", stateDir.string(), "redirecting XDG_STATE_HOME");
        setEnvRequired("XDG_CACHE_HOME", cacheDir.string(), "redirecting XDG_CACHE_HOME");
        setEnvRequired("XDG_RUNTIME_DIR", runtimeDir.string(), "redirecting XDG_RUNTIME_DIR");
        setEnvRequired("QML_DISK_CACHE_PATH", qmlCacheDir.string(),
                       "redirecting QML_DISK_CACHE_PATH");
        setEnvRequired("TMPDIR", tmpDir.string(), "redirecting TMPDIR");

        // Disconnect from any live desktop session/system bus or sound daemon unless a test
        // explicitly spawns its own private daemon inside its hermetic folder.
        const std::string deadSocket = (root_ / "nobody").string();
        setEnvRequired("DBUS_SESSION_BUS_ADDRESS", "unix:path=" + deadSocket + "-session",
                       "isolating DBUS_SESSION_BUS_ADDRESS");
        setEnvRequired("DBUS_SYSTEM_BUS_ADDRESS", "unix:path=" + deadSocket + "-system",
                       "isolating DBUS_SYSTEM_BUS_ADDRESS");
        setEnvRequired("PULSE_SERVER", "unix:" + deadSocket + "-pulse", "isolating PULSE_SERVER");
        setEnvRequired("PIPEWIRE_LOG_SYSTEMD", "false", "silencing PIPEWIRE_LOG_SYSTEMD");
        if (const char* audio = std::getenv("SDL_AUDIODRIVER");
            audio == nullptr || audio[0] == '\0') {
            setEnvRequired("SDL_AUDIODRIVER", "dummy", "selecting dummy SDL audio driver");
        }

        // A developer's own Sentry DSN must never receive crash reports from a test run.
        ::unsetenv("SENTRY_DSN");
        ::unsetenv("DISH_SENTRY_DSN");

#ifdef QT_CORE_LIB
        // Also redirect QStandardPaths away from any compiled-in fallback paths.
        QStandardPaths::setTestModeEnabled(true);
#endif
        gReady.store(true, std::memory_order_release);
    }

    ~HermeticProcess() {
        gReady.store(false, std::memory_order_release);
        if (::getpid() != ownerPid_) { return; }
        std::error_code ec;
        fs::remove_all(root_, ec);
        if (lockFd_ >= 0) {
            ::close(lockFd_);
            lockFd_ = -1;
        }
    }

    HermeticProcess(const HermeticProcess&) = delete;
    HermeticProcess& operator=(const HermeticProcess&) = delete;

    const fs::path& root() const noexcept { return root_; }

  private:
    pid_t ownerPid_ = 0;
    int lockFd_ = -1;
    fs::path root_;
};

HermeticProcess& hermeticInstance() {
    static HermeticProcess process;
    return process;
}

void isolateProcess() { static_cast<void>(hermeticInstance()); }

} // namespace

const std::filesystem::path& dish::test::hermeticProcessRoot() noexcept {
    static const fs::path kEmpty;
    return gReady.load(std::memory_order_acquire) ? hermeticInstance().root() : kEmpty;
}

std::string_view dish::test::hermeticProcessRootView() noexcept {
    if (!gReady.load(std::memory_order_acquire)) { return {}; }
    return {gRootBuf, gRootLen};
}

bool dish::test::hermeticProcessReady() noexcept { return gReady.load(std::memory_order_acquire); }

extern "C" __attribute__((visibility("default"))) int
getpwuid_r(uid_t uid, struct passwd* pwd, char* buf, size_t buflen, struct passwd** result) {
    auto fn = gRealGetpwuidR.load(std::memory_order_acquire);
    if (fn == nullptr) {
        void* sym = ::dlsym(RTLD_NEXT, "getpwuid_r");
        std::memcpy(&fn, &sym, sizeof(fn));
        gRealGetpwuidR.store(fn, std::memory_order_release);
    }
    const int rc = fn(uid, pwd, buf, buflen, result);
    if (rc == 0 && *result != nullptr && gReady.load(std::memory_order_acquire) &&
        uid == ::geteuid()) {
        pwd->pw_dir = gHomeBuf;
    }
    return rc;
}

DISH_BEFORE_STATIC_OBJECTS_PRIO(isolateProcess, 101)
