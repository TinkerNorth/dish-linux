cmake_minimum_required(VERSION 3.21)
project(Dish
    VERSION 2.9.0
    DESCRIPTION "Dish Linux client for the Satellite gamepad-over-LAN protocol"
    # C for the vendored ENet fork (third_party/enet), the transport under the
    # Moonlight-host control stream.
    LANGUAGES C CXX)

# --------------------------------------------------------------------------
# Global build settings
# --------------------------------------------------------------------------
# C++20: a variadic macro invoked with no variadic arguments is standard
# (P0306), which is exactly what Qt's streaming qC* logging form does; under
# C++17 -Wpedantic reported it and the build carried a -Wno- flag for it.
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Hide internal symbols by default so ELF .dynsym stays minimal and LTO /
# --gc-sections can strip dead code and inline across translation units.
set(CMAKE_C_VISIBILITY_PRESET hidden)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(DISH_BUILD_TESTS    "Build the Dish test suite"            ON)
option(DISH_ENABLE_WARNINGS "Treat compiler warnings as errors"   ON)
option(DISH_ENABLE_LTO     "Enable LTO/IPO for Release and RelWithDebInfo builds" ON)
# Distro .deb/.rpm and Flatpak builds default OFF so qmlcachegen emits portable
# bytecode that depends on Qt's public ABI only (Flatpak links dynamically
# against the mutable org.kde.Platform runtime). Self-contained AppImage builds
# bundle their own immutable Qt and turn this ON for full QML-to-C++ AOT.
option(DISH_QML_AOT_CPP    "Compile QML bindings to C++ via qmlcachegen"          OFF)
option(DISH_REQUIRE_TRANSLATIONS
    "Fail configuration when Qt Linguist tools are missing"       OFF)
set(DISH_SANITIZER "" CACHE STRING
    "Sanitizer to build with: address+undefined, thread, or empty")
# A measurement build, configured in its own build directory: every
# TrackedMutex counts its use per lock and thread role. The release preset
# never sets it, so the shipped binary has plain mutexes.
option(DISH_LOCK_STATS "Count tracked-lock use per lock and thread role" OFF)
option(DISH_BUILD_BENCH "Build the input-path latency bench (tools/bench)" OFF)
option(DISH_USE_FFMPEG "Enable LGPL FFmpeg (libavcodec + libavutil) video decoding" ON)
option(DISH_USE_OPENH264 "Enable Cisco OpenH264 (BSD-2-Clause) software H.264 decoding" OFF)

# udev scans only /etc/udev/rules.d, /run/udev/rules.d and (/usr)/lib/udev/rules.d.
# NOT ${CMAKE_INSTALL_SYSCONFDIR}: the relative form stays "etc" even where
# GNUInstallDirs maps the FULL form to /etc, so a DESTINATION built from it
# lands in /usr/etc/udev/rules.d under the usual -DCMAKE_INSTALL_PREFIX=/usr.
# Not CMAKE_INSTALL_LIBDIR either — Debian multiarch turns that into
# lib/x86_64-linux-gnu, which udev does not scan.
#
# The default has to depend on the prefix, because a RELATIVE path is only
# correct under the packaging prefix. "lib/udev/rules.d" resolves to
# /usr/lib/udev/rules.d under -DCMAKE_INSTALL_PREFIX=/usr, which is what the .deb
# and .rpm build with and what udev scans. Under CMake's DEFAULT prefix it
# resolves to /usr/local/lib/udev/rules.d, which udev does not scan — so a plain
# `sudo cmake --install` silently laid the rule down somewhere inert and every
# USB-direct claim failed PermissionDenied afterwards.
#
# Off the packaging prefix, use the one directory that is correct from any
# prefix: /etc/udev/rules.d, absolute so it is not joined onto the prefix again.
# It is also the path README tells people to install the rule into by hand.
if(CMAKE_INSTALL_PREFIX STREQUAL "/usr")
    set(_dish_udev_rules_default "lib/udev/rules.d")
else()
    set(_dish_udev_rules_default "/etc/udev/rules.d")
endif()
set(DISH_UDEV_RULES_DIR "${_dish_udev_rules_default}" CACHE STRING
    "Directory the hidraw udev rule is installed into; a relative path is joined onto the prefix")
# A Flatpak cannot own a host rules directory and an AppImage installs nothing
# outside itself; both turn this off and degrade to the SDL path.
option(DISH_INSTALL_UDEV_RULES "Install the hidraw udev rule" ON)

if(DISH_ENABLE_LTO AND DISH_SANITIZER STREQUAL ""
   AND CMAKE_BUILD_TYPE MATCHES "^(Release|RelWithDebInfo)$")
    include(CheckIPOSupported)
    check_ipo_supported(RESULT _ipo_supported OUTPUT _ipo_error)
    if(_ipo_supported)
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)
        # CMake emits plain `-flto` for GCC, which runs LTRANS single-threaded.
        # `-flto=auto` (GCC 10+) distributes LTO codegen across available cores
        # without changing the resulting optimization.
        if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
            set(CMAKE_C_COMPILE_OPTIONS_IPO "-flto=auto" "-fno-fat-lto-objects")
        endif()
        if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
            set(CMAKE_CXX_COMPILE_OPTIONS_IPO "-flto=auto" "-fno-fat-lto-objects")
        endif()
    endif()
endif()

