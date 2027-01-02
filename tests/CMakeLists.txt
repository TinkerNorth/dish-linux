# FetchContent fallback so contributors don't need a system Catch2 package.
# Pinned to the release's commit, not its tag name: an unpinned FetchContent
# makes the test suite's result depend on whatever upstream tagged today. The
# coverage lane (scripts/coverage.sh) builds against this fallback, so it is
# proven on every pull request; assets/licenses/licenses.json names the same
# release (scripts/check-version-consistency.sh).
find_package(Catch2 3 QUIET)
if(NOT Catch2_FOUND)
    include(FetchContent)
    FetchContent_Declare(
        Catch2
        GIT_REPOSITORY https://github.com/catchorg/Catch2.git
        GIT_TAG        08092139210881f01a34e60c5f2fd6afa0ea4024) # v3.16.1
    FetchContent_MakeAvailable(Catch2)
    list(APPEND CMAKE_MODULE_PATH ${catch2_SOURCE_DIR}/extras)
endif()

include(Catch)

set(DISH_TEST_SOURCES
    test_home_cards.cpp
    # Owns the one QCoreApplication for the session; see the file header for
    # why a function-local static is not equivalent.
    main.cpp
    test_kernel.cpp
    test_async_state.cpp
    test_tracked_mutex.cpp
    test_bench_support.cpp
    test_session_crypto.cpp
    test_http_framing.cpp
    test_moonlight_wire.cpp
    test_moonlight_touch_differ.cpp
    test_moonlight_telemetry.cpp
    test_moonlight_trigger_rumble.cpp
    test_moonlight_control_cipher.cpp
    test_moonlight_control_stream.cpp
    test_moonlight_crypto.cpp
    test_moonlight_pairing.cpp
    test_moonlight_xml.cpp
    test_moonlight_rtsp.cpp
    test_moonlight_rtsp_framing.cpp
    test_moonlight_tls_config.cpp
    test_moonlight_session_machine.cpp
    test_moonlight_session_ui.cpp
    test_moonlight_pad_slots.cpp
    test_moonlight_binding_refcount.cpp
    test_moonlight_host_lifecycle.cpp
    test_moonlight_button_map.cpp
    test_moonlight_host_repository.cpp
    test_moonlight_binding_reattach.cpp
    test_moonlight_discovery.cpp
    test_moonlight_session_wire.cpp
    test_moonlight_replug.cpp
    test_moonlight_motion_switch.cpp
    test_moonlight_host_feedback.cpp
    test_moonlight_touchpad_pick.cpp
    test_moonlight_pairing_wire.cpp
    test_moonlight_http_wire.cpp
    test_hex.cpp
    test_models.cpp
    test_byte_boundaries.cpp
    test_bits.cpp
    test_beacon_parser.cpp
    test_mdns_discovery.cpp
    test_stable_key.cpp
    test_tofu.cpp
    test_ip_literals.cpp
    test_mdns_mapping.cpp
    test_discovery_gateway.cpp
    test_satellite_tls_verifier.cpp
    test_pin_repository.cpp
    test_shared_key_repository.cpp
    test_remembered_satellite_repository.cpp
    test_privacy_and_forget.cpp
    test_store_corruption.cpp
    test_install_identity_core.cpp
    test_install_identity.cpp
    test_connection_store_identity.cpp
    test_remembered_reconnect.cpp
    test_gamepad_input_processor.cpp
    test_sdl_motion_convert.cpp
    test_joystick_mapping.cpp
    test_gamepad_mapping.cpp
    test_joystick_remap_assign.cpp
    test_capture_mode.cpp
    test_joystick_remap_repository.cpp
    test_gamepad_button_layouts.cpp
    test_deadzones.cpp
    test_deadzone_repository.cpp
    test_slot_toggle_repository.cpp
    test_motion_enabled_store.cpp
    test_rumble_enabled_store.cpp
    test_slot_switch_carry.cpp
    test_motion_backend_status_store.cpp
    test_motion_capability_composer.cpp
    test_physical_motion_source.cpp
    test_pairing_outcome.cpp
    test_pairing_wire.cpp
    test_http_client_wire.cpp
    test_http_exchange.cpp
    test_host_lookup.cpp
    test_lan_socket.cpp
    test_wake_on_lan_sender.cpp
    test_forget_in_flight.cpp
    test_session_open_flow.cpp
    test_custom_satellite_flow.cpp
    test_reverse_pairing_flow.cpp
    test_rest_control_plane.cpp
    test_reverse_pairing.cpp
    test_battery_ui.cpp
    test_config_blocker.cpp
    test_touchpad_mode_resolve.cpp
    test_trackpad_pick_resolve.cpp
    test_steam_trackpads.cpp
    test_trackpad_pick_repository.cpp
    test_trackpad_pick_store.cpp
    test_touchpad_mode_repository.cpp
    test_touchpad_mode_store.cpp
    test_pairing_machine.cpp
    test_satellite_session_machine.cpp
    test_udp_opcodes.cpp
    test_session_reconcile.cpp
    test_satellite_link_state.cpp
    test_satellite_trust.cpp
    test_connection_rows.cpp
    test_link_tier.cpp
    test_carried_pads.cpp
    test_resend_pacer.cpp
    test_late_slot_converge.cpp
    test_binding_presence.cpp
    test_pad_identity_seed.cpp
    test_connections_composer.cpp
    test_connection_coordinator.cpp
    test_connection_hub_bindings.cpp
    test_found_visibility.cpp
    test_session_lifecycle.cpp
    test_session_manager.cpp
    test_catalog_repository.cpp
    test_catalog_dto.cpp
    test_controller_type_store.cpp
    test_picker_visibility.cpp
    test_screen_wake_controller.cpp
    test_wake_state_composer.cpp
    test_wake_state_controller.cpp
    # Background running, the tray gateway and the suspend/resume edge.
    test_background_mode.cpp
    test_keep_awake.cpp
    test_keep_awake_preference_store.cpp
    test_controller_activity_source.cpp
    test_background_preference_store.cpp
    test_background_coordinator.cpp
    test_tray_presentation.cpp
    test_tray_composer.cpp
    test_tray_controller.cpp
    test_tray_icon_fallback.cpp
    test_sleep_cycle.cpp
    test_sleep_coordinator.cpp
    test_dish_notifications.cpp
    test_input_rate_tracker.cpp
    test_input_rate_store.cpp
    test_latency_window.cpp
    test_slot_live_stats.cpp
    test_motion_indicator_state.cpp
    test_mic_indicator_state.cpp
    test_freedesktop_wake_inhibitor.cpp
    test_satellite_client_rumble.cpp
    test_satellite_client_motion.cpp
    test_satellite_client_touchpad.cpp
    test_satellite_client_pointer.cpp
    test_satellite_client_input.cpp
    test_satellite_client_session.cpp
    test_satellite_client_lightbar.cpp
    test_satellite_client_send_counter.cpp
    test_wifi_connection_rekey.cpp
    test_client_ref.cpp
    test_client_reaper.cpp
    test_controller_shadow.cpp
    test_slot_router.cpp
    test_output_mailbox.cpp
    test_output_worker.cpp
    test_sdl_bridge_devices.cpp
    test_lightbar_routing.cpp
    test_feature_settings.cpp
    test_host_battery.cpp
    test_rumble_routing.cpp
    test_rumble_helpers.cpp
    test_battery_routing.cpp
    test_battery_validator.cpp
    test_physical_battery_mapping.cpp
    test_touchpad_routing.cpp
    test_usb_path_machine.cpp
    test_usb_path_machine_edge_cases.cpp
    test_usb_poll_rate.cpp
    test_poll_rate_sampler.cpp
    test_pump_pacing.cpp
    test_pump_waiter.cpp
    test_thread_priority.cpp
    test_dirty_set.cpp
    test_touch_gate.cpp
    test_thread_primitives.cpp
    test_fixed_slab_pool.cpp
    test_turn_queue.cpp
    test_satellite_client_send_path.cpp
    test_satellite_sender.cpp
    test_path_choice.cpp
    test_transport_failure.cpp
    test_app_settings_migration.cpp
    test_secret_service_store.cpp
    test_crash_report.cpp
    test_usb_path_resolution.cpp
    test_usb_claim_health.cpp
    test_host_built_in_pad.cpp
    test_usb_path_preference_store.cpp
    test_usb_gamepad_manager.cpp
    test_usb_gamepad_manager_feedback.cpp
    test_usb_receiver_slots.cpp
    test_usb_same_model_devices.cpp
    test_usb_report_parsers.cpp
    test_usb_output_reports.cpp
    test_steam_triton.cpp
    test_output_cadence.cpp
    test_usb_hid_layout.cpp
    test_usb_hid_layout_orders.cpp
    test_usb_twin_dedup.cpp
    test_hid_transport.cpp
    test_catalog_prewarm.cpp
    test_onboarding_store.cpp
    test_license_manifest.cpp
    test_theme_store.cpp
    test_crash_reporting.cpp
    test_main_ui_state.cpp
    test_slot_list_model.cpp
    test_slot_path_fields.cpp
    test_direct_pad_key.cpp
    test_connection_list_model.cpp
    test_app_view_model_maps.cpp
    test_app_view_model_connections.cpp
    test_app_view_model_bind_availability.cpp
    test_capability_solver.cpp
    test_feedback_routing.cpp
    # Controller audio.
    test_audio_jitter.cpp
    test_audio_codec.cpp
    test_satellite_client_audio.cpp
    test_host_audio_verdict.cpp
    test_audio_enabled_store.cpp
    test_wifi_connection_audio.cpp
    test_wifi_connection_descriptor.cpp
    test_pad_audio_matcher.cpp
    test_audio_engine_policy.cpp
    test_audio_refusal.cpp
    test_mic_capture_engine.cpp
    test_speaker_playout_engine.cpp
    test_mic_mute_store.cpp
    test_protocol_negotiation.cpp
    test_apply_binding_machine.cpp
    test_font_stacks.cpp
    test_theme_contrast.cpp
    # Auto-updater.
    test_update_version.cpp
    test_update_manifest.cpp
    test_update_machine.cpp
    test_update_checker.cpp
    test_update_preference_store.cpp
    test_translations.cpp
    test_udev_rules_coverage.cpp
    test_hidraw_admission.cpp
    test_http_gateways.cpp
    test_ui_preference_store.cpp
    test_remembered_wifi_eq.cpp
    test_legacy_catalog.cpp
    test_list_model_roles.cpp
    test_usb_hid_items.cpp
    test_ip_literals_parse.cpp
    test_moonlight_host_identity.cpp
    test_catalog_feature_gate.cpp
    test_crash_log_path.cpp
    test_unix_signal_watcher.cpp
    test_reduced_motion.cpp
    # Diagnostics page.
    test_session_diagnostics.cpp
    test_input_readout.cpp
    test_stick_health.cpp
    test_diagnostics_log.cpp
    test_diagnostics_recorder.cpp
    test_diagnostics_maps.cpp
    # The controller database and diagnostics at every level.
    test_controller_db_core.cpp
    test_pad_model.cpp
    test_usb_hardware.cpp
    test_usb_served_models.cpp
    test_controller_db_json.cpp
    test_controller_db_bundled.cpp
    test_controller_db_fetch.cpp
    test_controller_db_gateway.cpp
    test_controller_record_rows.cpp
    test_diagnostics_levels.cpp
    test_diagnostics_bundle.cpp
    test_diagnostics_handoff.cpp
    # The support report: the report, both ends of each host, every path.
    test_support_report.cpp
    test_connection_snapshot_gateway.cpp
    test_feedback_bench.cpp
    test_bench_surfaces.cpp
    test_bench_audio.cpp
    test_feedback_bench_coordinator.cpp
    ../src/qml/chrome/ThemeBridge.h
    ../src/qml/chrome/ThemeBridge.cpp
    ../src/qml/chrome/TokensBridge.h
    ../src/qml/chrome/TokensBridge.cpp
    test_slot_identity.cpp
    test_tokens_bridge.cpp
    test_foreground_discovery.cpp
    test_bluetooth_radio_probe.cpp
    test_deep_link.cpp
    test_single_instance.cpp
    test_background_portal.cpp
    test_dish_1_0_parity.cpp
    test_performance_guards.cpp
    test_screen_wire.cpp
    test_screen_core.cpp
    test_screen_decisions.cpp
    test_screen_decoder.cpp
    test_screen_play_window.cpp
    test_critical_flows.cpp
    test_screen_thread_a.cpp
    test_d98_d102_suite.cpp
    test_d103_d104_suite.cpp
    test_protocol7_golden_vectors.cpp
    test_app_library_model.cpp
    test_multi_stream_v8.cpp
    test_pipewire_policy.cpp
    test_wayland_video_hints.cpp
    test_window_activator.cpp
    test_steam_vdf.cpp
    test_desktop_input_map.cpp
    test_architecture_purity.cpp
    test_app_model_lifecycle.cpp
    test_screen_transient_clock.cpp
    test_screen_session_registry.cpp
    test_cast_session_coordinator.cpp
    test_power_lifecycle_bridge.cpp
    test_sound_alone_and_telemetry.cpp
    test_app_library_coordinator.cpp
    test_audio_video_settings_controller.cpp
    test_stream_command_and_reconciler.cpp
    test_apply_binding_coordinator.cpp
    test_capture_mode_coordinator.cpp
    test_diagnostics_session_coordinator.cpp
    test_slot_identity_tracker.cpp
    test_binding_draft_reducer.cpp
    test_qml_facades_direct.cpp
    test_multi_stream_session_reducer.cpp
    test_play_overlay_stack.cpp
    test_audio_video_settings_reducer.cpp
    test_gamepad_ownership_reducer.cpp
    test_virtual_pad_filter.cpp
    test_gamepad_nav_bridge.cpp
    test_screen_audio.cpp
    test_pointer_lock_input.cpp)

