cmake_minimum_required(VERSION 3.21)

message(STATUS "Building with CMake V${CMAKE_VERSION}")
project(
    navit
    VERSION 0.6.0
    LANGUAGES C CXX)

include_directories("${CMAKE_BINARY_DIR}")

option(NAVIT_ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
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
    set(LOCALE_DIR
        locale
        CACHE PATH "Navit locale path")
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
    set(LOCALE_DIR
        share/locale
        CACHE PATH "Navit locale path")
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
set(LOCALEDIR "${LOCALE_DIR}")

# Log messages have the name of the function in release builds, too
add_definitions(-DQT_MESSAGELOGCONTEXT)
add_definitions("-DBIN_DIR=\"${BIN_DIR}\"")
add_definitions("-DSHARE_DIR=\"${SHARE_DIR}\"")
add_definitions("-DLOCALE_DIR=\"${LOCALE_DIR}\"")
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
option(BUILD_MAPTOOL "Build maptool utility (kept decoupled from core app)" OFF)
option(USE_ROUTING "Enable routing support" ON)
option(USE_PLUGINS "Enable dynamically loaded gmodule plugins" ON)
option(USE_SVG "Enable SVG icons" ON)

if(NOT CACHE_SIZE)
    set(CACHE_SIZE 1048576)
endif()

include(CheckIncludeFiles)
include(CheckLibraryExists)
include(CheckFunctionExists)
include(CheckSymbolExists)

if(ANDROID)
    set(ENV{PKG_CONFIG_DIR} "")
    set(ENV{PKG_CONFIG_LIBDIR} "${CMAKE_SYSROOT}/usr/lib/pkgconfig:${CMAKE_SYSROOT}/usr/share/pkgconfig")
    set(ENV{PKG_CONFIG_SYSROOT_DIR} ${CMAKE_SYSROOT})
endif()

# ######################################################################################################################
# pkg-config based detection (GLOBAL imported targets visible to sibling subdirectories like tests/)
# ######################################################################################################################
find_package(PkgConfig REQUIRED)

pkg_check_modules(GMODULE REQUIRED IMPORTED_TARGET GLOBAL gmodule-2.0)
set(HAVE_GMODULE 1)

pkg_check_modules(GLIB2 REQUIRED IMPORTED_TARGET GLOBAL glib-2.0>=2.10)
set(HAVE_GLIB 1)

pkg_check_modules(FONTCONFIG REQUIRED IMPORTED_TARGET GLOBAL "fontconfig >= 2.2.0")
set(HAVE_FONTCONFIG 1)

pkg_check_modules(ZLIB REQUIRED IMPORTED_TARGET GLOBAL zlib)
set(HAVE_ZLIB 1)

find_package(LibLZMA)
if(LIBLZMA_FOUND)
    set(HAVE_LZMA 1)
    include_directories(${LIBLZMA_INCLUDE_DIRS})
endif()

find_package(Freetype)
find_package(Threads)
find_package(Gettext)
if(GETTEXT_FOUND)
    set(USE_NATIVE_LANGUAGE_SUPPORT 1)
endif()

# Qt 6 detection
find_package(Qt6 REQUIRED COMPONENTS Core Gui Quick Svg)
find_package(Qt6 OPTIONAL_COMPONENTS QuickControls2 Positioning Quick3D TextToSpeech Test)
qt_standard_project_setup()

# Platform checks required by config.h.in
check_include_files(wordexp.h HAVE_WORDEXP)
check_include_files(endian.h HAVE_ENDIAN_H)
check_include_files(stdint.h HAVE_STDINT_H)
if(NOT WIN32)
    check_include_files(byteswap.h HAVE_BYTESWAP_H)
endif()
check_include_files(sys/shm.h HAVE_SHMEM)
check_include_files(locale.h HAVE_LC_MESSAGES)
check_include_files(libintl.h HAVE_LIBINTL)
check_include_files(sys/time.h HAVE_SYS_TIME_H)
check_include_files(getopt.h HAVE_GETOPT_H)
check_include_files(string.h HAVE_STRING_H)
check_include_files(malloc.h HAVE_MALLOC_H)
check_include_files("sys/param.h;sys/mount.h" HAVE_SYS_MOUNT_H)
check_include_files(unistd.h HAVE_UNISTD_H)

check_function_exists(snprintf HAVE_SNPRINTF)
if(NOT HAVE_SNPRINTF)
    check_function_exists(_snprintf HAVE_DECL__SNPRINTF)
    if(HAVE_DECL__SNPRINTF)
        set(HAVE_SNPRINTF 1)
    endif()
endif()
check_function_exists(gettimeofday HAVE_GETTIMEOFDAY)
check_symbol_exists(system stdlib.h HAVE_SYSTEM)
check_symbol_exists(stpcpy string.h HAVE_STPCPY)
check_function_exists(sbrk HAVE_SBRK)
check_function_exists(getdelim HAVE_GETDELIM)
check_function_exists(fsync HAVE_FSYNC)
check_function_exists(getcwd HAVE_GETCWD)
check_function_exists(memalign HAVE_MEMALIGN)
check_function_exists(valloc HAVE_VALLOC)
check_function_exists(posix_memalign HAVE_POSIX_MEMALIGN)
check_function_exists(popen HAVE_POPEN)
check_function_exists(_atoi64 HAVE__ATOI64)

if(HAVE_LIBINTL)
    check_library_exists(intl libintl_fprintf "" NEEDS_LIBINTL)
    if(NEEDS_LIBINTL)
        list(APPEND NAVIT_LIBS intl)
        set(INTL_LIBS intl)
    endif()
endif()

if(CMAKE_USE_PTHREADS_INIT AND NOT ANDROID)
    list(APPEND NAVIT_LIBS pthread)
endif()

# Platform specific settings
if(WIN32)
    set(HAVE_API_WIN32_BASE 1)
    set(HAVE_API_WIN32 1)
    set(HAVE_STDINT_H 1)
    set(HAVE_PRAGMA_PACK 1)
    set(EZXML_NOMMAP 1)
    set(USE_NATIVE_LANGUAGE_SUPPORT 1)

    if(NOT GMODULE_FOUND)
        set(USE_PLUGINS OFF)
    endif()

    check_library_exists(ws2_32 WSAStartup "" HAVE_WINSOCK)
    if(HAVE_WINSOCK)
        list(APPEND NAVIT_LIBS ws2_32)
    endif()
    list(APPEND NAVIT_LIBS winmm)
    if(MSVC)
        enable_language(RC)
    endif()
endif()

if(USE_PLUGINS)
    set(MODULE_BUILD_TYPE "MODULE")
    if(NOT WIN32)
        list(APPEND NAVIT_LIBS dl)
    endif()
else()
    set(MODULE_BUILD_TYPE "STATIC")
endif()

if(CMAKE_SIZEOF_VOID_P LESS 8)
    set(BUILD_MAPTOOL OFF)
endif()

if(BUILD_MAPTOOL)
    find_package(Protobuf-c)
    if(NOT PROTOBUF_C_FOUND)
        message(WARNING "BUILD_MAPTOOL=ON but protobuf-c not found; disabling maptool.")
        set(BUILD_MAPTOOL OFF)
    endif()
endif()

configure_file("${CMAKE_CURRENT_SOURCE_DIR}/config.h.in" "${CMAKE_CURRENT_BINARY_DIR}/config.h")

message(STATUS "Use plugins: ${MODULE_BUILD_TYPE} (USE_PLUGINS=${USE_PLUGINS})")
message(STATUS "LZMA support: ${HAVE_LZMA}")
message(STATUS "BUILD_MAPTOOL: ${BUILD_MAPTOOL}")

enable_testing()
add_subdirectory(navit)
add_subdirectory(tests)
