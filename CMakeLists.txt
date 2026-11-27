cmake_minimum_required(VERSION 3.21)
project(PathGuard VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

enable_testing()

# 成员 1：核心算法库 (纯 C++17，无 Qt 依赖，默认编译并注册单测)
add_subdirectory(01_slam_and_algo/core_algo_cpp)

# 成员 3：Qt 6 (C++/QML/JS) 监控大屏与数据中转中心 (通过 -DPATHGUARD_BUILD_QT_HUB=ON 开启)
option(PATHGUARD_BUILD_QT_HUB "Build Qt6 display screen and data relay hub (Member 3)" OFF)
if(PATHGUARD_BUILD_QT_HUB)
    add_subdirectory(03_qt_display_hub)
endif()
