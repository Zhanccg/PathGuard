cmake_minimum_required(VERSION 3.21)
project(PathGuardDisplayHub LANGUAGES CXX)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Quick Network WebSockets)
qt_standard_project_setup()

qt_add_executable(PathGuardHub
    src/main.cpp
    src/hub/DisplayHubController.cpp
    src/network/CaneUdpReceiver.cpp
    src/network/HarmonyWsHub.cpp
    src/render/MapQuickItem.cpp
)

qt_add_qml_module(PathGuardHub
    URI PathGuardUI
    VERSION 1.0
    QML_FILES
        qml/Main.qml
        qml/components/MapCanvasView.qml
        qml/components/RadarAlertPanel.qml
        qml/js/CoordTransform.js
)

target_include_directories(PathGuardHub PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(PathGuardHub PRIVATE
    pathguard_algo
    Qt6::Core
    Qt6::Gui
    Qt6::Quick
    Qt6::Network
    Qt6::WebSockets
)