cmake_minimum_required(VERSION 3.21)
project(PathGuardAlgo LANGUAGES CXX)

add_library(pathguard_algo STATIC
    src/map/Costmap2D.cpp
    src/localization/PdrMapMatcher.cpp
    src/planning/DynamicAStarPlanner.cpp
)

target_include_directories(pathguard_algo PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

add_executable(pathguard_algo_tests
    tests/test_algo_smoke.cpp
)
target_link_libraries(pathguard_algo_tests PRIVATE pathguard_algo)
add_test(NAME PathGuardAlgoTests COMMAND pathguard_algo_tests)