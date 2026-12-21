cmake_minimum_required(VERSION 3.14)

project(navit_tests VERSION 0.1 LANGUAGES C CXX)

set(CMAKE_INCLUDE_CURRENT_DIR ON)

set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# testing binary
add_executable(test_graphics_polygons testGraphicsPolygons.cpp)
target_link_libraries(test_graphics_polygons PRIVATE navit_core PkgConfig::GMODULE PkgConfig::GLIB2)

target_include_directories(test_graphics_polygons PRIVATE  ${CMAKE_SOURCE_DIR}/navit)
# enable testing functionality
enable_testing()

# define tests
add_test(
  NAME test_graphics_polygons
  COMMAND $<TARGET_FILE:test_graphics_polygons>
  )