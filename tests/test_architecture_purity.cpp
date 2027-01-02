// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Static architecture & purity enforcement for dish-linux (port of
// dish-windows/tests/test_architecture_purity.cpp + Round-4 layer purity):
// - Zero `import QtQuick.Controls.FluentWinUI3` in QML (Basic is the Linux style).
// - Zero lint/compiler suppressions (`NOLINT`, `#pragma GCC diagnostic ignored`,
//   `#pragma warning(disable)`, `qmllint disable`) across src/ (exempting the
//   single pure-C extern "C" ABI header PipeWireBridge.h).
// - Zero `App.` domain references inside `src/qml/kit/` (except `KitGallery.qml`).
// - Exact 3-file `Dish.Kit.Face` adapter module.
// - Zero retired `Tokens.textMeta` / `Tokens.textChip` sub-12px references.
// - Crash reporting defaults OFF (opt-in per D-72) and `dish_en_XA.ts` stays test-only.
// - Every `src/` C++/QML file carries an SPDX LGPL-3.0-or-later header.
// - Zero Qt `#include <Q...>` / `<Qt...>` headers in `src/core/` and `src/architecture/`.
// - Zero `QVariant*`, `tr(`, `QCoreApplication::translate`, `QtQuick`, `QtQml`, or
//   `qml/` includes in `src/composer/`.
// - Zero raw `std::mutex`, `QMutex`, or `std::condition_variable` in hot-path files.
// - Zero em-dashes in user-facing `qsTr(...)` strings (D-102 copy hygiene).

#include "source/store/CrashReportingStore.h"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

fs::path repoRoot() { return fs::path(DISH_REPO_ROOT); }

std::string readText(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    REQUIRE(in.good());
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

} // namespace

TEST_CASE("QML uses Basic style with zero FluentWinUI3 imports, Canvas items, or retired tokens",
          "[architecture][qml]") {
    const fs::path qmlDir = repoRoot() / "src" / "qml";
    REQUIRE(fs::exists(qmlDir));
    for (const auto& entry : fs::recursive_directory_iterator(qmlDir)) {
        if (!entry.is_regular_file() || entry.path().extension() != ".qml") { continue; }
        const std::string text = readText(entry.path());
        INFO("file: " << entry.path().string());
        CHECK(text.find("import QtQuick.Controls.FluentWinUI3") == std::string::npos);
        CHECK(text.find("Tokens.textMeta") == std::string::npos);
        CHECK(text.find("Tokens.textChip") == std::string::npos);
        CHECK(text.find("qmllint disable") == std::string::npos);
        CHECK(text.find("Canvas {") == std::string::npos);
    }

    // Qt 6.7 floor guards for Wave B2 components: PlaySideDrawer omits Qt 6.8's
    // popupType and DashedFrame uses PathLine + PathArc instead of Qt 6.8's PathRectangle.
    auto checkCodeLacks = [](const fs::path& file, const std::string& forbidden) {
        std::ifstream in(file);
        REQUIRE(in.good());
        std::string line;
        int lineNo = 0;
        while (std::getline(in, line)) {
            ++lineNo;
            const auto firstNonWs = line.find_first_not_of(" \t\r");
            if (firstNonWs == std::string::npos || line.compare(firstNonWs, 2, "//") == 0) {
                continue;
            }
            const auto commentPos = line.find("//");
            const std::string code =
                commentPos == std::string::npos ? line : line.substr(0, commentPos);
            INFO(file.string() << ":" << lineNo);
            CHECK(code.find(forbidden) == std::string::npos);
        }
    };
    checkCodeLacks(qmlDir / "kit" / "PlaySideDrawer.qml", "popupType");
    checkCodeLacks(qmlDir / "kit" / "DashedFrame.qml", "PathRectangle");

    // qmllint gate must fail on any warning (--max-warnings 0).
    const std::string checkQmlScript = readText(repoRoot() / "scripts" / "check-qml.sh");
    CHECK(checkQmlScript.find("--max-warnings 0") != std::string::npos);

    // Debian packaging runtime deps must ship QtQuick.Shapes for DashedFrame & Shapes glyphs.
    const std::string cmakeText = readText(repoRoot() / "CMakeLists.txt");
    CHECK(cmakeText.find("qml6-module-qtquick-shapes") != std::string::npos);
}

TEST_CASE("Dish.Kit.Face consists of exactly the 3 Linux adapter files",
          "[architecture][qml][face]") {
    const fs::path faceDir = repoRoot() / "src" / "qml" / "kit" / "face";
    REQUIRE(fs::exists(faceDir));
    std::set<std::string> files;
    for (const auto& entry : fs::directory_iterator(faceDir)) {
        if (entry.is_regular_file()) { files.insert(entry.path().filename().string()); }
    }
    CHECK(files == std::set<std::string>{"ButtonFace.qml", "ControlFace.qml", "FocusFace.qml"});
}

