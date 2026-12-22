cmake_minimum_required(VERSION 3.16)
project(pathguard_mapping_cpp)

if(NOT CMAKE_CXX_STANDARD)
  set(CMAKE_CXX_STANDARD 17)
endif()
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(CMAKE_COMPILER_IS_GNUCXX OR CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  add_compile_options(-Wall -Wextra -Wpedantic)
endif()

find_package(ament_cmake REQUIRED)
find_package(rclcpp REQUIRED)
find_package(rclcpp_components REQUIRED)
find_package(nav_msgs REQUIRED)
find_package(sensor_msgs REQUIRED)
find_package(std_msgs REQUIRED)
find_package(rtabmap_msgs REQUIRED)
find_package(cv_bridge REQUIRED)
find_package(OpenCV REQUIRED COMPONENTS core imgproc)

# Pure C++17 + OpenCV core library (zero ROS dependencies for fast isolated unit testing).
add_library(pathguard_mapping_core SHARED
  src/quality_core.cpp
)
target_include_directories(pathguard_mapping_core PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:include>
  ${OpenCV_INCLUDE_DIRS}
)
target_link_libraries(pathguard_mapping_core PUBLIC
  ${OpenCV_LIBS}
)

# ROS 2 composable nodes (also builds standalone executables).
add_library(pathguard_mapping_components SHARED
  src/quality_gate_component.cpp
  src/health_monitor_component.cpp
  src/map_monitor_component.cpp
)
target_include_directories(pathguard_mapping_components PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:include>
)
target_link_libraries(pathguard_mapping_components
  pathguard_mapping_core
)
ament_target_dependencies(pathguard_mapping_components
  rclcpp
  rclcpp_components
  nav_msgs
  sensor_msgs
  std_msgs
  rtabmap_msgs
  cv_bridge
)

rclcpp_components_register_node(pathguard_mapping_components
  PLUGIN "pathguard_mapping_cpp::QualityGateComponent"
  EXECUTABLE quality_gate_node
)
rclcpp_components_register_node(pathguard_mapping_components
  PLUGIN "pathguard_mapping_cpp::HealthMonitorComponent"
  EXECUTABLE health_monitor_node
)
rclcpp_components_register_node(pathguard_mapping_components
  PLUGIN "pathguard_mapping_cpp::MapMonitorComponent"
  EXECUTABLE map_monitor_node
)

install(TARGETS
  pathguard_mapping_core
  pathguard_mapping_components
  ARCHIVE DESTINATION lib
  LIBRARY DESTINATION lib
  RUNTIME DESTINATION bin
)

install(DIRECTORY include/
  DESTINATION include
)

install(DIRECTORY launch
  DESTINATION share/${PROJECT_NAME}
)

if(BUILD_TESTING)
  find_package(ament_cmake_gtest REQUIRED)
  ament_add_gtest(test_quality_core tests/test_quality_core.cpp)
  if(TARGET test_quality_core)
    target_link_libraries(test_quality_core pathguard_mapping_core)
  endif()
endif()

ament_export_include_directories(include)
ament_export_libraries(pathguard_mapping_core pathguard_mapping_components)
ament_package()
