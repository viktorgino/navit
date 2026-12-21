cmake_minimum_required(VERSION 3.14)

project(navit_tests VERSION 0.1 LANGUAGES C CXX)

set(CMAKE_INCLUDE_CURRENT_DIR ON)

set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(PkgConfig REQUIRED)
find_package(Qt5 REQUIRED COMPONENTS Core Gui)
pkg_check_modules(GMODULE REQUIRED IMPORTED_TARGET gmodule-2.0)
pkg_check_modules(GLIB2 REQUIRED IMPORTED_TARGET glib-2.0>=2.10)

# testing binary
add_executable(test_graphics_polygons testGraphicsPolygons.cpp)
target_link_libraries(test_graphics_polygons PRIVATE navit_core Qt5::Core Qt5::Gui PkgConfig::GMODULE PkgConfig::GLIB2)

target_include_directories(test_graphics_polygons PRIVATE ${CMAKE_SOURCE_DIR}/navit ${CMAKE_SOURCE_DIR}/navit/includes)
target_compile_definitions(test_graphics_polygons PRIVATE NAVIT_TEST_CONFIG_DIR="${CMAKE_SOURCE_DIR}/navit/config")
# enable testing functionality
enable_testing()

# define tests
add_test(
  NAME test_graphics_polygons
  COMMAND $<TARGET_FILE:test_graphics_polygons>
  )
if(WIN32)
  set_tests_properties(test_graphics_polygons PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:navit_core>")
endif()