TEST_CASE("src/qml/kit carries zero App.* domain references (except KitGallery.qml)",
          "[architecture][qml][kit]") {
    const fs::path kitDir = repoRoot() / "src" / "qml" / "kit";
    REQUIRE(fs::exists(kitDir));
    for (const auto& entry : fs::recursive_directory_iterator(kitDir)) {
        if (!entry.is_regular_file() || entry.path().extension() != ".qml") { continue; }
        if (entry.path().filename() == "KitGallery.qml") { continue; }
        std::ifstream in(entry.path());
        REQUIRE(in.good());
        std::string line;
        int lineNo = 0;
        while (std::getline(in, line)) {
            ++lineNo;
            const auto firstNonWs = line.find_first_not_of(" \t\r");
            if (firstNonWs == std::string::npos) { continue; }
            if (line.compare(firstNonWs, 2, "//") == 0) { continue; }
            INFO("kit file: " << entry.path().string() << ":" << lineNo);
            CHECK(line.find("App.") == std::string::npos);
        }
    }
}

TEST_CASE("Zero lint/compiler suppressions and valid SPDX headers across src/",
          "[architecture][purity]") {
    const fs::path srcDir = repoRoot() / "src";
    REQUIRE(fs::exists(srcDir));
    for (const auto& entry : fs::recursive_directory_iterator(srcDir)) {
        if (!entry.is_regular_file()) { continue; }
        const auto ext = entry.path().extension();
        if (ext != ".h" && ext != ".cpp" && ext != ".qml") { continue; }
        const std::string text = readText(entry.path());
        INFO("source file: " << entry.path().string());
        CHECK(text.find("SPDX-License-Identifier: LGPL-3.0-or-later") != std::string::npos);
        CHECK(text.find("#pragma warning(disable") == std::string::npos);
        CHECK(text.find("#pragma GCC diagnostic ignored") == std::string::npos);
        // PipeWireBridge.h is a pure-C extern "C" ABI header that uses NOLINT
        // solely to suppress C++-only modernize-use-using/performance-enum-size.
        if (entry.path().filename() != "PipeWireBridge.h") {
            CHECK(text.find("NOLINT") == std::string::npos);
        }
    }
}

TEST_CASE("Crash reporting is strictly opt-in and en_XA stays test-only (D-72, D-77)",
          "[architecture][privacy][i18n]") {
    CHECK_FALSE(dish::source::CrashReportingStore::kDefaultEnabled);

    const fs::path xaFixture = repoRoot() / "tests" / "fixtures" / "i18n" / "dish_en_XA.ts";
    CHECK(fs::exists(xaFixture));

    const std::string cmakeText = readText(repoRoot() / "CMakeLists.txt");
    CHECK(cmakeText.find("dish_en_XA") == std::string::npos);
}

TEST_CASE("src/core and src/architecture carry zero Qt headers", "[architecture][core]") {
    const fs::path srcDir = repoRoot() / "src";
    for (const fs::path& dir : {srcDir / "architecture", srcDir / "core"}) {
        REQUIRE(fs::exists(dir));
        for (const auto& entry : fs::recursive_directory_iterator(dir)) {
            if (!entry.is_regular_file()) { continue; }
            const auto ext = entry.path().extension();
            if (ext != ".h" && ext != ".hpp" && ext != ".cpp") { continue; }
            std::ifstream in(entry.path());
            REQUIRE(in.good());
            std::string line;
            int lineNo = 0;
            while (std::getline(in, line)) {
                ++lineNo;
                const auto firstNonWs = line.find_first_not_of(" \t\r");
                if (firstNonWs == std::string::npos || line[firstNonWs] != '#') { continue; }
                INFO("core file: " << entry.path().string() << ":" << lineNo);
                CHECK(line.find("<Q") == std::string::npos);
                CHECK(line.find("<Qt") == std::string::npos);
            }
        }
    }
}

TEST_CASE("src/composer carries zero QVariant, tr(), QtQuick/QtQml, or qml/ includes",
          "[architecture][composer]") {
    const fs::path composerDir = repoRoot() / "src" / "composer";
    REQUIRE(fs::exists(composerDir));
    for (const auto& entry : fs::recursive_directory_iterator(composerDir)) {
        if (!entry.is_regular_file()) { continue; }
        const auto ext = entry.path().extension();
        if (ext != ".h" && ext != ".cpp") { continue; }
        std::ifstream in(entry.path());
        REQUIRE(in.good());
        std::string line;
        int lineNo = 0;
        while (std::getline(in, line)) {
            ++lineNo;
            const auto firstNonWs = line.find_first_not_of(" \t\r");
            if (firstNonWs == std::string::npos) { continue; }
            if (line.compare(firstNonWs, 2, "//") == 0) { continue; }
            const auto commentPos = line.find("//");
            const std::string code =
                commentPos == std::string::npos ? line : line.substr(0, commentPos);
            INFO("composer file: " << entry.path().string() << ":" << lineNo);
            CHECK(code.find("QVariant") == std::string::npos);
            CHECK(code.find("QCoreApplication::translate(") == std::string::npos);
            CHECK(code.find(" tr(") == std::string::npos);
            CHECK(code.find("(tr(") == std::string::npos);
            CHECK(code.find("QtQuick") == std::string::npos);
            CHECK(code.find("QtQml") == std::string::npos);
            CHECK(code.find("QGuiApplication") == std::string::npos);
            CHECK(code.find("QScreen") == std::string::npos);
            CHECK(code.find("\"qml/") == std::string::npos);
        }
    }
}

