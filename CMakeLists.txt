cmake_minimum_required(VERSION 3.21)

message(STATUS "Building with CMake V${CMAKE_VERSION}")
project(
    navit
    VERSION 0.6.0
    LANGUAGES CXX)

include_directories("${CMAKE_BINARY_DIR}")

option(NAVIT_ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(NAVIT_ENABLE_TRAFFIC "Avoid traffic jams and closed roads, needs a plugin for traffic information" OFF)
option(NAVIT_ENABLE_VALHALLA "Calculate routes on the routing data of map packages. Downloads and builds Valhalla" OFF)
option(NAVIT_ENABLE_DOWNLOADS "Can load files from the internet, for the maps" ON)
option(NAVIT_ENABLE_PACKAGE_SEARCH "Can read the search index of map packages, with the SQLite in this repository" ON)
# Releases switch it off: Qt Quick 3D is offered under GPLv3 or a commercial licence, Navit is GPLv2 only
option(NAVIT_ENABLE_QUICK3D "Can also draw the map with Qt Quick 3D if it is found, only for comparison" ON)
if(NAVIT_ENABLE_SANITIZERS)
    if(MSVC)
        message(WARNING "NAVIT_ENABLE_SANITIZERS is only configured for GCC/Clang builds.")
    elseif(MINGW AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        message(WARNING "MinGW GCC does not ship libasan/libubsan; ignoring NAVIT_ENABLE_SANITIZERS.")
    else()
        add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
        add_link_options(-fsanitize=address,undefined)
    endif()
endif()

set(CMAKE_INCLUDE_CURRENT_DIR ON)

set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT MSVC)
    # The same results on all processors, ARM64 would round a multiplication with an addition only once
    add_compile_options(-ffp-contract=off)
    # No casts and null pointers in the style of C
    add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-Wold-style-cast>
                        $<$<COMPILE_LANGUAGE:CXX>:-Wzero-as-null-pointer-constant>)
endif()

set(NAVIT_VERSION_MAJOR "${PROJECT_VERSION_MAJOR}")
set(NAVIT_VERSION_MINOR "${PROJECT_VERSION_MINOR}")
set(NAVIT_VERSION_PATCH "${PROJECT_VERSION_PATCH}")
set(PACKAGE_VERSION "${PROJECT_VERSION}")
set(PACKAGE_NAME "navit-git")
set(PACKAGE
    "navit"
    CACHE STRING "Navit package name")
set(PACKAGE_STRING "${PACKAGE} ${PACKAGE_VERSION}")

list(APPEND CMAKE_MODULE_PATH "${CMAKE_SOURCE_DIR}/cmake/")

include("${PROJECT_SOURCE_DIR}/cmake/navit_macros.cmake")

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE
        RelWithDebInfo
        CACHE STRING "Choose the type of build, options are: None Debug Release RelWithDebInfo MinSizeRel." FORCE)
endif()

# Binary name and install paths
set(NAVIT_BINARY
    navit
    CACHE STRING "Navit binary name")

if(WIN32)
    set(BIN_DIR
        bin
        CACHE PATH "Navit bin path")
    set(SHARE_DIR
        ./
        CACHE PATH "Navit share path")
    set(IMAGE_DIR
        icons
        CACHE PATH "Navit image path")
    set(TEXTURE_DIR
        textures
        CACHE PATH "Navit texture path")
    set(LIB_DIR
        lib/navit
        CACHE PATH "Navit plugin path")
else()
    set(BIN_DIR
        bin
        CACHE PATH "Navit bin path")
    set(SHARE_DIR
        share/navit
        CACHE PATH "Navit share path")
    set(IMAGE_DIR
        share/navit/icons
        CACHE PATH "Navit image path")
    set(TEXTURE_DIR
        share/navit/textures
        CACHE PATH "Navit texture path")
    if(NOT LIBDIR)
        if(CMAKE_SIZEOF_VOID_P EQUAL 4)
            set(LIB_DIR
                lib/${PACKAGE}
                CACHE PATH "Navit 32bit lib path")
        else()
            set(LIB_DIR
                lib64/${PACKAGE}
                CACHE PATH "Navit 64bit lib path")
        endif()
    else()
        set(LIB_DIR
            ${LIBDIR}/${PACKAGE}
            CACHE PATH "Navit lib path")
    endif()
endif()

set(MAN_DIR
    share/man/man1
    CACHE PATH "Navit man path")
set(HOMECONFIG_DIR
    .navit
    CACHE PATH "Navit config path in home dir")

# Log messages have the name of the function in release builds, too
add_definitions(-DQT_MESSAGELOGCONTEXT)
add_definitions("-DBIN_DIR=\"${BIN_DIR}\"")
add_definitions("-DSHARE_DIR=\"${SHARE_DIR}\"")
add_definitions("-DIMAGE_DIR=\"${IMAGE_DIR}\"")
add_definitions("-DTEXTURE_DIR=\"${TEXTURE_DIR}\"")
add_definitions("-DMAN_DIR=\"${MAN_DIR}\"")
add_definitions("-DHOMECONFIG_DIR=\"${HOMECONFIG_DIR}\"")
add_definitions("-DLIB_DIR=\"${LIB_DIR}\"")

if(EXTRA_LIBS)
    list(APPEND NAVIT_LIBS ${EXTRA_LIBS})
endif()

if(EXTRA_INCLUDES)
    include_directories(${EXTRA_INCLUDES})
endif()

