cmake_minimum_required(VERSION 3.21)
project(PathGuardDisplayHub LANGUAGES CXX)

if(NOT DEFINED CMAKE_PREFIX_PATH OR CMAKE_PREFIX_PATH STREQUAL "")
    if(DEFINED ENV{QTDIR} AND NOT "$ENV{QTDIR}" STREQUAL "")
        list(APPEND CMAKE_PREFIX_PATH "$ENV{QTDIR}")
    elseif(EXISTS "/home/pegasus/Qt/6.12.1/gcc_64")
        list(APPEND CMAKE_PREFIX_PATH "/home/pegasus/Qt/6.12.1/gcc_64")
    endif()
endif()
find_package(Qt6 REQUIRED COMPONENTS Core Gui Quick Quick3D Network WebSockets)
qt_standard_project_setup()

qt_add_executable(PathGuardHub
    src/main.cpp
    src/hub/DisplayHubController.cpp
    src/network/CaneUdpReceiver.cpp
    src/network/AndroidWsHub.cpp
    src/render/MapQuickItem.cpp
    src/render/PointCloudGeometry.cpp
    src/gait/GaitInferencer.cpp
)

qt_add_qml_module(PathGuardHub
    URI PathGuardUI
    VERSION 1.0
    QML_FILES
        qml/Main.qml
        qml/components/MapCanvasView.qml
        qml/components/RadarAlertPanel.qml
        qml/components/Statuspanel.qml
        qml/components/Hi3861.qml
        qml/components/GaitDecisionCard.qml
        qml/pages/MapPage.qml
        qml/pages/StatusPage.qml
        qml/pages/RadarPage.qml
        qml/js/CoordTransform.js
)

target_include_directories(PathGuardHub PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_compile_definitions(PathGuardHub PRIVATE
    PATHGUARD_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
)

target_link_libraries(PathGuardHub PRIVATE
    pathguard_algo
    Qt6::Core
    Qt6::Gui
    Qt6::Quick
    Qt6::Quick3D
    Qt6::Network
    Qt6::WebSockets
)

# 可选 ONNX Runtime 步态模型推理（未找到时自动回退到传统波峰计步）
option(PATHGUARD_WITH_ONNX "Enable ONNX Runtime gait inference when available" ON)
set(ONNXRUNTIME_ROOT "" CACHE PATH "ONNX Runtime C++ package root (include/ + lib/)")
if(NOT ONNXRUNTIME_ROOT)
    if(DEFINED ENV{ONNXRUNTIME_ROOT} AND NOT "$ENV{ONNXRUNTIME_ROOT}" STREQUAL "")
        set(ONNXRUNTIME_ROOT "$ENV{ONNXRUNTIME_ROOT}")
    elseif(EXISTS "/home/pegasus/onnxruntime-1.23.2")
        set(ONNXRUNTIME_ROOT "/home/pegasus/onnxruntime-1.23.2")
    endif()
endif()
if(PATHGUARD_WITH_ONNX AND EXISTS "${ONNXRUNTIME_ROOT}/include/onnxruntime_cxx_api.h")
    find_library(ONNXRUNTIME_LIB onnxruntime PATHS "${ONNXRUNTIME_ROOT}/lib" NO_DEFAULT_PATH)
    if(ONNXRUNTIME_LIB)
        message(STATUS "PathGuardHub: ONNX Runtime enabled (${ONNXRUNTIME_LIB})")
        target_compile_definitions(PathGuardHub PRIVATE PATHGUARD_HAS_ONNXRUNTIME=1)
        target_include_directories(PathGuardHub PRIVATE "${ONNXRUNTIME_ROOT}/include")
        target_link_libraries(PathGuardHub PRIVATE "${ONNXRUNTIME_LIB}")
        # Avoid loading an older Windows system runtime with an incompatible API.
        if(WIN32 AND EXISTS "${ONNXRUNTIME_ROOT}/lib/onnxruntime.dll")
            add_custom_command(TARGET PathGuardHub POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${ONNXRUNTIME_ROOT}/lib/onnxruntime.dll" "$<TARGET_FILE_DIR:PathGuardHub>"
                VERBATIM)
        endif()
        set_target_properties(PathGuardHub PROPERTIES
            BUILD_RPATH "${ONNXRUNTIME_ROOT}/lib"
            INSTALL_RPATH "${ONNXRUNTIME_ROOT}/lib"
        )
    else()
        message(STATUS "PathGuardHub: ONNX Runtime headers found but libonnxruntime not found; gait legacy fallback")
    endif()
else()
    message(STATUS "PathGuardHub: ONNX Runtime not found; gait legacy peak detector fallback")
endif()