TEST_CASE("Hot-path subsystems contain zero raw std::mutex, QMutex, or std::condition_variable",
          "[architecture][hotpath][locks]") {
    const fs::path srcDir = repoRoot() / "src";
    const std::vector<fs::path> hotDirs = {
        srcDir / "Input",
        srcDir / "core" / "screen",
        srcDir / "core" / "audio",
        srcDir / "core" / "input",
        srcDir / "core" / "moonlight",
        srcDir / "source" / "audio",
        srcDir / "source" / "screen",
        srcDir / "source" / "usb",
    };
    const std::vector<fs::path> hotFiles = {
        srcDir / "app" / "SlotRouter.h",
        srcDir / "app" / "SlotRouter.cpp",
        srcDir / "Network" / "SatelliteClient.h",
        srcDir / "Network" / "SatelliteClient.cpp",
        srcDir / "source" / "moonlight" / "MoonlightSession.h",
        srcDir / "source" / "moonlight" / "MoonlightSession.cpp",
        srcDir / "source" / "moonlight" / "MoonlightMediaReceiver.h",
        srcDir / "source" / "moonlight" / "MoonlightMediaReceiver.cpp",
        srcDir / "source" / "moonlight" / "MoonlightControlStream.h",
        srcDir / "source" / "moonlight" / "MoonlightControlStream.cpp",
        srcDir / "source" / "input" / "LinuxPointerLock.h",
        srcDir / "source" / "input" / "LinuxPointerLock.cpp",
        srcDir / "qml" / "ScreenVideoItem.h",
        srcDir / "qml" / "ScreenVideoItem.cpp",
    };

    auto inspectFile = [](const fs::path& file) {
        std::ifstream in(file);
        REQUIRE(in.good());
        std::string line;
        int lineNo = 0;
        while (std::getline(in, line)) {
            ++lineNo;
            const auto firstNonWs = line.find_first_not_of(" \t\r");
            if (firstNonWs == std::string::npos) { continue; }
            if (line.compare(firstNonWs, 2, "//") == 0) { continue; }
            INFO("hot-path file: " << file.string() << ":" << lineNo);
            CHECK(line.find("std::mutex") == std::string::npos);
            CHECK(line.find("QMutex") == std::string::npos);
            CHECK(line.find("std::condition_variable") == std::string::npos);
        }
    };

    for (const auto& dir : hotDirs) {
        REQUIRE(fs::exists(dir));
        for (const auto& entry : fs::recursive_directory_iterator(dir)) {
            if (!entry.is_regular_file()) { continue; }
            const auto ext = entry.path().extension();
            if (ext != ".h" && ext != ".cpp") { continue; }
            // AppArtCache is a cold HTTP/disk cover-art cache colocated under source/screen/.
            const auto fname = entry.path().filename().string();
            if (fname == "AppArtCache.h" || fname == "AppArtCache.cpp") { continue; }
            inspectFile(entry.path());
        }
    }
    for (const auto& file : hotFiles) {
        REQUIRE(fs::exists(file));
        inspectFile(file);
    }

    // Verify ScreenVideoItem drives steady-state frames through the wait-free
    // VideoFrameExchange triple buffer rather than per-frame GUI bounces.
    const std::string videoItemCpp = readText(srcDir / "qml" / "ScreenVideoItem.cpp");
    CHECK(videoItemCpp.find("VideoFrameExchange") != std::string::npos);
}

TEST_CASE("Zero em-dashes in user-facing qsTr() QML strings (D-102 copy hygiene)",
          "[architecture][copy]") {
    const fs::path qmlDir = repoRoot() / "src" / "qml";
    REQUIRE(fs::exists(qmlDir));
    const std::string emDash = "\xE2\x80\x94";
    for (const auto& entry : fs::recursive_directory_iterator(qmlDir)) {
        if (!entry.is_regular_file() || entry.path().extension() != ".qml") { continue; }
        std::ifstream in(entry.path());
        REQUIRE(in.good());
        std::string line;
        int lineNo = 0;
        while (std::getline(in, line)) {
            ++lineNo;
            const auto firstNonWs = line.find_first_not_of(" \t\r");
            if (firstNonWs == std::string::npos) { continue; }
            if (line.compare(firstNonWs, 2, "//") == 0) { continue; }
            const auto commentPos = line.find("//");
            const std::string codePart =
                commentPos == std::string::npos ? line : line.substr(0, commentPos);
            if (codePart.find("qsTr(") == std::string::npos) { continue; }
            INFO("QML file: " << entry.path().string() << ":" << lineNo);
            CHECK(codePart.find(emDash) == std::string::npos);
        }
    }
}
