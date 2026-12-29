cmake_minimum_required(VERSION 3.16)
project(PathGuardAlgo LANGUAGES CXX)

if(NOT CMAKE_CXX_STANDARD)
    set(CMAKE_CXX_STANDARD 17)
endif()
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(CMAKE_COMPILER_IS_GNUCXX OR CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    add_compile_options(-Wall -Wextra -Wpedantic)
endif()
if(MSVC)
    add_compile_options(/utf-8)
endif()

add_library(pathguard_algo STATIC
    src/map/Costmap2D.cpp
    src/localization/PdrMapMatcher.cpp
    src/localization/IndoorOutdoorFusion.cpp
    src/planning/DynamicAStarPlanner.cpp
)

target_include_directories(pathguard_algo PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

enable_testing()
add_executable(board_step_replay tools/board_step_replay.cpp)
target_include_directories(board_step_replay PRIVATE
    include "${CMAKE_CURRENT_SOURCE_DIR}/../../02_hi3861_radar_cane/include")

add_executable(pathguard_step_length_tests tests/test_step_length.cpp)
target_link_libraries(pathguard_step_length_tests PRIVATE pathguard_algo)
add_test(NAME PathGuardStepLengthTests COMMAND pathguard_step_length_tests)

add_executable(pathguard_algo_tests
    tests/test_algo_smoke.cpp
)
target_link_libraries(pathguard_algo_tests PRIVATE pathguard_algo)
add_test(NAME PathGuardAlgoTests COMMAND pathguard_algo_tests
    "${CMAKE_CURRENT_SOURCE_DIR}/../slam_rtabmap/maps/corridor_demo.yaml")

add_executable(pathguard_localization_benchmark
    tests/test_localization_benchmark.cpp
)
target_link_libraries(pathguard_localization_benchmark PRIVATE pathguard_algo)
add_test(NAME PathGuardLocalizationBenchmark COMMAND pathguard_localization_benchmark
    "${CMAKE_CURRENT_SOURCE_DIR}/../slam_rtabmap/maps/corridor_demo.yaml")

add_executable(pathguard_fusion_benchmark
    tests/test_fusion_benchmark.cpp
)
target_link_libraries(pathguard_fusion_benchmark PRIVATE pathguard_algo)
add_test(NAME PathGuardFusionBenchmark COMMAND pathguard_fusion_benchmark
    "${CMAKE_CURRENT_SOURCE_DIR}/../slam_rtabmap/maps/corridor_demo.yaml")