if(EXTRA_LIBDIR)
    link_directories(${EXTRA_LIBDIR})
endif()

if(EXTRA_DEFINES)
    add_definitions("${EXTRA_DEFINES}")
endif()

# Core feature flags
option(USE_ROUTING "Enable routing support" ON)
option(NAVIT_STATIC_PLUGINS "Link the core library and all plugins into the programs" OFF)
option(USE_SVG "Enable SVG icons" ON)

if(ANDROID)
    set(ENV{PKG_CONFIG_DIR} "")
    set(ENV{PKG_CONFIG_LIBDIR} "${CMAKE_SYSROOT}/usr/lib/pkgconfig:${CMAKE_SYSROOT}/usr/share/pkgconfig")
    set(ENV{PKG_CONFIG_SYSROOT_DIR} ${CMAKE_SYSROOT})
endif()

find_package(ZLIB REQUIRED)

find_package(LibLZMA)
if(LIBLZMA_FOUND)
    set(HAVE_LZMA 1)
    include_directories(${LIBLZMA_INCLUDE_DIRS})
endif()

find_package(Threads)

# Qt 6 detection
find_package(Qt6 REQUIRED COMPONENTS Core Gui Network Quick Svg)
find_package(Qt6 OPTIONAL_COMPONENTS QuickControls2 Positioning TextToSpeech Multimedia LinguistTools Test)
# Only graphics_qt links Qt Quick 3D. MapRenderer has replaced it, it is still there to compare them
set(NAVIT_USE_QUICK3D OFF)
if(NAVIT_ENABLE_QUICK3D)
    find_package(Qt6 OPTIONAL_COMPONENTS Quick3D)
    if(TARGET Qt6::Quick3D)
        set(NAVIT_USE_QUICK3D ON)
    endif()
endif()
# MapRenderer draws the map with QRhi, the interface of Qt Gui for the graphics hardware. Only the tool qsb of Qt Shader
# Tools is used, to compile the shaders during the build. Nothing of it gets into the programs.
set(NAVIT_USE_GPU_RENDERER OFF)
find_package(Qt6 OPTIONAL_COMPONENTS GuiPrivate ShaderTools)
if(Qt6_VERSION VERSION_GREATER_EQUAL 6.7
   AND TARGET Qt6::GuiPrivate
   AND TARGET Qt6::qsb)
    set(NAVIT_USE_GPU_RENDERER ON)
endif()
qt_standard_project_setup()

if(CMAKE_USE_PTHREADS_INIT AND NOT ANDROID)
    list(APPEND NAVIT_LIBS pthread)
endif()

# Platform specific settings
if(WIN32)
    # windows.h would define macros that break std::min and std::max
    add_compile_definitions(NOMINMAX)
    if(MSVC)
        enable_language(RC)
    endif()
endif()

configure_file("${CMAKE_CURRENT_SOURCE_DIR}/config.h.in" "${CMAKE_CURRENT_BINARY_DIR}/config.h")

message(STATUS "NAVIT_STATIC_PLUGINS: ${NAVIT_STATIC_PLUGINS}")
message(STATUS "NAVIT_ENABLE_TRAFFIC: ${NAVIT_ENABLE_TRAFFIC}")
message(STATUS "Map drawn with Qt Quick 3D: ${NAVIT_USE_QUICK3D} (NAVIT_ENABLE_QUICK3D: ${NAVIT_ENABLE_QUICK3D})")
message(STATUS "Map drawn with QRhi: ${NAVIT_USE_GPU_RENDERER}")
message(STATUS "LZMA support: ${HAVE_LZMA}")
message(STATUS "NAVIT_ENABLE_DOWNLOADS: ${NAVIT_ENABLE_DOWNLOADS}")
message(STATUS "NAVIT_ENABLE_VALHALLA: ${NAVIT_ENABLE_VALHALLA}")
if(NAVIT_ENABLE_VALHALLA)
    include("${PROJECT_SOURCE_DIR}/cmake/valhalla.cmake")
endif()

message(STATUS "NAVIT_ENABLE_PACKAGE_SEARCH: ${NAVIT_ENABLE_PACKAGE_SEARCH}")

# To install and update maps. The files of the maps are compressed with zstd.
set(NAVIT_USE_MAP_MANAGER OFF)
if(NAVIT_ENABLE_DOWNLOADS)
    # Not every system has the files for find_package()
    find_path(NAVIT_ZSTD_INCLUDE_DIR zstd.h)
    find_library(NAVIT_ZSTD_LIBRARY NAMES zstd zstd_static)
    mark_as_advanced(NAVIT_ZSTD_INCLUDE_DIR NAVIT_ZSTD_LIBRARY)
    if(NAVIT_ZSTD_INCLUDE_DIR AND NAVIT_ZSTD_LIBRARY)
        set(NAVIT_USE_MAP_MANAGER ON)
    endif()
endif()
message(STATUS "Map manager: ${NAVIT_USE_MAP_MANAGER} (needs NAVIT_ENABLE_DOWNLOADS and libzstd)")

if(NAVIT_ENABLE_PACKAGE_SEARCH OR NAVIT_USE_MAP_MANAGER)
    # Only for SQLite and Monocypher, Navit itself has no C
    enable_language(C)
endif()

include("${PROJECT_SOURCE_DIR}/cmake/navit_plugins.cmake")

enable_testing()
add_subdirectory(navit)
add_subdirectory(po)
add_subdirectory(tests)