add_executable(DishTests ${DISH_TEST_SOURCES})
target_link_libraries(DishTests
    PRIVATE
        dish_app_qml
        Qt6::Gui
        Qt6::Network
        Qt6::DBus
        Qt6::Concurrent
        OpenSSL::Crypto
        Catch2::Catch2
        dish_warnings
        dish_strict)

# The input-path bench's pure helpers, tested here because they decide what the bench reports.
target_include_directories(DishTests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../tools/bench)

# The manifest is a resource of the Dish exe, not of dish_core, which is what
# DishTests links — so the test reads the source file by absolute path instead.
target_compile_definitions(DishTests PRIVATE
    DISH_LICENSES_JSON_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../assets/licenses/licenses.json")

# The bundled controller database is a resource of dish_core too, and test_controller_db_bundled
# reads it both ways: through :/controllers/v1, and from the vendored folder the resource is built
# from, which a tampering case copies and edits.
target_compile_definitions(DishTests PRIVATE
    DISH_CONTROLLER_DB_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../assets/controllers/v1")
# The future-reader set: a dbVersion 2 the website may publish later, byte for byte as the
# website's contract round gave it, which test_controller_db_fetch serves to the check.
target_compile_definitions(DishTests PRIVATE
    DISH_FUTURE_DB_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/controllerdb-future")

# tests/MoonlightFakeHost.h stands up a real ENet listener, so a session can be
# driven all the way to Streaming and the requests it does or does not make are
# countable. dish_enet is linked PRIVATE to dish_core, which puts its objects in
# this binary but does not hand on its include directory.
target_include_directories(DishTests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/enet/include)

# Same reason for the .qm files, which land beside the top-level binary dir.
target_compile_definitions(DishTests PRIVATE
    DISH_QM_DIR="${CMAKE_BINARY_DIR}"
    DISH_TS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../translations"
    DISH_REPO_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/..")

# Same reason again for the udev rule: it is packaging data, not a resource, and
# the test that cross-checks it against the claimable-model table reads the file.
target_compile_definitions(DishTests PRIVATE
    DISH_UDEV_RULES_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../packaging/udev/70-dish-hidraw.rules")
# The `release_translations` dependency is wired from the TOP-LEVEL CMakeLists:
# that target does not exist until this directory scope is finalized.

# When DISH_TEST_SHARDS > 0, register DishTests as N Catch2 shards instead of
# one CTest entry per TEST_CASE. Catch2 partitions the sorted list of cases
# across shards 0..N-1 ONLY when every shard uses the same order (`--order lex`);
# under Catch2's default random order each process picks a different seed, so
# shards overlap and ~1/3 of the suite runs in none of them. Python3 is required
# here so `DishTests.shards_run_every_case_once` verifies every single case runs
# in exactly one shard.
set(DISH_TEST_SHARDS "0" CACHE STRING
    "When > 0, register DishTests in CTest as N Catch2 shards instead of one entry per TEST_CASE")
if(DISH_TEST_SHARDS GREATER 0)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    math(EXPR _dish_last_shard "${DISH_TEST_SHARDS} - 1")
    foreach(_shard RANGE 0 ${_dish_last_shard})
        add_test(NAME "DishTests.shard_${_shard}"
            COMMAND DishTests --order lex --shard-count ${DISH_TEST_SHARDS} --shard-index ${_shard})
    endforeach()
    add_test(NAME DishTests.shards_run_every_case_once
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/scripts/check-test-shards.py
            ${CMAKE_CTEST_COMMAND} ${CMAKE_BINARY_DIR})
    add_test(NAME CheckTestShardsUnit
        COMMAND ${Python3_EXECUTABLE} -I -m unittest discover
            -s ${CMAKE_SOURCE_DIR}/scripts -p check_test_shards_test.py
            -t ${CMAKE_SOURCE_DIR}/scripts)
else()
    catch_discover_tests(DishTests PROPERTIES SKIP_RETURN_CODE 4)
endif()

# The statistics half of test_tracked_mutex.cpp, so a plain build runs both
# halves. The header is all it needs, so nothing of dish_core (whose mutexes
# are plain here) links in.
if(NOT DISH_LOCK_STATS)
    add_executable(DishTrackedMutexStatsTests test_tracked_mutex.cpp)
    target_include_directories(DishTrackedMutexStatsTests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../src)
    target_compile_definitions(DishTrackedMutexStatsTests PRIVATE DISH_LOCK_STATS)
    target_link_libraries(DishTrackedMutexStatsTests
        PRIVATE
            Catch2::Catch2WithMain
            Threads::Threads
            dish_warnings
            dish_strict)
    catch_discover_tests(DishTrackedMutexStatsTests TEST_PREFIX "lockstats/")
    # ctest lists it beside DishTests, and the sanitizer lanes build DishTests
    # alone; an unbuilt twin would read as a failing test.
    add_dependencies(DishTests DishTrackedMutexStatsTests)
endif()

# The lock-law ratchet reads the lock statistics, so only a DISH_LOCK_STATS
# build has it. It wires the real objects through tests/HotPathRig.h, which the
# input-path bench shares; main.cpp is the suite's own, for its one
# QCoreApplication.
if(DISH_LOCK_STATS)
    add_executable(DishLockLawTests main.cpp test_lock_laws.cpp)
    target_include_directories(DishLockLawTests
        PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/enet/include)
    target_link_libraries(DishLockLawTests
        PRIVATE
            dish_app_qml
            Qt6::Network
            Catch2::Catch2
            dish_warnings
            dish_strict)
    catch_discover_tests(DishLockLawTests PROPERTIES SKIP_RETURN_CODE 4)
endif()

# Zero-allocation and system-call hot-path ratchets & headless QtQuickTest runtime
# flow suite. All are skipped in sanitizer builds (ASan intercepts global operator
# new, a sanitizer's runtime makes system calls of its own, TSan lacks QtQuick
# instrumentation) and lock-stats builds (which build only
# DishTests + DishLockLawTests). In plain debug/release/coverage builds they
# build automatically alongside DishTests and run in ctest.
if(DISH_SANITIZER STREQUAL "" AND NOT DISH_LOCK_STATS)
    add_executable(DishAllocLawTests test_allocation_laws.cpp test_syscall_laws.cpp)
    target_include_directories(DishAllocLawTests PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../src
        ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/enet/include)
    target_link_libraries(DishAllocLawTests
        PRIVATE
            dish_app_qml
            OpenSSL::Crypto
            Catch2::Catch2WithMain
            dish_warnings
            dish_strict)
    catch_discover_tests(DishAllocLawTests TEST_PREFIX "alloclaws/")
    add_dependencies(DishTests DishAllocLawTests)

    find_package(Qt6 QUIET OPTIONAL_COMPONENTS QuickTest)
    if(Qt6QuickTest_FOUND)
        add_executable(DishQmlFlowTests
            qml/tst_qml_flows.cpp
            ${CMAKE_SOURCE_DIR}/src/qml/ImageProviders.h
            ${CMAKE_SOURCE_DIR}/src/qml/ImageProviders.cpp
            ${CMAKE_SOURCE_DIR}/src/qml/chrome/ThemeBridge.h
            ${CMAKE_SOURCE_DIR}/src/qml/chrome/ThemeBridge.cpp
            ${CMAKE_SOURCE_DIR}/src/qml/chrome/TokensBridge.h
            ${CMAKE_SOURCE_DIR}/src/qml/chrome/TokensBridge.cpp
            ${CMAKE_SOURCE_DIR}/resources/icons.qrc)
        target_include_directories(DishQmlFlowTests PRIVATE
            ${CMAKE_SOURCE_DIR}/src
            ${CMAKE_SOURCE_DIR}/src/qml
            ${CMAKE_SOURCE_DIR}/src/qml/chrome)
        target_compile_definitions(DishQmlFlowTests PRIVATE
            QUICK_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/qml"
            DISH_QML_SRC_DIR="${CMAKE_SOURCE_DIR}/src/qml"
            DISH_QML_IMPORT_DIR="${CMAKE_BINARY_DIR}/qml")
        target_link_libraries(DishQmlFlowTests
            PRIVATE
                dish_app_qml
                dish_kit_face
                dish_kit_faceplugin
                Qt6::DBus
                Qt6::Quick
                Qt6::Qml
                Qt6::QuickControls2
                Qt6::QuickTest
                Qt6::Svg
                dish_warnings
                dish_strict)
        add_test(NAME DishQmlFlowTests
            COMMAND DishQmlFlowTests -v1 -input "${CMAKE_CURRENT_SOURCE_DIR}/qml")
        set_tests_properties(DishQmlFlowTests PROPERTIES
            ENVIRONMENT
                "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;QT_QUICK_CONTROLS_STYLE=Basic")
        add_dependencies(DishTests DishQmlFlowTests)
    endif()
endif()

# Pure zero-Qt core smoke test target: links ONLY dish_pure_core so any
# accidental Qt/SDL/Models dependency in src/core/ or src/architecture/ fails
# at compile/link time.
add_executable(DishCoreTests
    test_kernel.cpp
    test_async_state.cpp
    test_bits.cpp
    test_deadzones.cpp
    test_hex.cpp
    test_catalog_prewarm.cpp
    test_update_version.cpp
    test_update_machine.cpp
    test_capture_mode.cpp
    test_sdl_motion_convert.cpp
    test_screen_transient_clock.cpp
    test_multi_stream_session_reducer.cpp
    test_binding_draft_reducer.cpp
    test_install_identity_core.cpp
    test_fixed_slab_pool.cpp
    test_turn_queue.cpp)
set_target_properties(DishCoreTests PROPERTIES AUTOMOC OFF AUTORCC OFF)
target_link_libraries(DishCoreTests
    PRIVATE
        dish_pure_core
        Catch2::Catch2WithMain
        dish_warnings
        dish_strict)
catch_discover_tests(DishCoreTests TEST_PREFIX "core/")
add_dependencies(DishTests DishCoreTests)

find_package(Python3 QUIET COMPONENTS Interpreter)
if(Python3_FOUND)
    add_test(NAME ArchitectureGuardsUnit
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/scripts/test_check_architecture.py)
    add_test(NAME ArchitectureGuards
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/scripts/check-architecture.py)
    add_test(NAME NetworkImportsAuditUnit
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/scripts/check_network_imports_test.py)
    add_test(NAME DishTests.network_imports_audited
        COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/scripts/check-network-imports.py
            $<TARGET_FILE:DishTests>)
    if(NOT DISH_TEST_SHARDS GREATER 0)
        add_test(NAME CheckTestShardsUnit
            COMMAND ${Python3_EXECUTABLE} -I -m unittest discover
                -s ${CMAKE_SOURCE_DIR}/scripts -p check_test_shards_test.py
                -t ${CMAKE_SOURCE_DIR}/scripts)
    endif()
endif()

# Live Satellite E2E target (ERR-UX-13): runs via scripts/e2e_local.sh when
# DISH_E2E_HOST is configured; cleanly skips in headless CI when unset.
add_executable(DishLiveSatelliteE2ETests
    main.cpp
    e2e/test_live_satellite_e2e.cpp)
target_link_libraries(DishLiveSatelliteE2ETests
    PRIVATE
        dish_app_qml
        Catch2::Catch2
        dish_warnings
        dish_strict)
add_test(NAME DishLiveSatelliteE2ETests COMMAND DishLiveSatelliteE2ETests)
set_tests_properties(DishLiveSatelliteE2ETests PROPERTIES SKIP_RETURN_CODE 4)
add_dependencies(DishTests DishLiveSatelliteE2ETests)

# Every executable declared here or in a folder below, so a new one cannot run on the settings of
# whoever starts it (HermeticProcess.cpp), open their controllers (HermeticPads.cpp), or reach a
# host on their network (HermeticNetwork.cpp). ENABLE_EXPORTS puts the visibility("default")
# interpositions into the dynamic symbol table so shared libraries (Qt6Network, SDL2) resolve
# through them too. Runs deferred once every subdirectory has declared its targets.
set(_dish_tests_root "${CMAKE_CURRENT_SOURCE_DIR}")
function(dish_isolate_tests folder)
    # Two without any network code, and the harness for the live satellite its environment names.
    set(no_network_guard DishCoreTests DishTrackedMutexStatsTests DishLiveSatelliteE2ETests)
    get_property(targets DIRECTORY ${folder} PROPERTY BUILDSYSTEM_TARGETS)
    foreach(target IN LISTS targets)
        get_target_property(type ${target} TYPE)
        if(NOT type STREQUAL "EXECUTABLE")
            continue()
        endif()
        target_sources(${target} PRIVATE
            "${_dish_tests_root}/HermeticProcess.cpp"
            "${_dish_tests_root}/HermeticPads.cpp")
        target_link_libraries(${target} PRIVATE ${CMAKE_DL_LIBS})
        set_target_properties(${target} PROPERTIES ENABLE_EXPORTS ON)
        if(NOT target IN_LIST no_network_guard)
            target_sources(${target} PRIVATE "${_dish_tests_root}/HermeticNetwork.cpp")
        endif()
    endforeach()
    get_property(folders DIRECTORY ${folder} PROPERTY SUBDIRECTORIES)
    foreach(below IN LISTS folders)
        dish_isolate_tests(${below})
    endforeach()
endfunction()
cmake_language(DEFER CALL dish_isolate_tests ${CMAKE_CURRENT_SOURCE_DIR})

# Holds the rule above to its word.
add_subdirectory(isolation)
