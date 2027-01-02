# The input-path latency bench. Bench-only: nothing here reaches the app or a package. Its vigem
# mode is Windows-only, so this build has the synthetic mode alone.

# A DISH_LOCK_STATS build compiles every TrackedMutex with counters, so its bench is the lockstats
# twin and the plain build's is the one whose latencies are reported.
if(DISH_LOCK_STATS)
    set(DISH_INPUT_PATH_BENCH bench_input_path_lockstats)
else()
    set(DISH_INPUT_PATH_BENCH bench_input_path)
endif()

# The smoke below is a test, so it runs on no one's settings and opens no one's controllers.
# No HermeticNetwork.cpp: it would sit in front of the sendto the bench measures.
add_executable(${DISH_INPUT_PATH_BENCH}
    input_path_bench.cpp
    ${PROJECT_SOURCE_DIR}/tests/HermeticProcess.cpp
    ${PROJECT_SOURCE_DIR}/tests/HermeticPads.cpp)
set_target_properties(${DISH_INPUT_PATH_BENCH} PROPERTIES ENABLE_EXPORTS ON)
target_include_directories(${DISH_INPUT_PATH_BENCH} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${PROJECT_SOURCE_DIR}/tests
    ${PROJECT_SOURCE_DIR}/third_party/enet/include)
target_link_libraries(${DISH_INPUT_PATH_BENCH}
    PRIVATE
        dish_app_qml
        Qt6::Network
        ${CMAKE_DL_LIBS}
        dish_warnings
        dish_strict)

if(DISH_BUILD_TESTS)
    add_test(NAME ${DISH_INPUT_PATH_BENCH}_smoke
        COMMAND ${DISH_INPUT_PATH_BENCH} --smoke
            --json ${CMAKE_CURRENT_BINARY_DIR}/${DISH_INPUT_PATH_BENCH}_smoke.json)
    # The smoke run judges every producer's pacing, which a parallel test's load would skew.
    set_tests_properties(${DISH_INPUT_PATH_BENCH}_smoke PROPERTIES RUN_SERIAL TRUE)
endif()
