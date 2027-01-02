# As easy to miss as a new test executable can be: in a folder of its own, declared below the rule
# that isolates them (../CMakeLists.txt), and with its libraries behind another target. It runs the
# cases of the three guards, so it fails when the rule misses it.
add_library(dish_isolation_libraries INTERFACE)
target_link_libraries(dish_isolation_libraries INTERFACE
    dish_io
    Qt6::Network
    Catch2::Catch2)

add_executable(DishIsolationTests
    ../main.cpp
    ../test_hermetic_network.cpp
    ../test_hermetic_pads.cpp
    ../test_hermetic_process.cpp)
target_include_directories(DishIsolationTests PRIVATE ..)
target_link_libraries(DishIsolationTests PRIVATE dish_isolation_libraries dish_warnings dish_strict)
catch_discover_tests(DishIsolationTests TEST_PREFIX "isolation/")
add_dependencies(DishTests DishIsolationTests)
