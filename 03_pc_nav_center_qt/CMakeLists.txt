cmake_minimum_required(VERSION 3.21)
project(PathGuardPcCenter LANGUAGES CXX)

option(PATHGUARD_BUILD_QT_GUI "Build Qt6/QML/JS big-screen monitoring center (Member C)" OFF)

# ==============================================================================
# 1. 纯 C++17 核心算法静态库 (成员 B 维护，零 Qt 依赖，可独立极速编译与单测)
# ==============================================================================
add_library(pathguard_algo STATIC
    src/map/Costmap2D.cpp
    src/localization/CanePdrEngine.cpp
    src/planning/SafetyAStarPlanner.cpp
)

target_include_directories(pathguard_algo PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

# 核心算法单元测试
add_executable(pathguard_algo_tests
    tests/test_core_interfaces.cpp
)
target_link_libraries(pathguard_algo_tests PRIVATE pathguard_algo)
add_test(NAME PathGuardAlgoTests COMMAND pathguard_algo_tests)

# ==============================================================================
# 2. Qt 6 (C++ / QML / JS) 通信中枢与监控大屏应用 (成员 C 维护)
#    开启方式: cmake -DPATHGUARD_BUILD_QT_GUI=ON ..
# ==============================================================================
if(PATHGUARD_BUILD_QT_GUI)
    find_package(Qt6 REQUIRED COMPONENTS Core Gui Quick Network WebSockets)
    qt_standard_project_setup()

    qt_add_executable(PathGuardCenter
        src/main.cpp
        src/core/AppController.cpp
        src/network/CaneUdpServer.cpp
        src/network/HarmonyWsServer.cpp
        src/network/VirtualCaneSim.cpp
        src/ui_bridge/MapQuickItem.cpp
    )

    qt_add_qml_module(PathGuardCenter
        URI PathGuardUI
        VERSION 1.0
        QML_FILES
            qml/Main.qml
            qml/components/TacticalMapView.qml
            qml/components/CaneAttitudeDial.qml
            qml/components/WaveformChart.qml
            qml/components/SimControlPanel.qml
            qml/js/CoordinateHelper.js
            qml/js/ChartRingBuffer.js
    )

    target_include_directories(PathGuardCenter PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}/src
    )

    target_link_libraries(PathGuardCenter PRIVATE
        pathguard_algo
        Qt6::Core
        Qt6::Gui
        Qt6::Quick
        Qt6::Network
        Qt6::WebSockets
    )
endif()