# Global rather than per-target: a sanitizer that instruments only some
# translation units reports the other half as false positives.
if(DISH_SANITIZER AND CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    string(REPLACE "+" "," _dish_san "${DISH_SANITIZER}")
    add_compile_options(-fsanitize=${_dish_san} -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=${_dish_san})
endif()

# --------------------------------------------------------------------------
# Common warning flags. Two targets:
#   * dish_warnings  — the lint set, applied everywhere (including tests).
#   * dish_strict    — adds -Werror, applied only to first-party code so
#                      Catch2's headers don't fail the build under -Werror.
# --------------------------------------------------------------------------
add_library(dish_warnings INTERFACE)
add_library(dish_strict   INTERFACE)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(dish_warnings INTERFACE
        -Wall -Wextra -Wpedantic
        -Wshadow -Wnon-virtual-dtor -Wold-style-cast
        -Wcast-align -Wunused -Woverloaded-virtual
        -Wconversion -Wsign-conversion -Wnull-dereference
        -Wdouble-promotion -Wformat=2)
    if(DISH_ENABLE_WARNINGS)
        target_compile_options(dish_strict INTERFACE -Werror)
    endif()
endif()

# --------------------------------------------------------------------------
# Hardening. Spelled out rather than inherited from the distro's GCC specs:
# Ubuntu patches PIE, partial RELRO, -fstack-protector-strong and
# _FORTIFY_SOURCE into its defaults, so a runner build looks hardened by
# accident while the same source on Arch or a from-source toolchain ships none
# of it. Full RELRO and a non-executable stack are nobody's default.
# --------------------------------------------------------------------------
add_library(dish_hardened INTERFACE)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(dish_hardened INTERFACE
        -fstack-protector-strong
        # _FORTIFY_SOURCE needs an optimising build; at -O0 it is a warning,
        # and a sanitizer run interposes the checked libc calls itself.
        # Undefined before defined: Ubuntu's specs bake in =2, and redefining
        # to a different value is a warning -Werror turns fatal on any
        # toolchain whose built-in has not moved to =3 (jammy's gcc-11).
        $<$<AND:$<NOT:$<CONFIG:Debug>>,$<STREQUAL:${DISH_SANITIZER},>>:-U_FORTIFY_SOURCE>
        $<$<AND:$<NOT:$<CONFIG:Debug>>,$<STREQUAL:${DISH_SANITIZER},>>:-D_FORTIFY_SOURCE=3>)
    target_link_options(dish_hardened INTERFACE
        -Wl,-z,relro -Wl,-z,now -Wl,-z,noexecstack)
endif()
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# Dead-code elimination for Release and RelWithDebInfo builds (non-sanitizer):
# place each function and data object in its own section so the linker can drop
# unreachable code paths and reduce binary/page footprint.
add_library(dish_optimized INTERFACE)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(dish_optimized INTERFACE
        $<$<AND:$<OR:$<CONFIG:Release>,$<CONFIG:RelWithDebInfo>>,$<STREQUAL:${DISH_SANITIZER},>>:-ffunction-sections>
        $<$<AND:$<OR:$<CONFIG:Release>,$<CONFIG:RelWithDebInfo>>,$<STREQUAL:${DISH_SANITIZER},>>:-fdata-sections>)
    target_link_options(dish_optimized INTERFACE
        $<$<AND:$<OR:$<CONFIG:Release>,$<CONFIG:RelWithDebInfo>>,$<STREQUAL:${DISH_SANITIZER},>>:-Wl,--gc-sections>)
endif()

# --------------------------------------------------------------------------
# Dependencies
# --------------------------------------------------------------------------
find_package(Threads REQUIRED)
find_package(Qt6 6.7 REQUIRED COMPONENTS Core Gui Network DBus Svg Quick Qml QuickControls2 Concurrent)
qt_standard_project_setup(REQUIRES 6.7)
# Optional: without qttools the .ts → .qm step is skipped and every qsTr()
# falls back to its English source string, which still builds a working app.
# Optional GuiPrivate (QRhi private headers, present in aqt Qt 6.12, Flatpak
# KDE SDK, AppImage, and distros with qt6-base-private-dev) enables persistent
# QRhiTexture uploads on non-OpenGL RHI (Vulkan) without breaking minimal
# distro .deb/.rpm builds.
set(QT_NO_PRIVATE_MODULE_WARNING ON)
find_package(Qt6 6.7 QUIET OPTIONAL_COMPONENTS LinguistTools GuiPrivate)

find_package(PkgConfig REQUIRED)
pkg_check_modules(SODIUM REQUIRED IMPORTED_TARGET libsodium)
# 2.24: SDLGamepadBridge reads SDL_GameControllerPath. THIRD_PARTY.md and
# licenses.json state the same floor (scripts/check-version-consistency.sh).
pkg_check_modules(SDL2   REQUIRED IMPORTED_TARGET sdl2>=2.24)
# Controller audio (source/audio/OpusAudioCodec): the reference Opus codec,
# found the same pkg-config way as the two above — every distro ships opus.pc.
pkg_check_modules(OPUS   REQUIRED IMPORTED_TARGET opus)
# OpenSSL's libcrypto backs the Moonlight-host pairing (AES-128, RSA, self-
# signed X.509) and the control-stream AES-GCM, none of which libsodium offers.
# Only libcrypto is used; the TLS client itself is Qt Network's.
find_package(OpenSSL REQUIRED)

# Optional LGPL FFmpeg (libavcodec + libavutil) for Protocol 6 hardware &
# software screen video decoding (.deb/.rpm/Flatpak default ON; AppImage turns
# this OFF and uses runtime-dlopen GStreamer HW decode + bundled OpenH264).
set(DISH_HAS_FFMPEG OFF)
if(DISH_USE_FFMPEG)
    pkg_check_modules(AVCODEC QUIET IMPORTED_TARGET libavcodec)
    pkg_check_modules(AVUTIL  QUIET IMPORTED_TARGET libavutil)
    if(AVCODEC_FOUND AND AVUTIL_FOUND)
        set(DISH_HAS_FFMPEG ON)
        message(STATUS "dish: LGPL FFmpeg video decode enabled (libavcodec ${AVCODEC_VERSION}, libavutil ${AVUTIL_VERSION})")
    else()
        message(STATUS "dish: libavcodec/libavutil not found — FFmpeg video decode disabled")
    endif()
else()
    message(STATUS "dish: DISH_USE_FFMPEG=OFF — using runtime-dlopen GStreamer HW + OpenH264 path")
endif()

# Optional Cisco OpenH264 (BSD-2-Clause) software H.264 decoder (AppImage).
set(DISH_HAS_OPENH264 OFF)
if(DISH_USE_OPENH264)
    pkg_check_modules(OPENH264 REQUIRED IMPORTED_TARGET openh264)
    set(DISH_HAS_OPENH264 ON)
    message(STATUS "dish: OpenH264 software H.264 decode enabled (openh264 ${OPENH264_VERSION})")
endif()

# Optional PipeWire headers for zero-link-dependency runtime dlopen() 5 ms
# screen audio playback (falls back seamlessly to SDL2 callback mode).
pkg_check_modules(PIPEWIRE QUIET IMPORTED_TARGET libpipewire-0.3)

# The vendored ENet fork (MIT), the transport Moonlight hosts speak on the
# control stream. See THIRD_PARTY.md.
add_subdirectory(third_party/enet)

# Pure C bridge for PipeWire runtime dlopen() (compiled with C warnings only,
# zero link-time dependency on libpipewire-0.3.so.0). Always compiled as a tiny
# static C library so pure-C helpers (dish_pw_is_headphone_hint) link on every
# build while PipeWire header-dependent paths remain gated on PIPEWIRE_FOUND.
add_library(dish_pw_bridge STATIC
    src/source/screen/pipewire/PipeWireBridge.h
    src/source/screen/pipewire/PipeWireBridge.c)
target_include_directories(dish_pw_bridge PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(dish_pw_bridge PRIVATE -Wall -Wextra)
    if(DISH_ENABLE_WARNINGS)
        target_compile_options(dish_pw_bridge PRIVATE -Werror)
    endif()
endif()
if(PIPEWIRE_FOUND)
    target_compile_definitions(dish_pw_bridge PUBLIC DISH_HAS_PIPEWIRE_HEADERS=1)
    target_include_directories(dish_pw_bridge SYSTEM PRIVATE ${PIPEWIRE_INCLUDE_DIRS})
    target_link_libraries(dish_pw_bridge PRIVATE ${CMAKE_DL_LIBS} Threads::Threads dish_hardened dish_optimized)
    message(STATUS "dish: PipeWire runtime-dlopen 5 ms audio bridge enabled (headers ${PIPEWIRE_VERSION})")
else()
    target_link_libraries(dish_pw_bridge PRIVATE dish_hardened dish_optimized)
endif()


# --------------------------------------------------------------------------
# Core library: everything except main.cpp and the QML entry point, so the
# tests can link it.
# --------------------------------------------------------------------------
set(DISH_CORE_SOURCES
    src/architecture/Observable.h
    src/architecture/Combiner.h
    src/architecture/Composer.h
    src/architecture/StateSource.h
    src/architecture/Controller.h
    src/architecture/Repository.h
    src/core/AsyncState.h
    src/core/thread/TrackedMutex.h
    src/core/wire/SessionCrypto.h
    src/core/wire/SessionCrypto.cpp
    src/core/wire/HttpFraming.h
    src/core/wire/HttpFraming.cpp
    # Moonlight (Sunshine/Apollo/Wolf) host protocol: the Qt-free core.
    src/core/moonlight/MoonlightProtocol.h
    src/core/moonlight/MoonlightWire.h
    src/core/moonlight/MoonlightWire.cpp
    src/core/moonlight/MoonlightControlCipher.h
    src/core/moonlight/MoonlightControlCipher.cpp
    src/core/moonlight/MoonlightPairingCrypto.h
    src/core/moonlight/MoonlightPairingCrypto.cpp
    src/core/moonlight/MoonlightPairing.h
    src/core/moonlight/MoonlightPairing.cpp
    src/core/moonlight/MoonlightXml.h
    src/core/moonlight/MoonlightXml.cpp
    src/core/moonlight/MoonlightRtsp.h
    src/core/moonlight/MoonlightRtsp.cpp
    src/core/moonlight/MoonlightSessionMachine.h
    src/core/moonlight/MoonlightPadSlots.h
    src/core/moonlight/MoonlightSessionUi.h
    src/core/moonlight/MoonlightButtonMap.h
    src/core/moonlight/MoonlightRtp.h
    src/core/moonlight/MoonlightRtp.cpp
    src/core/moonlight/PunktfunkTransportAdapter.h
    # Protocol 6 screen, sound and apps: pure Qt-free C++20 media core.
    src/core/screen/Secret.h
    src/core/screen/Gf256.h
    src/core/screen/Gf256.cpp
    src/core/screen/ShardPlan.h
    src/core/screen/ScreenWire.h
    src/core/screen/ScreenWire.cpp
    src/core/screen/ShardRebuild.h
    src/core/screen/ShardRebuild.cpp
    src/core/screen/ReplayWindow.h
    src/core/screen/MediaCrypto.h
    src/core/screen/MediaCrypto.cpp
    src/core/screen/ViewerIdentity.h
    src/core/screen/ViewerIdentity.cpp
    src/core/screen/WindowedMinimum.h
    src/core/screen/DecoderLoad.h
    src/core/screen/FrameStore.h
    src/core/screen/FrameStore.cpp
    src/core/screen/StreamClock.h
    src/core/screen/BulkSpscRing.h
    src/core/screen/ViewerLink.h
    src/core/screen/LaneReceiver.h
    src/core/screen/LaneReceiver.cpp
    src/core/screen/PlaybackBuffer.h
    src/core/screen/SoundDecoder.h
    src/core/screen/SoundDecoder.cpp
    src/core/screen/HdrColorMath.h
    src/core/screen/ScreenTelemetry.h
    src/core/screen/ScreenDecisions.h
    src/core/screen/StreamQuickSettings.h
    src/core/screen/AppLibraryLogic.h
    src/core/library/FallbackArt.h
    src/core/steam/SteamShortcutVdf.h
    src/core/steam/SteamShortcutVdf.cpp
    src/core/net/WakeOnLan.h
    src/core/net/WakeOnLan.cpp
    src/core/model/Protocol.h
    src/core/model/IdentityKey.h
    src/core/net/Tofu.h
    src/core/net/Tofu.cpp
    src/core/net/IpLiterals.h
    src/core/net/IpLiterals.cpp
    src/core/net/CustomConnectionParse.h
    src/core/update/UpdateVersion.h
    src/core/update/UpdateVersion.cpp
    src/core/update/UpdateManifest.h
    src/core/update/UpdateManifest.cpp
    # The fleet's controller database (dish-website docs/controller-db.md): the records, the
    # index, the strings fallback and every decision over them in core; the Qt JSON reader, the
    # store and the network gateway at the source edge; the check's sequencing in composer.
    src/core/controllerdb/ControllerRecord.h
    src/core/controllerdb/Vocabulary.h
    src/core/controllerdb/ControllerCatalog.h
    src/core/controllerdb/ControllerCatalog.cpp
    src/core/controllerdb/DirectModel.h
    src/core/controllerdb/ExpectCheck.h
    src/core/controllerdb/IssueMatch.h
    src/core/controllerdb/DbFetch.h
    src/core/controllerdb/AttachedRecords.h
    # The model each pad is pinned to at attach, and the resolver the composition root swaps.
    src/core/controllerdb/PadModel.h
    src/core/controllerdb/PadModel.cpp
    src/source/controllerdb/ControllerDbJson.h
    src/source/controllerdb/ControllerDbJson.cpp
    src/source/controllerdb/ControllerDbStore.h
    src/source/controllerdb/ControllerDbStore.cpp
    src/source/controllerdb/ControllerDbGateway.h
    src/source/controllerdb/ControllerDbGateway.cpp
    src/source/store/ControllerDbPreferenceStore.h
    src/composer/ControllerDbCoordinator.h
    src/composer/ControllerDbCoordinator.cpp
    # The bundled copy, :/controllers/v1, in dish_core beside the store that reads it.
    resources/controllerdb.qrc
    # Diagnostics at every level and the bundle by email (docs/diagnostics-bundle.md): the
    # write verdict, the test outcomes, the mail decisions and the JSON writer in core, the
    # bundle builder in composer, the xdg-email hand-off and the machine's identity at the system
    # edge.
    src/core/diagnostics/WriteVerdict.h
    # A pad's hardware from its descriptors, the capture of its reports at rest, the measured
    # usbHost and Bluetooth link; the sysfs readers at the USB edge.
    src/core/diagnostics/UsbDescriptors.h
    src/core/diagnostics/UsbDescriptors.cpp
    src/core/diagnostics/ReportCapture.h
    src/core/diagnostics/ReportCapture.cpp
    src/core/diagnostics/UsbHost.h
    src/core/input/BluetoothServices.h
    src/source/usb/UsbSysfs.h
    src/source/usb/UsbSysfs.cpp
    src/core/diagnostics/PadTestOutcomes.h
    src/core/diagnostics/MailHandoff.h
    src/core/diagnostics/HostIdentity.h
    src/core/diagnostics/Json.h
    src/core/diagnostics/Json.cpp
    src/source/store/PadTestOutcomeStore.h
    src/composer/DiagnosticsBundle.h
    src/composer/DiagnosticsBundle.cpp
    src/source/system/MachineIdentity.h
    src/source/system/MachineIdentity.cpp
    src/source/system/DiagnosticsHandoff.h
    src/source/system/DiagnosticsHandoff.cpp
    # The support report's second cut (docs/diagnostics-bundle.md, "Second cut"): the report's
    # category, the host-snapshot decisions, the wire and lane counters and the PC's power and
    # thermal facts in core, the snapshot collector in composer, the snapshot route's reader and the
    # sysfs power and thermal read at the source edge.
    src/core/diagnostics/ReportForm.h
    src/core/diagnostics/HostSnapshot.h
    src/core/diagnostics/WireCounters.h
    src/core/diagnostics/PadLanes.h
    src/core/diagnostics/DeviceFacts.h
    src/composer/HostSnapshotCollector.h
    src/composer/HostSnapshotCollector.cpp
    src/source/http/ConnectionSnapshotGateway.h
    src/source/http/ConnectionSnapshotGateway.cpp
    src/source/system/PowerStatus.h
    src/source/system/PowerStatus.cpp
    src/core/reducer/RestOutcome.h
    src/core/reducer/Backoff.h
    src/core/reducer/BackgroundMode.h
    src/core/reducer/DeepLink.h
    src/core/reducer/KeepAwake.h
    src/core/reducer/Reconcile.h
    src/core/reducer/CloseNotify.h
    src/core/reducer/PathChoice.h
    src/core/reducer/DirectClaimFailure.h
    src/core/reducer/UsbPollRate.h
    src/core/reducer/PollRateSampler.h
    src/core/reducer/UsbPathMachine.h
    src/core/reducer/UsbPathMachine.cpp
    src/core/reducer/DirectPadKey.h
    src/core/reducer/SlotIdentity.h
    src/core/reducer/UsbTwinDedup.h
    src/core/reducer/HostDedup.h
    src/core/reducer/SatelliteLinkState.h
    src/core/reducer/SleepCycle.h
    src/core/reducer/TrayPresentation.h
    src/core/reducer/ConnectionRows.h
    src/core/reducer/CarriedPads.h
    src/core/reducer/LateSlotConverge.h
    src/core/reducer/ResendPacer.h
    src/core/reducer/BindingPresence.h
    src/core/reducer/PickerVisibility.h
    src/core/reducer/FoundVisibility.h
    src/core/reducer/ForegroundDiscovery.h
    src/core/reducer/LinuxPlatformPolicy.h
    src/core/reducer/HandheldEnvironment.h
    src/core/reducer/RumbleRouting.h
    src/core/reducer/BatteryRouting.h
    src/core/reducer/BatteryUi.h
    src/core/reducer/TouchpadRouting.h
    src/core/reducer/TouchpadModeResolve.h
    src/core/reducer/InputRateTracker.h
    src/core/reducer/MotionIndicatorState.h
    src/core/reducer/LatencyWindow.h
    # The Diagnostics page: the session's own account of itself, the flight
    # recorder's diff, and the input inspector's readout and stick tests.
    src/core/reducer/SessionDiagnostics.h
    src/core/reducer/DiagnosticsLog.h
    src/core/input/InputReadout.h
    src/core/input/StickHealth.h
    src/core/reducer/FeedbackBench.h
    src/core/reducer/BenchItems.h
    src/core/reducer/BenchSteps.h
    src/core/reducer/BenchSurfaces.h
    src/core/reducer/BenchRuns.h
    src/core/audio/BenchAudio.h
    src/core/reducer/CapabilitySolver.h
    src/core/reducer/CapabilitySolver.cpp
    src/core/reducer/HostAudioVerdict.h
    # Controller audio: the reorder window, the pure codec seam, the
    # pad-to-endpoint matcher and the engine rules in core; the libopus link,
    # the SDL device gateway and the engines at the source edge with the other
    # third-party-facing code.
    src/core/audio/AudioJitter.h
    src/core/audio/AudioCodec.h
    src/core/audio/PadAudioMatcher.h
    src/core/audio/AudioEnginePolicy.h
    src/source/audio/OpusAudioCodec.h
    src/source/audio/OpusAudioCodec.cpp
    src/source/audio/AudioDeviceGateway.h
    src/source/audio/SdlAudioGateway.h
    src/source/audio/SdlAudioGateway.cpp
    src/source/audio/MicCaptureEngine.h
    src/source/audio/MicCaptureEngine.cpp
    src/source/audio/SpeakerPlayoutEngine.h
    src/source/audio/SpeakerPlayoutEngine.cpp
    src/core/reducer/ApplyBindingMachine.h
    src/core/reducer/CatalogFeatureGate.h
    src/core/reducer/CatalogPrewarm.h
    src/core/reducer/ConfigBlocker.h
    src/core/reducer/EmulateSeed.h
    src/core/reducer/PairingMachine.h
    src/core/reducer/ReversePairing.h
    src/core/reducer/SatelliteSessionMachine.h
    src/core/reducer/SlotPathFields.h
    src/core/reducer/UpdateMachine.h
    src/core/reducer/UpdateMachine.cpp
    src/core/catalog/BundledCatalog.h
    src/core/catalog/LegacyCatalogTranslator.h
    src/core/input/GamepadButtonLayouts.h
    src/core/input/DesktopInputMap.h
    src/core/input/VirtualMouseController.h
    src/core/input/CaptureMode.h
    src/core/input/Deadzones.h
    src/core/input/PhysicalMotionSource.h
    # The hidraw bus lookup behind the Bluetooth-vs-USB question.
    src/core/input/HidTransport.h
    src/core/input/PumpPacing.h
    src/core/input/DirtySet.h
    src/Input/TouchGate.h
    src/core/thread/GraceEpoch.h
    src/core/thread/MpscQueue.h
    src/core/thread/WorkerWake.h
    src/core/input/OutputMailbox.h
    src/core/input/OutputCadence.h
    src/core/thread/LatestValue.h
    src/core/thread/Seqlock.h
    src/core/thread/SpscRing.h
    # Byte layouts mirrored 1:1 from dish-android's usb_parsers.cpp /
    # usb_hid_descriptor.cpp; keep the two in step when either side gains a
    # model.
    src/core/input/UsbReportParsers.h
    src/core/input/UsbHidLayout.h
    src/Util/AtomicCounter.h
    src/Util/Hex.h
    src/Util/Hex.cpp
    src/Util/Endian.h
    src/Util/HostBattery.h
    src/Util/HostBattery.cpp
    src/Util/UnixSignalWatcher.h
    src/Util/UnixSignalWatcher.cpp
    # In dish_core so test_translations exercises the real locale-fallback path
    # rather than a copy of it.
    src/Util/Localization.h
    src/Util/Localization.cpp
    src/Models/Models.h
    src/Models/Models.cpp
    src/Models/ScreenModels.h
    src/Models/ScreenModels.cpp
    src/Network/SatelliteClient.h
    src/Network/SatelliteClient.cpp
    src/Network/PairingOutcome.h
    src/Network/PairingOutcome.cpp
    src/Network/HTTPClient.h
    src/Network/HTTPClient.cpp
    src/Network/ClientReaper.h
    src/Network/ClientReaper.cpp
    src/Network/WifiConnection.h
    src/Network/WifiConnection.cpp
    src/Network/WifiConnectionManager.h
    src/Network/WifiConnectionManager.cpp
    src/Network/ConnectionHub.h
    src/Network/ConnectionHub.cpp
    src/Network/ConnectionStore.h
    src/Network/ConnectionStore.cpp
    src/source/connection/LANDiscovery.h
    src/source/connection/LANDiscovery.cpp
    src/source/connection/MdnsDiscovery.h
    src/source/connection/MdnsDiscovery.cpp
    src/source/connection/MdnsScan.cpp
    src/source/connection/DiscoveryGateway.h
    src/source/connection/DiscoveryGateway.cpp
    src/source/connection/ParallelHostProbe.h
    src/source/connection/ParallelHostProbe.cpp
    src/source/connection/WakeOnLanSender.h
    src/source/connection/WakeOnLanSender.cpp
    # Moonlight-host IO edge: HTTP/RTSP/ENet transports, discovery, pairing,
    # the session coordinator and the subsystem manager.
    src/source/moonlight/MoonlightLog.h
    src/source/moonlight/MoonlightLog.cpp
    src/source/moonlight/MoonlightHttp.h
    src/source/moonlight/MoonlightHttp.cpp
    src/source/moonlight/MoonlightRtspClient.h
    src/source/moonlight/MoonlightRtspClient.cpp
    src/source/moonlight/MoonlightControlStream.h
    src/source/moonlight/MoonlightControlStream.cpp
    src/source/moonlight/MoonlightMediaReceiver.h
    src/source/moonlight/MoonlightMediaReceiver.cpp
    src/source/moonlight/MoonlightDiscovery.h
    src/source/moonlight/MoonlightDiscovery.cpp
    src/source/moonlight/MoonlightPairingFlow.h
    src/source/moonlight/MoonlightPairingFlow.cpp
    src/source/moonlight/MoonlightSession.h
    src/source/moonlight/MoonlightSession.cpp
    src/source/moonlight/MoonlightManager.h
    src/source/moonlight/MoonlightManager.cpp
    # The HTTP/1.1 transport both REST clients ride: one socket per call, on
    # the caller's thread.
    src/source/http/HttpExchange.h
    src/source/http/HttpExchange.cpp
    src/source/http/SatelliteTlsVerifier.h
    src/source/http/SatelliteTlsVerifier.cpp
    # An ETag cache over HTTPClient::getCatalog, not a durable Repository,
    # despite the name.
    src/source/http/SatelliteCatalogRepository.h
    src/source/http/SatelliteCatalogRepository.cpp
    src/source/store/ControllerTypeStore.h
    src/source/store/ControllerTypeStore.cpp
    src/source/store/MotionEnabledStore.h
    src/source/store/MotionEnabledStore.cpp
    src/source/store/RumbleEnabledStore.h
    src/source/store/RumbleEnabledStore.cpp
    src/source/store/SlotSwitches.h
    src/source/store/SlotSwitches.cpp
    src/source/store/AudioEnabledStore.h
    src/source/store/AudioEnabledStore.cpp
    src/source/store/MicMuteStore.h
    src/source/store/MicMuteStore.cpp
    src/source/store/SatelliteMotionBackendStatusStore.h
    src/source/store/SatelliteMotionBackendStatusStore.cpp
    src/source/store/UsbPathPreferenceStore.h
    src/source/store/UsbPathPreferenceStore.cpp
    # Keyed under "joystick_remaps", deliberately disjoint from the
    # "usb_path_choices" key above.
    src/source/store/JoystickRemapStore.h
    src/source/store/JoystickRemapStore.cpp
    src/source/store/OnboardingPreferenceStore.h
    src/source/store/OnboardingPreferenceStore.cpp
    src/source/store/ThemePreferenceStore.h
    src/source/store/ThemePreferenceStore.cpp
    src/source/store/CrashReportingStore.h
    src/source/store/CrashReportingStore.cpp
    src/source/store/TouchpadModeStore.h
    src/source/store/UiPreferenceStore.h
    src/source/store/StreamQuickSettingsStore.h
    src/source/store/BackgroundPreferenceStore.h
    src/source/store/KeepAwakePreferenceStore.h
    src/source/store/UpdatePreferenceStore.h
    # xpad publishes no hidraw node for Xbox pads, so this path serves
    # DualSense/DS4/Switch Pro/8BitDo and Xbox pads stay on SDL.
    src/source/usb/UsbDeviceGateway.h
    src/source/usb/HidrawGateway.h
    src/source/usb/HidrawGateway.cpp
    src/source/usb/UsbGamepadManager.h
    src/source/usb/UsbGamepadManager.cpp
    src/source/usb/HidReportWriter.h
    src/source/usb/HidReportWriter.cpp
    src/source/usb/OutputWorker.h
    src/source/usb/OutputWorker.cpp
    src/source/notification/EventChannel.h
    src/source/notification/DishNotifications.h
    src/source/notification/DishNotifications.cpp
    src/source/notification/DesktopNotifier.h
    src/source/notification/DesktopNotifier.cpp
    # Protocol 6 screen & sound streaming IO edge: raw POSIX UDP media socket,
    # all-GPU LGPL FFmpeg decoder, wait-free triple-buffered frame exchange,
    # 5 ms PipeWire/SDL2 audio output, sound-alone MPRIS2, and coordinator.
    src/source/screen/ScreenMediaSocket.h
    src/source/screen/ScreenMediaSocket.cpp
    src/source/screen/ScreenMediaReceiver.h
    src/source/screen/ScreenMediaReceiver.cpp
    src/source/screen/VideoFrameSurface.h
    src/source/screen/GStreamerHwDecoder.h
    src/source/screen/GStreamerHwDecoder.cpp
    src/source/screen/ScreenVideoDecoder.h
    src/source/screen/ScreenVideoDecoder.cpp
    src/source/screen/WaylandVideoHints.h
    src/source/screen/WaylandVideoHints.cpp
    src/source/screen/ScreenAudioOutput.h
    src/source/screen/ScreenAudioOutput.cpp
    src/source/screen/ScreenMpris.h
    src/source/screen/ScreenMpris.cpp
    src/source/screen/AppArtCache.h
    src/source/screen/AppArtCache.cpp
    src/source/inputrate/SlotInputRates.h
    src/source/input/ControllerActivitySource.h
    src/source/input/GamepadNavBridge.h
    src/source/input/GamepadNavBridge.cpp
    src/source/input/LinuxPointerLock.h
    src/source/input/LinuxPointerLock.cpp
    src/source/inputrate/InputRateStore.h
    src/source/inputrate/InputRateStore.cpp
    src/source/system/BackgroundPortal.h
    src/source/system/BackgroundPortal.cpp
    src/source/system/BluetoothRadioProbe.h
    src/source/system/BluetoothRadioProbe.cpp
    src/core/reducer/BluetoothRadioState.h
    src/source/system/BluetoothLinkReader.h
    src/source/system/BluetoothLinkReader.cpp
    src/source/system/SecretServiceStore.h
    src/source/system/SingleInstance.h
    src/source/system/SingleInstance.cpp
    src/source/system/SleepMonitor.h
    src/source/system/WakeInhibitor.h
    src/source/system/WindowActivator.h
    src/source/system/WindowActivator.cpp
    src/source/system/SecretServiceStore.cpp
    src/source/system/SleepMonitor.cpp
    src/source/system/WakeInhibitor.cpp
    src/source/system/ThreadPriority.h
    src/source/system/ThreadPriority.cpp
    src/source/system/SteamShortcutInstaller.h
    src/source/system/SteamShortcutInstaller.cpp
    src/source/tray/TrayIcon.h
    src/source/tray/SniIcon.h
    src/source/tray/SniIcon.cpp
    src/source/tray/StatusNotifierTrayIcon.h
    src/source/tray/StatusNotifierTrayIcon.cpp
    # The tray's IconPixmap PNGs ride dish_core so DishTests and the exe both
    # carry them; SniIcon.cpp's Q_INIT_RESOURCE keeps the archive member alive.
    resources/tray.qrc
    # Update checking. In dish_core (not the exe) because the tests link this
    # library, not the exe.
    src/update/UpdatePorts.h
    src/update/HttpGateways.h
    src/update/HttpGateways.cpp
    src/update/UpdateChecker.h
    src/update/UpdateChecker.cpp
    src/UI/CrashReport.h
    src/repository/AppSettings.h
    src/repository/SettingsKeys.h
    src/repository/RememberedWifiEq.h
    src/repository/SatellitePinRepository.h
    src/repository/SatellitePinRepository.cpp
    src/repository/SatelliteSharedKeyRepository.h
    src/repository/SatelliteSharedKeyRepository.cpp
    src/repository/RememberedSatelliteRepository.h
    src/repository/RememberedSatelliteRepository.cpp
    src/repository/RememberedScreenGrantRepository.h
    src/repository/RememberedScreenGrantRepository.cpp
    src/repository/MoonlightIdentityRepository.h
    src/repository/MoonlightIdentityRepository.cpp
    src/repository/MoonlightHostRepository.h
    src/repository/MoonlightHostRepository.cpp
    src/repository/ConnectionStore.h
    src/UI/CrashReport.cpp
    src/repository/AppSettings.cpp
    src/repository/ConnectionStore.cpp
    src/repository/DeadzoneRepository.h
    src/repository/DeadzoneRepository.cpp
    src/repository/MotionPreferenceRepository.h
    src/repository/MotionPreferenceRepository.cpp
    src/repository/RumblePreferenceRepository.h
    src/repository/RumblePreferenceRepository.cpp
    src/repository/AudioPreferenceRepository.h
    src/repository/AudioPreferenceRepository.cpp
    src/repository/TouchpadModeRepository.h
    src/composer/ConnectionsComposer.h
    src/composer/ConnectionsComposer.cpp
    src/composer/ConnectionCoordinator.h
    src/composer/ConnectionCoordinator.cpp
    src/composer/BackgroundCoordinator.h
    src/composer/BackgroundCoordinator.cpp
    src/composer/SleepCoordinator.h
    src/composer/SleepCoordinator.cpp
    src/composer/MediaPipelineSupervisor.h
    src/composer/MediaPipelineSupervisor.cpp
    src/composer/AudioVideoSettingsController.h
    src/composer/AudioVideoSettingsController.cpp
    src/composer/AppLibraryCoordinator.h
    src/composer/AppLibraryCoordinator.cpp
    src/composer/InputOwnershipCoordinator.h
    src/composer/InputOwnershipCoordinator.cpp
    src/composer/PowerLifecycleBridge.h
    src/composer/PowerLifecycleBridge.cpp
    src/composer/MultiStreamController.h
    src/composer/MultiStreamController.cpp
    src/composer/CatalogComposer.h
    src/composer/CatalogComposer.cpp
    src/composer/MotionCapabilityComposer.h
    src/composer/MotionCapabilityComposer.cpp
    src/composer/StreamingSlotCount.h
    src/source/store/DiagnosticsLogStore.h
    src/composer/DiagnosticsRecorder.h
    src/composer/DiagnosticsRecorder.cpp
    src/composer/WakeStateComposer.h
    src/composer/WakeStateController.h
    src/composer/WakeStateController.cpp
    src/composer/RumbleSwitchController.h
    src/composer/RumbleSwitchController.cpp
    src/composer/BenchActuators.h
    src/composer/FeedbackBenchCoordinator.h
    src/composer/FeedbackBenchCoordinator.cpp
    src/composer/TrayComposer.h
    src/composer/TrayController.h
    src/composer/TrayController.cpp
    src/composer/ThemeController.h
    src/composer/ThemeController.cpp
    src/composer/CrashReportingBackend.h
    src/composer/CrashReportingBackend.cpp
    src/composer/CrashReportingController.h
    src/composer/CrashReportingController.cpp
    # Theme and FontStacks are in dish_core, not the exe, so ThemeController,
    # ThemeBridge/TokensBridge and the tests can all reach them; the tests
    # cannot link the exe target.
    src/UI/Theme.h
    src/UI/Theme.cpp
    src/UI/FontStacks.h
    src/UI/FontStacks.cpp
    src/UI/SlotLiveStats.h
    src/UI/licenses/LicenseManifest.h
    src/UI/licenses/LicenseManifest.cpp
    src/Input/GamepadInputProcessor.h
    src/Input/GamepadInputProcessor.cpp
    src/Input/SdlMotionConvert.h
    src/Input/SdlMotionConvert.cpp
    src/Input/JoystickMapping.h
    src/Input/JoystickMapping.cpp
    src/Input/ControllerShadow.h
    src/Input/ControllerShadow.cpp
    src/Input/PumpWaiter.h
    src/Input/PumpWaiter.cpp
    src/Input/SDLGamepadBridge.h
    src/Input/SDLGamepadBridge.cpp
    src/FeatureSettings.h
    src/FeatureSettings.cpp
    src/LightbarRouting.h
    src/SlotRouter.h
    src/SlotRouter.cpp
    src/AppModel.h
    src/AppModel.cpp
    # QObject/QAbstractListModel only, no Qml/Quick, so the tests link them
    # directly. Registration into QML happens in the exe's QmlEntryPoint.
    src/qml/RenderTokens.h
    src/qml/SlotListModel.h
    src/qml/SlotListModel.cpp
    src/qml/ConnectionListModel.h
    src/qml/ConnectionListModel.cpp
    src/qml/AppLibraryModel.h
    src/qml/AppLibraryModel.cpp
    src/qml/PlayUiController.h
    src/qml/PlayUiController.cpp
    src/qml/AppViewModel.h
    src/qml/AppViewModel.cpp
    # Split out of AppViewModel so the mapping is testable without AppModel.
    src/qml/AppSettingsMaps.h
    src/qml/AppSettingsMaps.cpp
    src/qml/DiagnosticsMaps.h
    src/qml/DiagnosticsMaps.cpp)

# Crash reporting (Sentry). Two gates, and only one of them is load-bearing.
#
# The DSN is the real one. It is empty here; .github/workflows/release.yml
# fills it in from the SENTRY_DSN repository secret, and the two Flatpak
# manifests under packaging/flatpak carry it verbatim, since a manifest has no
# secrets and Flathub builds from the committed file. Secrets are not exposed
# to forks, so a local build, a PR build and a build from a fork all carry no
# DSN and cannot transmit, whatever the Settings switch says. The other
# gate is that switch (source/store/CrashReportingStore.h), which is opt-out to
# match dish-android and dish-windows.
#
# On this platform the DSN decides one more thing. sentry-native has no Debian or
# Ubuntu package and the maintainers say there will not be one, so unlike
# dish-windows (vcpkg) there is nothing to find_package. It is fetched and built
# from source instead, and ONLY when a DSN is present: a build that cannot
# transmit has no use for the SDK, so ordinary CI and local builds do not pay for
# it. That is also why the environment is derived from the DSN rather than
# tracked separately: one mechanism, so the label cannot drift.
#
# SENTRY_BACKEND=inproc deliberately. The default on Linux is crashpad, whose
# handler is a separate executable that would then have to be threaded through
# the .deb, the .rpm and the AppImage independently, each with its own install
# rules. inproc runs in-process and ships nothing extra. It is less robust
# against a corrupted heap or an exhausted stack, which is a real trade, but the
# local backtrace in UI/CrashHandler is unaffected and still covers those.
set(DISH_SENTRY_DSN "" CACHE STRING
    "Sentry DSN. Empty (the default) disables crash uploading and skips building the SDK.")
if(DISH_SENTRY_DSN STREQUAL "")
    set(DISH_SENTRY_RELEASE "dish-linux@${PROJECT_VERSION}+dev")
    message(STATUS "dish: no Sentry DSN; crash uploading stubbed out, SDK not fetched")
else()
    set(DISH_SENTRY_RELEASE "dish-linux@${PROJECT_VERSION}")
    include(FetchContent)
    set(SENTRY_BACKEND inproc CACHE STRING "" FORCE)
    set(SENTRY_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    set(SENTRY_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(SENTRY_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(sentry
        URL https://github.com/getsentry/sentry-native/releases/download/0.17.6/sentry-native.zip
        URL_HASH SHA256=40b4b70cbada5bfae5b73f8267831dd023ec676d9676fb0d890878f31d2b5055
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    FetchContent_MakeAvailable(sentry)
    message(STATUS "dish: Sentry SDK built from source, inproc backend (${DISH_SENTRY_RELEASE})")
endif()

add_library(dish_core STATIC ${DISH_CORE_SOURCES})
target_include_directories(dish_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_definitions(dish_core PUBLIC DISH_VERSION="${PROJECT_VERSION}")
# PUBLIC: TrackedMutex changes layout with it, so every consumer must agree.
if(DISH_LOCK_STATS)
    target_compile_definitions(dish_core PUBLIC DISH_LOCK_STATS)
    message(STATUS "dish: lock statistics ON (a measurement build, never a release)")
endif()
# Crash-reporting identity. PRIVATE: only the backend needs these, and a
# PUBLIC define would leak the DSN onto every consumer's command line.
target_compile_definitions(dish_core PRIVATE
    DISH_SENTRY_DSN="${DISH_SENTRY_DSN}"
    DISH_SENTRY_RELEASE="${DISH_SENTRY_RELEASE}")
if(NOT DISH_SENTRY_DSN STREQUAL "")
    target_compile_definitions(dish_core PRIVATE DISH_HAS_SENTRY=1)
    target_link_libraries(dish_core PRIVATE sentry::sentry)
endif()
if(DISH_HAS_FFMPEG)
    target_compile_definitions(dish_core PUBLIC DISH_HAS_FFMPEG=1)
    target_link_libraries(dish_core PRIVATE PkgConfig::AVCODEC PkgConfig::AVUTIL)
endif()
if(DISH_HAS_OPENH264)
    target_compile_definitions(dish_core PUBLIC DISH_HAS_OPENH264=1)
    target_link_libraries(dish_core PRIVATE PkgConfig::OPENH264)
endif()
target_link_libraries(dish_core
    PUBLIC
        Qt6::Core Qt6::Network
        # For the theme palette (QColor + QStyleHints) and the role models.
        Qt6::Gui
        # ScreenSaver inhibit, the BlueZ adapter probe, the appearance portal and rtkit.
        Qt6::DBus
        # The Moonlight mDNS scan runs off the GUI thread via QtConcurrent::run.
        Qt6::Concurrent
        PkgConfig::SODIUM
        PkgConfig::SDL2
        # Controller audio (see the pkg_check_modules comment above).
        PkgConfig::OPUS
        Threads::Threads
    PRIVATE
        dish_warnings
        dish_strict
        dish_hardened
        dish_optimized
        # The Moonlight-host pairing/control crypto and the vendored ENet
        # transport. PRIVATE: no dish_core header exposes an OpenSSL or ENet
        # type across the library boundary.
        OpenSSL::Crypto
        dish_enet
        dish_pw_bridge
        ${CMAKE_DL_LIBS})

# AppViewModel and the two role models live here, but their QML identities are
# declared from the Dish target (src/qml/chrome/ForeignTypes.h). qmltyperegistrar
# can only expand a QML_FOREIGN declaration when it can read the foreign class's
# meta-object, which reaches it as a --foreign-types argument: this call writes
# dish_core's metatypes .json and puts it on Dish's SOURCES through the
# INTERFACE_SOURCES genex that qt_add_qml_module's QT_CONSUMES_METATYPES enables.
# Without it the App singleton lands in the qmltypes with no properties at all.
qt_extract_metatypes(dish_core)

# --------------------------------------------------------------------------
# UI executable
# --------------------------------------------------------------------------
set(DISH_UI_SOURCES
    src/UI/CrashHandler.h
    src/UI/CrashHandler.cpp
    src/UI/common/ExternalLink.h
    src/UI/common/ExternalLink.cpp
    src/main.cpp
    # Brand glyphs, the bundled UI face, precompiled video shaders and the
    # license manifest, via AUTORCC.
    resources/icons.qrc
    resources/shaders.qrc)

qt_add_executable(Dish ${DISH_UI_SOURCES})
set_target_properties(Dish PROPERTIES OUTPUT_NAME dish)
if(DISH_QML_AOT_CPP)
    # Apply strict first-party warnings only to first-party UI sources when
    # qmlcachegen generates C++ AOT translation units on the Dish target.
    target_link_libraries(Dish PRIVATE dish_core Qt6::Gui Qt6::Svg dish_hardened dish_optimized)
else()
    target_link_libraries(Dish PRIVATE dish_core Qt6::Gui Qt6::Svg dish_warnings dish_strict dish_hardened dish_optimized)
endif()
# Debug information for the symbol upload in release.yml. Only builds that can
# transmit carry it, the .deb and .rpm strip on packaging and linuxdeploy strips
# the AppImage, so nothing shipped carries it.
if(NOT DISH_SENTRY_DSN STREQUAL "")
    target_compile_options(dish_core PRIVATE -g)
    target_compile_options(Dish PRIVATE -g)
endif()

# --------------------------------------------------------------------------
# Qt Quick UI: the Dish.Chrome QML module
# --------------------------------------------------------------------------
target_sources(Dish PRIVATE
    src/qml/QmlEntryPoint.h
    src/qml/QmlEntryPoint.cpp
    src/qml/ScreenVideoItem.h
    src/qml/ScreenVideoItem.cpp
    src/qml/chrome/ThemeBridge.h
    src/qml/chrome/ThemeBridge.cpp
    src/qml/chrome/TokensBridge.h
    src/qml/chrome/TokensBridge.cpp
    # QML_FOREIGN declarations for dish_core's view-model types; see the header.
    src/qml/chrome/ForeignTypes.h)

# DISH_KIT_QML_FILES: the canonical design-kit file list, kept in its own file
# so the kit reads as a unit rather than as lines lost in this one.
include(src/qml/kit/KitFiles.cmake)

# The module's .qml files live in subdirectories (kit/, pages/, wizard/,
# onboarding/, shared/), and from 6.8 Qt wants a qmldir per extra directory so a
# relative import resolves from the resource system the same way it does from
# disk. NEW generates them; the guard keeps the 6.7 floor buildable, where the
# policy does not exist and the old behaviour is the only behaviour.
# QT_KNOWN_POLICY_*, not CMake's if(POLICY ...): Qt policies live in their own
# namespace, and the CMake form is always false for them.
if(QT_KNOWN_POLICY_QTP0004)
    qt_policy(SET QTP0004 NEW)
endif()

# Qt runs qt6_import_qml_plugins at finalization to STATICALLY link the QML
# plugins an import scan turns up. It links a plugin only when that plugin's
# target is a STATIC_LIBRARY, so against a SHARED Qt the scan can never produce
# anything linkable — the modules load from the import path at run time instead.
#
# The scan is not merely useless there, it is noisy: Debian and Ubuntu default
# QT_SKIP_AUTO_QML_PLUGIN_INCLUSION to ON (see Qt6QmlPlugins.cmake, "Distributions
# should probably change this default"), so the Qt6::<plugin> targets are never
# created and every scanned plugin prints "the link target it defines does not
# exist in the current scope" — ~13 warnings on every configure.
#
# Turning that default back OFF is NOT the fix: Ubuntu ships no QmlAssetDownloader
# module, so auto-including every QML plugin config makes Qt6Quick_FOUND false and
# the configure fails outright.
#
# So skip the scan exactly where it cannot do anything: a shared Qt. A static Qt
# still scans and still links, which is the only configuration that needs it.
# QT_QML_MODULE_NO_IMPORT_SCAN is Qt's own early-out, read at the top of
# qt6_import_qml_plugins.
# Linux 3-file Dish.Kit.Face Basic adapter (D-26, D-76).
set_source_files_properties(
    src/qml/kit/face/ButtonFace.qml
    PROPERTIES QT_RESOURCE_ALIAS ButtonFace.qml)
set_source_files_properties(
    src/qml/kit/face/ControlFace.qml
    PROPERTIES QT_RESOURCE_ALIAS ControlFace.qml)
set_source_files_properties(
    src/qml/kit/face/FocusFace.qml
    PROPERTIES QT_RESOURCE_ALIAS FocusFace.qml)
qt_add_qml_module(dish_kit_face
    URI Dish.Kit.Face
    VERSION 1.0
    STATIC
    OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/qml/Dish/Kit/Face"
    CLASS_NAME DishKitFacePlugin
    DEPENDENCIES QtQuick
    QML_FILES ${DISH_KIT_FACE_QML_FILES})
if(QT6_IS_SHARED_LIBS_BUILD)
    set_target_properties(dish_kit_face PROPERTIES QT_QML_MODULE_NO_IMPORT_SCAN ON)
endif()
if(NOT DISH_QML_AOT_CPP)
    set_target_properties(dish_kit_face PROPERTIES QT_QMLCACHEGEN_ARGUMENTS "--only-bytecode")
endif()
target_link_libraries(dish_kit_face PRIVATE Qt6::Quick Qt6::Qml)

qt_add_qml_module(Dish
    URI Dish.Chrome
    VERSION 1.0
    # So qmllint/qmlcachegen load QtQuick's and Dish.Kit.Face's type databases
    # when analysing this module; without it the singletons' QColor properties
    # and Face.* components don't resolve.
    DEPENDENCIES QtQuick Dish.Kit.Face
    QML_FILES
        src/qml/Main.qml
        src/qml/AppShell.qml
        src/qml/CastingLiveCard.qml
        src/qml/HandheldPromptBar.qml
        src/qml/MultiStreamJoinDialog.qml
        src/qml/MultiStreamRosterDrawer.qml
        src/qml/OnScreenKeyboard.qml
        src/qml/PlayAudioStreamDrawer.qml
        src/qml/PlayCommandOverlay.qml
        src/qml/PlayDestinationSheet.qml
        src/qml/PlayQuickSettingsDrawer.qml
        src/qml/PlayStatusBanner.qml
        src/qml/PlaySurfaceHost.qml
        src/qml/PlayTelemetryHud.qml
        src/qml/ScreenPlaySurface.qml
        src/qml/ScreenPlayWindow.qml
        src/qml/SessionPopover.qml
        src/qml/UpdatePill.qml
        src/qml/UpdatePopover.qml
        ${DISH_KIT_QML_FILES}
        src/qml/shared/BindingDraft.qml
        src/qml/shared/LinkVocabulary.qml
        src/qml/shared/ControllerDbVocabulary.qml
        src/qml/shared/BindingContextMenu.qml
        src/qml/shared/ControllerContextMenu.qml
        src/qml/shared/PcContextMenu.qml
        src/qml/shared/StreamSettingsEditor.qml
        src/qml/pages/HomePage.qml
        src/qml/pages/ControllerGrid.qml
        src/qml/pages/SavedConnectionGrid.qml
        src/qml/pages/ControllersPage.qml
        src/qml/pages/ConnectionsPage.qml
        src/qml/pages/SettingsPage.qml
        # Detail pages pushed via Qt.resolvedUrl, so they must be listed in the
        # module or the resolved URL maps to no registered component.
        src/qml/pages/PcDetailPage.qml
        src/qml/pages/AppLibraryPage.qml
        src/qml/pages/EditBindingPage.qml
        src/qml/pages/ControllerPage.qml
        src/qml/pages/CrashReportPage.qml
        src/qml/pages/DeadzoneSettingsPage.qml
        src/qml/pages/DonatePage.qml
        src/qml/pages/LicensesPage.qml
        src/qml/pages/ControlsRemapPage.qml
        src/qml/pages/DiagnosticsPage.qml
        src/qml/pages/InputInspectorPage.qml
        src/qml/pages/ReportProblemPage.qml
        src/qml/pages/CustomConnectionDialog.qml
        src/qml/pages/MoonlightPairingDialog.qml
        src/qml/pages/PairingDialog.qml
        src/qml/onboarding/OnboardingFlow.qml
        src/qml/onboarding/WelcomeScreen.qml
        src/qml/onboarding/HelpScreen.qml
        src/qml/wizard/SetupWizardPage.qml
        src/qml/wizard/WizardInputPage.qml
        src/qml/wizard/WizardDestinationPage.qml
        src/qml/wizard/WizardTypePage.qml
        src/qml/wizard/WizardSessionPage.qml
        src/qml/wizard/WizardFeelPage.qml
        src/qml/wizard/WizardReviewPage.qml)

# Set AFTER qt_add_qml_module, which writes this property from its own
# NO_IMPORT_SCAN argument and would otherwise clobber the value.
if(QT6_IS_SHARED_LIBS_BUILD)
    set_target_properties(Dish PROPERTIES QT_QML_MODULE_NO_IMPORT_SCAN ON)
endif()

# qmltyperegistrar's generated .cpp #includes the bridge headers by BASENAME,
# so their directory has to be on the include path for it to compile.
target_include_directories(Dish PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src/qml
    ${CMAKE_CURRENT_SOURCE_DIR}/src/qml/chrome)

# Bytecode only by default (DISH_QML_AOT_CPP=OFF), so distro .deb/.rpm packages
# and Flatpak (mutable org.kde.Platform runtime) depend on Qt's public ABI only:
# qmlcachegen C++ AOT calls Qt_6_PRIVATE_API symbols tied to the exact Qt build.
# Self-contained AppImage builds bundle immutable Qt and enable DISH_QML_AOT_CPP=ON.
if(DISH_QML_AOT_CPP)
    set(_dish_first_party_ui_cpp
        src/UI/CrashHandler.cpp
        src/UI/common/ExternalLink.cpp
        src/main.cpp
        src/qml/QmlEntryPoint.cpp
        src/qml/ScreenVideoItem.cpp
        src/qml/chrome/ThemeBridge.cpp
        src/qml/chrome/TokensBridge.cpp)
    get_target_property(_dish_warn_opts dish_warnings INTERFACE_COMPILE_OPTIONS)
    get_target_property(_dish_strict_opts dish_strict INTERFACE_COMPILE_OPTIONS)
    set(_dish_ui_warn_opts "")
    if(_dish_warn_opts)
        list(APPEND _dish_ui_warn_opts ${_dish_warn_opts})
    endif()
    if(_dish_strict_opts)
        list(APPEND _dish_ui_warn_opts ${_dish_strict_opts})
    endif()
    if(_dish_ui_warn_opts)
        set_source_files_properties(${_dish_first_party_ui_cpp}
            PROPERTIES COMPILE_OPTIONS "${_dish_ui_warn_opts}")
    endif()
else()
    set_target_properties(Dish PROPERTIES QT_QMLCACHEGEN_ARGUMENTS "--only-bytecode")
endif()

target_link_libraries(Dish PRIVATE dish_kit_face dish_kit_faceplugin Qt6::Quick Qt6::Qml Qt6::QuickControls2)
if(TARGET Qt6::GuiPrivate)
    # Debian ships Qt6GuiPrivateTargets.cmake inside qt6-base-dev even without
    # qt6-base-private-dev, pointing INTERFACE_INCLUDE_DIRECTORIES at absent
    # paths (often wrapped in Qt6's $<BOOL:$<TARGET_PROPERTY:...>:path> genex).
    # Unwrap each entry and verify every non-empty private include dir exists
    # and contains rhi/qrhi.h before linking so minimal distro builds fall back
    # cleanly to public Qt6 ABI.
    set(_dish_qrhi_ok TRUE)
    set(_dish_qrhi_header FALSE)
    get_target_property(_qt_gui_priv_dirs Qt6::GuiPrivate INTERFACE_INCLUDE_DIRECTORIES)
    if(NOT _qt_gui_priv_dirs)
        set(_dish_qrhi_ok FALSE)
    else()
        foreach(_dir IN LISTS _qt_gui_priv_dirs)
            string(REGEX REPLACE "^\\$<.*:([^>]*)>$" "\\1" _clean_dir "${_dir}")
            if(_clean_dir STREQUAL "")
                continue()
            endif()
            if(NOT EXISTS "${_clean_dir}")
                set(_dish_qrhi_ok FALSE)
            elseif(EXISTS "${_clean_dir}/rhi/qrhi.h")
                set(_dish_qrhi_header TRUE)
            endif()
        endforeach()
    endif()
    if(_dish_qrhi_ok AND TARGET Qt6::CorePrivate)
        get_target_property(_qt_core_priv_dirs Qt6::CorePrivate INTERFACE_INCLUDE_DIRECTORIES)
        foreach(_dir IN LISTS _qt_core_priv_dirs)
            string(REGEX REPLACE "^\\$<.*:([^>]*)>$" "\\1" _clean_dir "${_dir}")
            if(_clean_dir STREQUAL "")
                continue()
            endif()
            if(NOT EXISTS "${_clean_dir}")
                set(_dish_qrhi_ok FALSE)
            endif()
        endforeach()
    endif()
    if(_dish_qrhi_ok AND _dish_qrhi_header)
        target_link_libraries(dish_core PRIVATE Qt6::GuiPrivate)
        target_compile_definitions(dish_core PRIVATE DISH_HAS_QT_GUI_PRIVATE=1)
        target_link_libraries(Dish PRIVATE Qt6::GuiPrivate)
        target_compile_definitions(Dish PRIVATE DISH_HAS_QRHI=1 DISH_HAS_QT_GUI_PRIVATE=1)
        message(STATUS "dish: Qt6::GuiPrivate QRhi persistent texture upload enabled")
    else()
        message(STATUS "dish: Qt6::GuiPrivate headers absent — falling back to public Qt6 QImage upload")
    endif()
endif()

# --------------------------------------------------------------------------
# Translations (Qt Linguist)
#
# qt_add_translations compiles each .ts → .qm and bakes the result into the
# executable as a Qt resource under :/i18n/. Util/Localization picks the right
# catalogue at startup from QLocale::uiLanguages(). Gated on
# Qt6LinguistTools_FOUND so a Qt install without qttools still builds — the app
# then runs in the untranslated source strings.
# --------------------------------------------------------------------------
if(Qt6LinguistTools_FOUND)
    qt_add_translations(Dish
        TS_FILES
            translations/dish_en.ts
            translations/dish_bs.ts
            translations/dish_de.ts
            translations/dish_es.ts
            translations/dish_fr.ts
            translations/dish_pt_BR.ts
        # Must stay identical to the lupdate call in
        # scripts/check-translations.sh, or `update_translations` writes
        # <location> tags the staleness gate then fails on.
        LUPDATE_OPTIONS -locations none -no-obsolete
        QM_FILES_OUTPUT_VARIABLE DISH_QM_FILES)
elseif(DISH_REQUIRE_TRANSLATIONS)
    message(FATAL_ERROR
        "Qt6LinguistTools not found and DISH_REQUIRE_TRANSLATIONS is ON.")
else()
    message(STATUS "Qt6LinguistTools not found — building without translation catalogues.")
endif()

# --------------------------------------------------------------------------
# Install
#
# One component, Runtime, so `cmake --install --component Runtime` is exactly
# the payload every packaging path wants and CPack still emits one package.
# --------------------------------------------------------------------------
include(GNUInstallDirs)
# Debian wants the doc directory named after the binary package; GNUInstallDirs
# derives it from PROJECT_NAME, which is capitalised.
set(CMAKE_INSTALL_DOCDIR "${CMAKE_INSTALL_DATAROOTDIR}/doc/dish")

install(TARGETS Dish RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT Runtime)
# Reverse-DNS names: Wayland matches the window to its launcher by desktop-file
# id, and Flatpak requires the app id for the entry, the icon and the AppStream
# file alike. Every spelling of com.tinkernorth.Dish here is the same string.
install(FILES packaging/dish.desktop
        DESTINATION ${CMAKE_INSTALL_DATADIR}/applications
        RENAME com.tinkernorth.Dish.desktop
        COMPONENT Runtime)
# GNOME Software and KDE Discover list an app only if it ships this, and
# Flathub rejects a submission without it.
install(FILES packaging/com.tinkernorth.Dish.metainfo.xml
        DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo
        COMPONENT Runtime)
install(FILES packaging/dish.svg
        DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps
        RENAME com.tinkernorth.Dish.svg
        COMPONENT Runtime)
install(FILES packaging/com.tinkernorth.Dish-symbolic.svg
        DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps
        COMPONENT Runtime)
install(FILES packaging/dish.png
        DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/512x512/apps
        RENAME com.tinkernorth.Dish.png
        COMPONENT Runtime)

# The rest of the hicolor ladder, rendered from the SVG. Optional because
# rsvg-convert is a packaging-host tool, not a build dependency; without it the
# two icons above still give a working menu entry.
find_program(DISH_RSVG_CONVERT rsvg-convert)
if(DISH_RSVG_CONVERT)
    set(_dish_icons "")
    foreach(_size IN ITEMS 16 24 32 48 64 128 256)
        set(_out "${CMAKE_CURRENT_BINARY_DIR}/icons/${_size}/com.tinkernorth.Dish.png")
        add_custom_command(
            OUTPUT "${_out}"
            COMMAND ${CMAKE_COMMAND} -E make_directory
                    "${CMAKE_CURRENT_BINARY_DIR}/icons/${_size}"
            COMMAND ${DISH_RSVG_CONVERT} -w ${_size} -h ${_size}
                    -o "${_out}" "${CMAKE_CURRENT_SOURCE_DIR}/packaging/dish.svg"
            DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/packaging/dish.svg"
            VERBATIM)
        list(APPEND _dish_icons "${_out}")
        install(FILES "${_out}"
                DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/${_size}x${_size}/apps
                COMPONENT Runtime)
    endforeach()
    add_custom_target(dish_icons ALL DEPENDS ${_dish_icons})
else()
    message(STATUS "rsvg-convert not found — installing only the scalable and "
                   "512x512 launcher icons.")
endif()

if(DISH_INSTALL_UDEV_RULES)
    install(FILES packaging/udev/70-dish-hidraw.rules
            DESTINATION "${DISH_UDEV_RULES_DIR}"
            COMPONENT Runtime)
    # A rule outside the four directories udev scans is inert, and the failure
    # is silent: every USB-direct claim returns PermissionDenied instead.
    get_filename_component(_dish_udev_abs "${DISH_UDEV_RULES_DIR}"
                           ABSOLUTE BASE_DIR "${CMAKE_INSTALL_PREFIX}")
    if(NOT _dish_udev_abs MATCHES "^(/etc|/run|/usr/lib|/lib)/udev/rules\\.d$")
        message(WARNING
            "DISH_UDEV_RULES_DIR resolves to ${_dish_udev_abs}, which udev does "
            "not scan. USB-direct will fail PermissionDenied. Install the rule "
            "into /etc/udev/rules.d by hand, or set DISH_UDEV_RULES_DIR.")
    endif()
endif()

# LGPL-3.0-or-later needs both texts (the LGPL is written as permissions over
# the GPL) and THIRD_PARTY.md is the attribution manifest. Debian Policy 12.5
# additionally wants `copyright` under this name.
install(FILES LICENSE COPYING.GPL3 THIRD_PARTY.md packaging/deb/copyright
        DESTINATION ${CMAKE_INSTALL_DOCDIR}
        COMPONENT Runtime)

# lintian errors on an uncompressed man page and warns on a missing changelog.
# -n drops the timestamp so two builds of the same source produce the same bytes.
find_program(DISH_GZIP gzip)
if(DISH_GZIP)
    function(dish_install_gzipped src dest_dir dest_name)
        set(_out "${CMAKE_CURRENT_BINARY_DIR}/packaging-gz/${dest_name}")
        add_custom_command(
            OUTPUT "${_out}"
            COMMAND ${CMAKE_COMMAND} -E make_directory
                    "${CMAKE_CURRENT_BINARY_DIR}/packaging-gz"
            COMMAND ${DISH_GZIP} -9nc "${src}" > "${_out}"
            DEPENDS "${src}"
            VERBATIM)
        string(MAKE_C_IDENTIFIER "dish_gz_${dest_name}" _tgt)
        add_custom_target(${_tgt} ALL DEPENDS "${_out}")
        install(FILES "${_out}" DESTINATION "${dest_dir}" COMPONENT Runtime)
    endfunction()
    dish_install_gzipped("${CMAKE_CURRENT_SOURCE_DIR}/packaging/dish.1"
                         "${CMAKE_INSTALL_MANDIR}/man1" "dish.1.gz")
    # lintian parses /usr/share/doc/<pkg>/changelog.gz as a DEBIAN changelog and
    # emits a syntax error per heading of a Keep-a-Changelog file, so generate
    # the Debian-shaped one and point it at CHANGELOG.md. The date is fixed so
    # two builds of the same source produce the same bytes.
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/packaging-src/changelog"
"dish (${PROJECT_VERSION}) unstable; urgency=medium

  * Release ${PROJECT_VERSION}. See
    https://github.com/TinkerNorth/dish-linux/blob/main/CHANGELOG.md

 -- TinkerNorth <security@tinkernorth.com>  Thu, 01 Jan 2026 00:00:00 +0000
")
    dish_install_gzipped("${CMAKE_CURRENT_BINARY_DIR}/packaging-src/changelog"
                         "${CMAKE_INSTALL_DOCDIR}" "changelog.gz")
else()
    install(FILES packaging/dish.1
            DESTINATION ${CMAKE_INSTALL_MANDIR}/man1
            COMPONENT Runtime)
endif()

# --------------------------------------------------------------------------
# Tests
# --------------------------------------------------------------------------
if(DISH_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
    # test_translations asserts against the COMPILED .qm, so it must build
    # after them or it silently checks whatever an earlier build left on disk.
    # This cannot live in tests/CMakeLists.txt: qt_add_translations creates
    # `release_translations` only when THIS scope is finalized, which is after
    # add_subdirectory(tests) has run. The DEFER is what makes it work.
    if(Qt6LinguistTools_FOUND)
        cmake_language(DEFER CALL add_dependencies DishTests release_translations)
    endif()
endif()

# --------------------------------------------------------------------------
# The input-path latency bench (tools/bench); never part of a package.
# --------------------------------------------------------------------------
if(DISH_BUILD_BENCH)
    add_subdirectory(tools/bench)
endif()

# --------------------------------------------------------------------------
# Packaging (CPack)
#
# Every package is generated from the install() rules above, so it can never
# disagree with `cmake --install` about what ships — which is how the icons,
# the udev rule and the licence texts went missing from the hand-rolled .deb
# this replaces.
#
# Build each package on the distro it targets: dpkg-shlibdeps and rpmbuild's
# soname scanner both read the built binary, so a package built against the
# aqtinstall Qt would demand a Qt no distro ships.
# --------------------------------------------------------------------------
set(CPACK_PACKAGE_NAME    "dish")
set(CPACK_PACKAGE_VENDOR  "TinkerNorth")
set(CPACK_PACKAGE_CONTACT "TinkerNorth <security@tinkernorth.com>")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY
    "Wireless gamepad client for the Satellite server")
set(CPACK_PACKAGE_HOMEPAGE_URL "https://github.com/TinkerNorth/dish-linux")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
set(CPACK_PACKAGE_FILE_NAME "dish-${PROJECT_VERSION}-${CMAKE_SYSTEM_PROCESSOR}")
set(CPACK_PACKAGING_INSTALL_PREFIX "/usr")
set(CPACK_STRIP_FILES ON)
set(CPACK_COMPONENTS_ALL Runtime)
set(CPACK_DEB_COMPONENT_INSTALL OFF)
set(CPACK_RPM_COMPONENT_INSTALL OFF)
set(CPACK_SOURCE_GENERATOR "")

set(CPACK_DEBIAN_PACKAGE_NAME "dish")
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
set(CPACK_DEBIAN_PACKAGE_SECTION "utils")
set(CPACK_DEBIAN_PACKAGE_PRIORITY "optional")
set(CPACK_DEBIAN_PACKAGE_MAINTAINER "${CPACK_PACKAGE_CONTACT}")
set(CPACK_DEBIAN_PACKAGE_HOMEPAGE "${CPACK_PACKAGE_HOMEPAGE_URL}")
# The EXTENDED description only: CPack uses the summary above as the synopsis
# and indents each line below it.
set(CPACK_DEBIAN_PACKAGE_DESCRIPTION
"Dish streams a local gamepad to a Satellite server over the LAN on an
encrypted UDP channel: sticks, buttons, motion and touchpad out, rumble and
battery back. It discovers servers over broadcast and mDNS, pairs with
trust-on-first-use key pinning, and can drive up to four pads at once.
.
Supported pads may also be claimed directly over USB for a higher polling
rate; that path needs the hidraw udev rule this package installs.
.
Dish never installs its own updates - it checks, and links out to the release.")
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
# What shlibdeps cannot see: QML modules and Qt plugins are opened by name at
# run time and appear in no DT_NEEDED, so a package without them installs,
# launches, and dies on `module "QtQuick.Effects" is not installed`. Derive the
# list from `grep -rho '^import [A-Za-z0-9_.]*' src/qml`.
#
# The SVG pair is the easiest of these to miss. The target links Qt6::Svg but
# references no Qt Svg SYMBOL — every brand glyph is decoded by the
# imageformats/libqsvg.so plugin at run time — so the linker drops libQt6Svg
# from DT_NEEDED and shlibdeps never sees it. Debian then splits that plugin
# out of libqt6svg6 into qt6-svg-plugins, so depending on the library alone
# still leaves every glyph as "Unsupported image format".
set(DISH_DEB_RUNTIME_DEPENDS
    "qml6-module-qtqml, qml6-module-qtqml-workerscript, qml6-module-qtquick, \
qml6-module-qtquick-window, qml6-module-qtquick-controls, \
qml6-module-qtquick-templates, qml6-module-qtquick-layouts, \
qml6-module-qtquick-effects, libqt6svg6, qt6-svg-plugins, qt6-qpa-plugins, \
hicolor-icon-theme"
    CACHE STRING "Runtime-loaded Qt pieces dpkg-shlibdeps cannot infer")
set(CPACK_DEBIAN_PACKAGE_DEPENDS "${DISH_DEB_RUNTIME_DEPENDS}")
# xdg-utils: xdg-email hands the diagnostics file to the mail app, and without it the report always
# takes the mailto: fallback with no file attached.
set(CPACK_DEBIAN_PACKAGE_RECOMMENDS "udev, qt6-wayland, xdg-utils")
set(CPACK_DEBIAN_PACKAGE_SUGGESTS "bluez, gnome-shell-extension-appindicator")
set(CPACK_DEBIAN_PACKAGE_CONTROL_EXTRA
    "${CMAKE_CURRENT_SOURCE_DIR}/packaging/deb/postinst"
    "${CMAKE_CURRENT_SOURCE_DIR}/packaging/deb/postrm"
    "${CMAKE_CURRENT_SOURCE_DIR}/packaging/deb/triggers")
set(CPACK_DEBIAN_PACKAGE_CONTROL_STRICT_PERMISSION ON)

set(CPACK_RPM_PACKAGE_NAME "dish")
set(CPACK_RPM_FILE_NAME RPM-DEFAULT)
set(CPACK_RPM_PACKAGE_SUMMARY "${CPACK_PACKAGE_DESCRIPTION_SUMMARY}")
set(CPACK_RPM_PACKAGE_GROUP "Amusements/Games")
set(CPACK_RPM_PACKAGE_LICENSE "LGPL-3.0-or-later")
set(CPACK_RPM_PACKAGE_URL "${CPACK_PACKAGE_HOMEPAGE_URL}")
set(CPACK_RPM_PACKAGE_VENDOR "TinkerNorth")
set(CPACK_RPM_PACKAGE_DESCRIPTION
"Dish streams a local gamepad to a Satellite server over the LAN on an
encrypted UDP channel: sticks, buttons, motion and touchpad out, rumble and
battery back. It discovers servers over broadcast and mDNS, pairs with
trust-on-first-use key pinning, and can drive up to four pads at once.

Supported pads may also be claimed directly over USB for a higher polling
rate; that path needs the hidraw udev rule this package installs.

Dish never installs its own updates - it checks, and links out to the release.")
set(CPACK_RPM_PACKAGE_AUTOREQ ON)
set(CPACK_RPM_PACKAGE_AUTOPROV ON)
set(CPACK_RPM_PACKAGE_REQUIRES
    "qt6-qtdeclarative, qt6-qtsvg, hicolor-icon-theme, systemd-udev")
# CPack's RPM generator writes no Recommends: tag (3.28 knows Suggests only), so xdg-utils, which
# the .deb recommends for xdg-email, is suggested here.
set(CPACK_RPM_PACKAGE_SUGGESTS
    "qt6-qtwayland, bluez, gnome-shell-extension-appindicator, xdg-utils")
set(CPACK_RPM_POST_INSTALL_SCRIPT_FILE
    "${CMAKE_CURRENT_SOURCE_DIR}/packaging/rpm/post.sh")
set(CPACK_RPM_POST_UNINSTALL_SCRIPT_FILE
    "${CMAKE_CURRENT_SOURCE_DIR}/packaging/rpm/postun.sh")
# rpm treats a duplicate directory claim as a conflict, and these are owned by
# filesystem, hicolor-icon-theme and systemd.
set(CPACK_RPM_EXCLUDE_FROM_AUTO_FILELIST_ADDITION
    /usr/bin
    /usr/lib
    /usr/lib/udev
    /usr/lib/udev/rules.d
    /usr/share
    /usr/share/applications
    /usr/share/doc
    /usr/share/icons
    /usr/share/icons/hicolor
    /usr/share/icons/hicolor/16x16 /usr/share/icons/hicolor/16x16/apps
    /usr/share/icons/hicolor/24x24 /usr/share/icons/hicolor/24x24/apps
    /usr/share/icons/hicolor/32x32 /usr/share/icons/hicolor/32x32/apps
    /usr/share/icons/hicolor/48x48 /usr/share/icons/hicolor/48x48/apps
    /usr/share/icons/hicolor/64x64 /usr/share/icons/hicolor/64x64/apps
    /usr/share/icons/hicolor/128x128 /usr/share/icons/hicolor/128x128/apps
    /usr/share/icons/hicolor/256x256 /usr/share/icons/hicolor/256x256/apps
    /usr/share/icons/hicolor/512x512 /usr/share/icons/hicolor/512x512/apps
    /usr/share/icons/hicolor/scalable
    /usr/share/icons/hicolor/scalable/apps
    /usr/share/man
    /usr/share/man/man1
    /usr/share/metainfo)

set(CPACK_GENERATOR "TGZ")
find_program(DISH_DPKG dpkg)
find_program(DISH_RPMBUILD rpmbuild)
if(DISH_DPKG)
    list(APPEND CPACK_GENERATOR "DEB")
endif()
if(DISH_RPMBUILD)
    list(APPEND CPACK_GENERATOR "RPM")
endif()

include(CPack)
