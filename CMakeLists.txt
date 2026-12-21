cmake_minimum_required(VERSION 3.21)

message(STATUS "Building with CMake V${CMAKE_VERSION}")
project(navit C CXX)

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

set(NAVIT_VERSION_MAJOR "0")
set(NAVIT_VERSION_MINOR "5")
set(NAVIT_VERSION_PATCH "5")
set(PACKAGE_VERSION "${NAVIT_VERSION_MAJOR}.${NAVIT_VERSION_MINOR}.${NAVIT_VERSION_PATCH}")
set(PACKAGE_NAME "navit-git")
set(PACKAGE
    "navit"
    CACHE STRING "Navit package name")
set(PACKAGE_STRING "${PACKAGE} ${PACKAGE_VERSION}")

set(CMAKE_MODULE_PATH ${CMAKE_MODULE_PATH} "${CMAKE_SOURCE_DIR}/cmake/")

include("${PROJECT_SOURCE_DIR}/cmake/navit_macros.cmake")

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE
        RelWithDebInfo
        CACHE STRING "Choose the type of build, options are: None Debug Release RelWithDebInfo MinSizeRel." FORCE)
endif(NOT CMAKE_BUILD_TYPE)

# binary name
set(NAVIT_BINARY
    navit
    CACHE STRING "Navit binary name")
# install path
set(BIN_DIR
    bin
    CACHE PATH "Navit bin path")
add_definitions("-DBIN_DIR=\"${BIN_DIR}\"")
set(SHARE_DIR
    share/navit
    CACHE PATH "Navit share path")
add_definitions("-DSHARE_DIR=\"${SHARE_DIR}\"")
set(LOCALE_DIR
    share/locale
    CACHE PATH "Navit locale path")
add_definitions("-DLOCALE_DIR=\"${LOCALE_DIR}\"")
set(IMAGE_DIR
    share/navit/icons
    CACHE PATH "Navit image path")
add_definitions("-DIMAGE_DIR=\"${IMAGE_DIR}\"")
set(TEXTURE_DIR
    share/navit/textures
    CACHE PATH "Navit texture path")
add_definitions("-DTEXTURE_DIR=\"${TEXTURE_DIR}\"")
set(MAN_DIR
    share/man/man1
    CACHE PATH "Navit man path")
add_definitions("-DMAN_DIR=\"${MAN_DIR}\"")
set(HOMECONFIG_DIR
    .navit
    CACHE PATH "Navit config path in home dir")
add_definitions("-DHOMECONFIG_DIR=\"${HOMECONFIG_DIR}\"")
# LIB_DIR
if(UNIX
   AND NOT ANDROID
   AND NOT APPLE)
    if(NOT LIBDIR)
        message(STATUS "LIBDIR variable is not defined. It will be autodetected now.")
        message(STATUS "You can set it manually with -DLIBDIR=<value>")
        # check 64 bit
        if(CMAKE_SIZEOF_VOID_P EQUAL 4)
            set(LIB_DIR
                lib/${PACKAGE}
                CACHE PATH "Navit 32bit bin path")
            message(STATUS "   LIB_DIR (highest subdirectory if LIBDIR) is set to '${LIB_DIR}'")
        else(CMAKE_SIZEOF_VOID_P EQUAL 4)
            set(LIB_DIR
                lib64/${PACKAGE}
                CACHE PATH "Navit 64bit bin path")
            message(STATUS "   LIB_DIR (highest subdirectory if LIBDIR) is set to '${LIB_DIR}'")
        endif(CMAKE_SIZEOF_VOID_P EQUAL 4)
    else(NOT LIBDIR)
        set(LIB_DIR
            ${LIBDIR}/${PACKAGE}
            CACHE PATH "Navit lib path")
        message(STATUS "   LIB_DIR is set to '${LIB_DIR}' because LIBDIR is set to ${LIBDIR}")
    endif(NOT LIBDIR)
else(
    UNIX
    AND NOT ANDROID
    AND NOT APPLE)
    set(LIB_DIR
        lib/navit
        CACHE PATH "Navit unix bin path")
endif(
    UNIX
    AND NOT ANDROID
    AND NOT APPLE)
foreach(EXTRA_MODULE ${EXTRA_MODULES})
    add_module(${EXTRA_MODULE} "extra module specified" TRUE)
endforeach()
add_definitions("-DLIB_DIR=\"${LIB_DIR}\"")

if(EXTRA_LIBS)
    list(APPEND NAVIT_LIBS ${EXTRA_LIBS})
endif(EXTRA_LIBS)

if(EXTRA_INCLUDES)
    include_directories(${EXTRA_INCLUDES})
endif(EXTRA_INCLUDES)

if(EXTRA_LIBDIR)
    link_directories(${EXTRA_LIBDIR})
endif(EXTRA_LIBDIR)

# Detect environment

add_feature(INTERNAL_ESPEAK_COMPLETE "build complete internal libespeak" FALSE)
add_module(font/freetype "freetype not found" FALSE)
add_module(graphics/qt5 "Qt5 libraries not found" FALSE)
add_module(vehicle/gpsd "gpsd lib not found" FALSE)
add_module(binding/win32 "Default" FALSE)
add_module(binding/python "python libraries not found" FALSE)
add_module(speech/cmdline "neither system() nor CreateProcess() found" FALSE)
add_module(speech/qt5_espeak "Qt5 multimedia not found" FALSE)
add_module(vehicle/qt5 "Qt5 libraries not found" FALSE)
add_module(speech/speech_dispatcher "speech_dispatcher lib not found" FALSE)
add_module(autoload/osso "Default" FALSE)

add_feature(USE_NATIVE_LANGUAGE_SUPPORT "Gettext not found and not on Windows" FALSE)
set(CPACK_PROJECT_CONFIG_FILE "${CMAKE_SOURCE_DIR}/cpack.cmake")
set(CPACK_PACKAGE_VENDOR "Navit team")
set(CPACK_PACKAGE_VERSION_MAJOR ${NAVIT_VERSION_MAJOR})
set(CPACK_PACKAGE_VERSION_MINOR ${NAVIT_VERSION_MINOR})
set(CPACK_PACKAGE_VERSION_PATCH "${NAVIT_VERSION_PATCH}")
set(CPACK_PACKAGE_DESCRIPTION_FILE "${CMAKE_SOURCE_DIR}/README.md")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_SOURCE_DIR}/GPL-2")
set(CPACK_NSIS_PACKAGE_NAME "Navit ${PACKAGE_VERSION}")
set(CPACK_PACKAGE_FILE_NAME ${PACKAGE})
set(CPACK_PACKAGE_EXECUTABLES "navit;Navit")
set(CPACK_NSIS_HELP_LINK "http://www.navit-project.org/?page=contact")
set(CPACK_NSIS_URL_INFO_ABOUT "http://www.navit-project.org")
if(WIN32)
    add_feature(USE_NSIS "makensis not found" FALSE)
    find_program(NSIS_EXECUTABLE NAMES makensis makensis.exe)
    if(NSIS_EXECUTABLE)
        set_with_reason(USE_NSIS "makensis found" TRUE)
    endif(NSIS_EXECUTABLE)

    set(CPACK_GENERATOR ZIP)
    if(USE_NSIS)
        list(APPEND CPACK_GENERATOR NSIS)
    endif(USE_NSIS)
    set(CPACK_PACKAGE_INSTALL_DIRECTORY Navit)
endif(WIN32)
include(CPack)

include(CheckIncludeFiles)
include(CheckLibraryExists)
include(CheckFunctionExists)
include(CheckSymbolExists)

if(ANDROID)
    set(ENV{PKG_CONFIG_DIR} "")
    set(ENV{PKG_CONFIG_LIBDIR} "${CMAKE_SYSROOT}/usr/lib/pkgconfig:${CMAKE_SYSROOT}/usr/share/pkgconfig")
    set(ENV{PKG_CONFIG_SYSROOT_DIR} ${CMAKE_SYSROOT})
endif(ANDROID)

# ######################################################################################################################
# pkg-config based detection  #
# ######################################################################################################################

find_package(PkgConfig)
if(PKG_CONFIG_FOUND)
    pkg_check_modules(GMODULE gmodule-2.0)
    if(GMODULE_FOUND)
        set(HAVE_GMODULE 1)
        include_directories(${GMODULE_INCLUDE_DIRS})
        list(APPEND NAVIT_LIBS ${GMODULE_LIBRARIES})
    endif(GMODULE_FOUND)

    pkg_check_modules(GLIB2 glib-2.0>=2.10)
    if(GLIB2_FOUND)
        set(HAVE_GLIB 1)
        include_directories(${GLIB2_INCLUDE_DIRS})
        list(APPEND NAVIT_LIBS ${GLIB2_LIBRARIES})
    endif(GLIB2_FOUND)

    pkg_check_modules(FONTCONFIG "fontconfig >= 2.2.0")

    pkg_check_modules(LIBLOCATION liblocation)
    # Accept even old versions of libgps, because N810 uses an old version (see #1179).
    pkg_check_modules(LIBGPS libgps)
    pkg_check_modules(LIBGPS19 libgps>=2.90)
    # libgpsd<V3.1 is buggy if LC_ALL is set.
    pkg_check_modules(LIBGPS_NEW libgps>=3.1)
    pkg_check_modules(LIBGARMIN libgarmin)
    pkg_check_modules(IMLIB2 imlib2)
    if(IMLIB2_FOUND)
        set(HAVE_IMLIB2 1)
    endif(IMLIB2_FOUND)
endif(PKG_CONFIG_FOUND)

# find_package(Iconv) find_package(Gmodule)
find_package(ZLIB)
find_package(LibLZMA)
find_package(Freetype)
# find_library(SDL2MAIN SDL2) find_library(SDL2IMAGE SDL2_image)
find_package(SDL)
# find_package(SDL_ttf)
find_package(SDL_image)

find_library(GLES2 GLESv2)
find_package(OpenGL)
find_package(GLUT)
find_package(GTK2 2.6 COMPONENTS gtk)
find_package(Gettext)
find_package(PNG)
find_package(Threads)

# Qt detection
if(NOT DISABLE_QT)
    find_package(Qt5Widgets)
    find_package(Qt5Quick)
    find_package(Qt5Positioning)
    if(Qt5Widgets_FOUND
       OR Qt5Quick_FOUND
       OR Qt5Sensors_FOUND)
        add_feature(USE_QWIDGET "Qt5 Qt5Widget not found" FALSE)
        add_feature(USE_QML "Qt5 Qt5Quick not found" FALSE)
        if(Qt5Widgets_FOUND OR Qt5Quick_FOUND)
            find_package(Qt5Svg REQUIRED)
            find_package(Qt5Multimedia)
            find_package(Qt5Gui)
        endif(Qt5Widgets_FOUND OR Qt5Quick_FOUND)
        if(Qt5Positioning_FOUND)
            find_package(Qt5Sensors REQUIRED)
        endif(Qt5Positioning_FOUND)
    else(
        Qt5Widgets_FOUND
        OR Qt5Quick_FOUND
        OR Qt5Sensors_FOUND)
        # Unfortunately, CMake seems to ignore the "OPTIONAL_COMPONENTS" flag, and actually requires all components to
        # be installed. Maybe this can be fixed later...
        find_package(
            Qt4 4.7
            COMPONENTS QtCore
            OPTIONAL_COMPONENTS QtGui QtXml QtDeclarative QtSvg)
    endif(
        Qt5Widgets_FOUND
        OR Qt5Quick_FOUND
        OR Qt5Sensors_FOUND)
endif(NOT DISABLE_QT)

# Simple checks
check_include_files(wordexp.h HAVE_WORDEXP)
check_include_files(endian.h HAVE_ENDIAN_H)
check_include_files(stdint.h HAVE_STDINT_H)
if(NOT WIN32)
    check_include_files(byteswap.h HAVE_BYTESWAP_H)
endif()
check_library_exists(gypsy gypsy_control_get_default "" GYPSY_FOUND)
check_include_files(libspeechd.h HAVE_LIBSPEECHD)
# CHECK_INCLUDE_FILES(sys/socket.h HAVE_SOCKET)
check_include_files(sys/shm.h HAVE_SHMEM)
check_function_exists(snprintf HAVE_SNPRINTF)
if(NOT HAVE_SNPRINTF)
    check_function_exists(_snprintf HAVE_DECL__SNPRINTF)
    if(HAVE_DECL__SNPRINTF)
        set(HAVE_SNPRINTF 1)
    endif(HAVE_DECL__SNPRINTF)
endif(NOT HAVE_SNPRINTF)
check_include_files(locale.h HAVE_LC_MESSAGES)
check_include_files(libintl.h HAVE_LIBINTL)
check_include_files(sys/time.h HAVE_SYS_TIME_H)
check_include_files(getopt.h HAVE_GETOPT_H)
check_include_files(string.h HAVE_STRING_H)
check_function_exists(gettimeofday HAVE_GETTIMEOFDAY)
check_symbol_exists(system stdlib.h HAVE_SYSTEM)
check_symbol_exists(CreateProcess windows.h HAVE_CREATEPROCESS)
check_symbol_exists(stpcpy string.h HAVE_STPCPY)
check_function_exists(sbrk HAVE_SBRK)
check_function_exists(getdelim HAVE_GETDELIM)
check_function_exists(fsync HAVE_FSYNC)

# Configure build Required libraries, supplied with navit
if(HAVE_LIBINTL)
    check_library_exists(intl libintl_fprintf "" NEEDS_LIBINTL)
    if(NEEDS_LIBINTL)
        list(APPEND NAVIT_LIBS intl)
        set(INTL_LIBS intl)
    endif(NEEDS_LIBINTL)
endif(HAVE_LIBINTL)

if(CMAKE_USE_PTHREADS_INIT)
    if(NOT ANDROID)
        list(APPEND NAVIT_LIBS pthread)
    endif(NOT ANDROID)
endif(CMAKE_USE_PTHREADS_INIT)

if(ZLIB_FOUND)
    set(HAVE_ZLIB 1)
    include_directories(${ZLIB_INCLUDE_DIRS})
    list(APPEND NAVIT_LIBS ${ZLIB_LIBRARIES})
endif(ZLIB_FOUND)
if(LIBLZMA_FOUND)
    set(HAVE_LZMA 1)
    include_directories(${LIBLZMA_INCLUDE_DIRS})
    list(APPEND NAVIT_LIBS ${LIBLZMA_LIBRARIES})
endif(LIBLZMA_FOUND)
if(PNG_FOUND)
    set(HAVE_PNG 1)
    include_directories(${PNG_INCLUDE_DIR})
    list(APPEND NAVIT_LIBS ${PNG_LIBRARIES})
endif(PNG_FOUND)

if(FREETYPE_FOUND)
    pkg_check_modules(FRIBIDI fribidi)
    pkg_check_modules(FRIBIDI2 fribidi>=0.19.0)
    include_directories(${FREETYPE_INCLUDE_DIRS})
    set_with_reason(font/freetype "freetype found" TRUE
                    "${FREETYPE_LIBRARY};${FONTCONFIG_LDFLAGS};${FRIBIDI_LIBRARIES}")
endif(FREETYPE_FOUND)

if(FONTCONFIG_FOUND)
    set(HAVE_FONTCONFIG 1)
endif(FONTCONFIG_FOUND)

if(QT_FOUND)
    if(QT_QTCORE_FOUND
       AND QT_QTGUI_FOUND
       AND FREETYPE_FOUND)
        include(${QT_USE_FILE})

        if(QT_QTSVG_FOUND)
            set(HAVE_QT_SVG 1)
        else(QT_QTSVG_FOUND)
            message(WARNING "QT compiled without SVG support")
        endif(QT_QTSVG_FOUND)
    endif()
endif(QT_FOUND)
if(Qt5Widgets_FOUND OR Qt5Quick_FOUND)
    set(Qt5_ADDITIONAL_LIBRARIES "")
    if(Qt5Widgets_FOUND)
        set_with_reason(USE_QWIDGET "Qt5Widgets found" TRUE)
        if(USE_QWIDGET)
            set(Qt5_ADDITIONAL_LIBRARIES ${Qt5_ADDITIONAL_LIBRARIES} ${Qt5Widgets_LIBRARIES})
        endif()
    endif()
    if(Qt5Quick_FOUND)
        set_with_reason(USE_QML "Qt5Quick found" TRUE)
        if(USE_QML)
            set(Qt5_ADDITIONAL_LIBRARIES ${Qt5_ADDITIONAL_LIBRARIES} ${Qt5Quick_LIBRARIES})
        endif()
    endif()
    set_with_reason(graphics/qt5 "Qt5 found" TRUE ${Qt5_ADDITIONAL_LIBRARIES} ${Qt5Svg_LIBRARIES} ${Qt5Gui_LIBRARIES})
    if(Qt5Multimedia_FOUND)
        if(espeak_FOUND)
            set_with_reason(speech/qt5_espeak "Qt5Multimedia and libespeak found" TRUE ${Qt5Multimedia_LIBRARIES}
                            ${espeak_LIBRARIES})
        endif()
    endif()
endif()
if(Qt5Positioning_FOUND)
    set_with_reason(vehicle/qt5 "Qt5 Positioning found" TRUE ${Qt5Positioning_LIBRARIES} ${Qt5Sensors_LIBRARIES})
endif()

check_library_exists(freeimage FreeImage_Load "" HAVE_FREEIMAGE)

if(LIBGPS_FOUND)
    if(LIBGPS_NEW_FOUND)
        set(VEHICLE_GPSD_REASON "gpsd lib found")
    else(LIBGPS_NEW_FOUND)
        set(VEHICLE_GPSD_REASON "WARNING: old gpsd lib found, buggy if LC_ALL is set")
    endif(LIBGPS_NEW_FOUND)
    set_with_reason(vehicle/gpsd ${VEHICLE_GPSD_REASON} TRUE ${LIBGPS_LDFLAGS})
endif(LIBGPS_FOUND)

if(PYTHONLIBS_FOUND)
    set_with_reason(binding/python "python libraries [${PYTHONLIBS_VERSION_STRING}] found" TRUE ${PYTHON_LIBRARIES})
endif()

if(HAVE_LIBSPEECHD)
    set_with_reason(speech/speech_dispatcher "speech_dispatcher lib found" TRUE speechd)
endif(HAVE_LIBSPEECHD)

if(HAVE_SYSTEM)
    set_with_reason(speech/cmdline "system() call is available" TRUE)
endif(HAVE_SYSTEM)

if(HAVE_CREATEPROCESS)
    set_with_reason(speech/cmdline "CreateProcess() call is available" TRUE)
endif(HAVE_CREATEPROCESS)

if(LIBOSSO_FOUND)
    set_with_reason(autoload/osso "Maemo osso library found" TRUE ${LIBOSSO_LIBRARIES})
endif(LIBOSSO_FOUND)

if(GETTEXT_FOUND)
    set_with_reason(USE_NATIVE_LANGUAGE_SUPPORT "Gettext found" TRUE)
endif(GETTEXT_FOUND)

# Independent modules

add_module(vehicle/demo "Default" TRUE)
add_module(vehicle/file "Default" TRUE)
add_module(vehicle/null "Default" FALSE)
add_module(map/binfile "Default" TRUE)

# Modules without test yet
add_module(plugin/pedestrian "Default" FALSE)
add_module(speech/espeak "Default" FALSE)
add_module(traffic/dummy "Default" TRUE)
add_module(traffic/null "Default" TRUE)

# other features
add_feature(USE_PLUGINS "default" TRUE)
add_feature(USE_ROUTING "default" TRUE)
add_feature(USE_SVG "default" TRUE)
add_feature(SVG2PNG "default" TRUE)
add_feature(SAMPLE_MAP "default" TRUE)
add_feature(NETWORK_INFO "default" FALSE)
add_feature(GUI_INTERNAL_VISUAL_DBG "default" FALSE)
add_feature(USE_OPENGL "default" FALSE)

if(NOT svg2png_scaling)
    set(svg2png_scaling 0 16 32 48 64 96)
endif()
if(NOT svg2png_scaling_flag)
    set(svg2png_scaling_flag 32)
endif()
if(NOT svg2png_scaling_nav)
    set(svg2png_scaling_nav 64)
endif()
if(NOT svg2png_scaling_textures)
    set(svg2png_scaling_textures 0)
endif()

add_feature(BUILD_MAPTOOL "default" FALSE)
add_feature(XSL_PROCESSING "default" TRUE)

set(SUPPORTED_XSLT_PROCESSORS "saxonb-xslt;saxon;saxon8;saxon-xslt;xsltproc;transform.exe")
find_program(XSLT_PROCESSOR NAMES ${SUPPORTED_XSLT_PROCESSORS})
if(XSLT_PROCESSOR)
    message(STATUS "Found XSLT processor: ${XSLT_PROCESSOR}")
    execute_process(
        COMMAND ${XSLT_PROCESSOR} -snone ${CMAKE_CURRENT_SOURCE_DIR}/cmake/test.xml
                ${CMAKE_CURRENT_SOURCE_DIR}/cmake/test.xslt
        RESULT_VARIABLE SAXON_ERROR
        OUTPUT_QUIET ERROR_QUIET)
    if(NOT SAXON_ERROR)
        set(XSLT_PROCESSOR_OPTIONS -snone)
    endif()
    # additional parameter is passed to the stylesheet processor as transformation parameter
    macro(compose_xslt_transform_command CMDVAR XSLT_FILE SRC_XML DEST_XML)
        if(${XSLT_PROCESSOR} MATCHES "xsltproc")
            set(${CMDVAR} COMMAND ${XSLT_PROCESSOR} ${XSLT_PROCESSOR_OPTIONS} ${XSLT_FILE} ${SRC_XML} >${DEST_XML})
        else()
            set(${CMDVAR}
                COMMAND
                ${XSLT_PROCESSOR}
                ${XSLT_PROCESSOR_OPTIONS}
                ${SRC_XML}
                ${XSLT_FILE}
                ${ARGN}
                >${DEST_XML})
        endif()
    endmacro()
else()
    cfg_feature(XSL_PROCESSING "Saxon missing" FALSE)
endif(XSLT_PROCESSOR)

if(NOT XSL_PROCESSING)
    message(WARNING "No XSLT processor available. You have to configure "
                    "navit.xml yourself, or install an XSLT processor (supported: " "${SUPPORTED_XSLT_PROCESSORS}).")
endif()

# Platform specific settings
if(NOT CACHE_SIZE)
    set(CACHE_SIZE 1048576)
endif(NOT CACHE_SIZE)

if(WIN32 OR WINCE)
    set(CMAKE_EXECUTABLE_SUFFIX ".exe") # remove it when wince'll use cmake 3
    add_module(graphics/win32 "Windows detected" TRUE)
    add_plugin(support/win32 "Windows detected" TRUE)

    set(CMAKE_RC_COMPILE_OBJECT
        "<CMAKE_RC_COMPILER> -O coff -I ${CMAKE_CURRENT_SOURCE_DIR}/navit/gui/win32/resources <DEFINES> -i <SOURCE> -o <OBJECT>"
    )
    set_with_reason(binding/win32 "Windows detected" TRUE)

    # vehicle_file is broken for windows. use vehicle_wince instead whicle_wince isn't buildable on non-CE windows
    # ssytems

    # GLib gmodule works natively on Windows via LoadLibrary; keep plugins enabled when found
    if(NOT GMODULE_FOUND)
        set_with_reason(USE_PLUGINS "win32: gmodule-2.0 not found" FALSE)
    endif()

    set(HAVE_API_WIN32_BASE 1)
    set(EZXML_NOMMAP 1)

    # Image stuff
    if(NOT graphics/qt_qpainter)
        set_with_reason(USE_SVG "win32: SVGs currently not supported" FALSE)
    else(NOT graphics/qt_qpainter)
        message(STATUS "win32: SVGs may not be supported by every available graphics")
    endif(NOT graphics/qt_qpainter)

    set(BIN_DIR bin)
    set(SHARE_DIR ./)
    set(LOCALE_DIR locale)
    set(IMAGE_DIR icons)
    set(TEXTURE_DIR textures)

    if(HAVE_GTK2 AND NOT MSVC)
        # GTK requires special compile flags
        add_definitions("-mms-bitfields")
    endif(HAVE_GTK2 AND NOT MSVC)
    if(MSVC AND support/espeak)
        add_definitions(-DPLATFORM_WINDOWS)
    endif(MSVC AND support/espeak)
    check_library_exists(ws2_32 WSAStartup "" HAVE_WINSOCK)
    if(HAVE_WINSOCK)
        list(APPEND NAVIT_LIBS ws2_32)
    else()
        check_library_exists(ws2 WSAStartup "" HAVE_WINSOCK_2)
        if(HAVE_WINSOCK_2)
            set(HAVE_WINSOCK 1)
            list(APPEND NAVIT_LIBS ws2)
        endif()
    endif(HAVE_WINSOCK)

    if(MSVC)
        set(HAVE_PRAGMA_PACK 1)
        add_plugin(support/xgetopt "Windows detected" TRUE)
    endif(MSVC)
    set_with_reason(USE_NATIVE_LANGUAGE_SUPPORT "Windows detected" TRUE)
    if(MSVC)
        enable_language(RC)
    endif()

    set(XSLTS
        "windows;${XSLTS}"
        CACHE STRING "define a semicolon seperated list of XSLTs to process")
endif()
if(WIN32 AND NOT WINCE)
    set(HAVE_API_WIN32 1)
    set(HAVE_STDINT_H 1)
    list(APPEND NAVIT_LIBS winmm)
    set_with_reason(speech/cmdline "using native tts system of windows instead of espeak" TRUE)
    set(HAVE_PRAGMA_PACK 1)
endif()

if(CMAKE_SIZEOF_VOID_P LESS 8)
    set_with_reason(BUILD_MAPTOOL "maptool works only on 64 bit architectures" FALSE)
endif()

if(BUILD_MAPTOOL)
    find_package(Protobuf-c)
    if(NOT PROTOBUF_C_FOUND)
        set_with_reason(BUILD_MAPTOOL "PROTOBUF-C not found" FALSE)
    endif()
endif()

set(LOCALEDIR "${LOCALE_DIR}")

find_program(BZCAT NAMES bzcat)
if(SAMPLE_MAP)
    if(CMAKE_CROSSCOMPILING)
        cfg_feature(SAMPLE_MAP "downloading binary map because of cross compiling" TRUE)
        set(DOWNLOAD_SAMPLE_MAP TRUE)
    elseif(NOT BZCAT)
        cfg_feature(SAMPLE_MAP "downloading binary map because of missing bzcat" TRUE)
        set(DOWNLOAD_SAMPLE_MAP TRUE)
    elseif(NOT BUILD_MAPTOOL)
        cfg_feature(SAMPLE_MAP "downloading binary map because maptool compilation is disabled" TRUE)
        set(DOWNLOAD_SAMPLE_MAP TRUE)
    endif(CMAKE_CROSSCOMPILING)
endif(SAMPLE_MAP)

check_symbol_exists(getifaddrs "sys/types.h;ifaddrs.h" HAS_IFADDRS)
if(HAS_IFADDRS)
    cfg_feature(NETWORK_INFO "ifaddrs.h found" TRUE)
endif(HAS_IFADDRS)

if(FREETYPE_FOUND AND NOT FONTCONFIG_FOUND)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/navit/fonts")
endif()

# Image conversion
find_program(IMAGE_CONVERTER NAMES convert)
execute_process(COMMAND ${IMAGE_CONVERTER} -list format OUTPUT_VARIABLE CONVERT_FORMATS)
if(CONVERT_FORMATS MATCHES ".*XPM[ *][ ]*XPM[ ]*r[w-].*")
    set(IMAGE_CONVERTER_XPM ${IMAGE_CONVERTER})
endif()

set(CMAKE_APPBUNDLE_PATH "")
if(SVG2PNG)
    if(NOT IMAGE_CONVERTER_SVGZ)
        set(SVG_CONVERTER_PROGS rsvg-convert ksvgtopng ksvgtopng4 inkscape)
        set(CMAKE_FIND_APPBUNDLE "NEVER")
        find_program(
            IMAGE_CONVERTER_SVGZ
            NAMES ${SVG_CONVERTER_PROGS}
            PATHS /Applications/Inkscape.app/Contents/Resources/bin)
        if(NOT IMAGE_CONVERTER_SVGZ)
            if(CONVERT_FORMATS MATCHES ".*[ ]*SVG[ ]*r[w-].*")
                set(IMAGE_CONVERTER_SVGZ ${IMAGE_CONVERTER})
            endif()
        endif()
    endif(NOT IMAGE_CONVERTER_SVGZ)
    if(NOT IMAGE_CONVERTER_SVG)
        set(IMAGE_CONVERTER_SVG ${IMAGE_CONVERTER_SVGZ})
    endif(NOT IMAGE_CONVERTER_SVG)

    message(STATUS "SVG2PNG-Converter: ${IMAGE_CONVERTER_SVGZ}")
    if(NOT IMAGE_CONVERTER_SVGZ)
        message(
            WARNING
                "No SVG2PNG converter found. Please install one of the following tools: ${SVG_CONVERTER_PROGS}, or imagemagick with svg support"
        )
        set_with_reason(SVG2PNG "no converter found" FALSE)
    endif(NOT IMAGE_CONVERTER_SVGZ)
endif(SVG2PNG)

if(XPM2PNG)
    message(STATUS "XPM2PNG-Converter: ${IMAGE_CONVERTER_XPM}")
    if(NOT IMAGE_CONVERTER_XPM)
        message(WARNING "No XPM2PNG converter found. Please install imagemagick with xpm support")
        set_with_reason(XPM2PNG "no converter found" FALSE)
    endif(NOT IMAGE_CONVERTER_XPM)
endif(XPM2PNG)

set(XSLTS
    ${XSLTS}
    CACHE STRING "define a semicolon seperated list of XSLTs to process")

# Plugins
if(USE_PLUGINS)
    set(MODULE_BUILD_TYPE "MODULE")
    if(NOT WIN32)
        add_definitions("-fPIC")
        list(APPEND NAVIT_LIBS dl)
    endif()
else()
    set(MODULE_BUILD_TYPE "STATIC")
endif(USE_PLUGINS)
message(STATUS "Use plugins: ${MODULE_BUILD_TYPE}")

check_include_files(malloc.h HAVE_MALLOC_H)
check_include_files("sys/param.h;sys/mount.h" HAVE_SYS_MOUNT_H)
check_include_files(unistd.h HAVE_UNISTD_H)
check_function_exists(getcwd HAVE_GETCWD)
check_function_exists(memalign HAVE_MEMALIGN)
check_function_exists(valloc HAVE_VALLOC)
check_function_exists(posix_memalign HAVE_POSIX_MEMALIGN)
check_function_exists(popen HAVE_POPEN)
check_function_exists(_atoi64 HAVE__ATOI64)

configure_file("${CMAKE_CURRENT_SOURCE_DIR}/config.h.in" "${CMAKE_CURRENT_BINARY_DIR}/config.h")

# Compile with -Wall -Wextra. We need all the help we can get from the compiler :-). Disabled warnings:
# -Wno-missing-field-initializers: Used a lot, does not seem problematic. -Wno-unused-parameter: Unfortunately occurs
# frequently because of functions implementing the interface of a plugin. -Wno-sign-compare: We currently just use int
# almost everywhere. Unclear if it's really worth correcting.
add_compiler_flag_if_available("-Wall")
# add_compiler_flag_if_available("-Wno-unused-parameter") add_compiler_flag_if_available("-Wno-sign-compare")
# add_compiler_flag_if_available("-Wno-missing-field-initializers") add_compiler_flag_if_available("-Wundef")
# add_compiler_flag_if_available("-Wcast-align") add_compiler_flag_if_available("-Wpointer-arith")
# add_compiler_flag_if_available("-Wextra") add_compiler_flag_if_available("-Wdate-time")
# add_compiler_flag_if_available("-Wmissing-prototypes") add_compiler_flag_if_available("-Wstrict-prototypes")
# add_compiler_flag_if_available("-Wformat-security") add_compiler_flag_if_available("-Werror=format-security")
# add_compiler_flag_if_available("-fstack-protector-strong") add_compiler_flag_if_available("-D_FORTIFY_SOURCE=2")

if(EXTRA_DEFINES)
    add_definitions("${EXTRA_DEFINES}")
endif(EXTRA_DEFINES)

if(NOT NAVIT_DEPENDENCY_ERROR)
    message("\nSummary:\n")

    set(SUMMARY_COMPONENTS ${ALL_PLUGINS} ${ALL_MODULE_PLUGINS} ${ALL_MODULES})
    list(SORT SUMMARY_COMPONENTS)

    set(LAST_TYPE NONE)
    foreach(SUMMARY_COMP ${SUMMARY_COMPONENTS})
        # split path to type and name
        string(REPLACE "/" ";" SUMMARY_COMP_LIST ${SUMMARY_COMP})
        list(GET SUMMARY_COMP_LIST 0 SUMMARY_COMP_TYPE)
        list(LENGTH SUMMARY_COMP_LIST SUMMARY_COMP_LIST_LENGTH)
        if(SUMMARY_COMP_LIST_LENGTH GREATER 1)
            list(GET SUMMARY_COMP_LIST 1 SUMMARY_COMP_NAME)
        else()
            set(SUMMARY_COMP_NAME ${SUMMARY_COMP})
        endif()
        if(NOT ${LAST_TYPE} STREQUAL ${SUMMARY_COMP_TYPE})
            message("\n--->>> ${SUMMARY_COMP_TYPE}")
            set(LAST_TYPE ${SUMMARY_COMP_TYPE})
        endif()
        if(${SUMMARY_COMP})
            message("Enabled   ${SUMMARY_COMP_NAME} ( ${${SUMMARY_COMP}_REASON} )")
        else()
            message("Disabled  ${SUMMARY_COMP_NAME} ( ${${SUMMARY_COMP}_REASON} )")
        endif()
    endforeach()

    list(SORT ALL_FEATURES)
    message("\n--->>> Features")
    foreach(FEATURE ${ALL_FEATURES})
        if(${FEATURE})
            message("Enabled   ${FEATURE} ( ${${FEATURE}_REASON} )")
        else()
            message("Disabled  ${FEATURE} ( ${${FEATURE}_REASON} )")
        endif()
    endforeach()

    if(XSL_PROCESSING)
        if(XSLTS)
            message("\nProcessing XSLT files: ${XSLTS}")
        else()
            message("\nProcessing XSLT files: NONE")
        endif(XSLTS)
        message("See navit/xslt for available XSLT files, and put them into "
                "cache variable 'XSLTS' (without extension .xslt).")
    endif(XSL_PROCESSING)

    message(
        "\nTo configure your build use 'cmake -L' to find changeable variables and run cmake again with 'cmake -D <var-name>=<your value> ...'."
    )
endif(NOT NAVIT_DEPENDENCY_ERROR)

enable_testing()
add_subdirectory(navit)
add_subdirectory(tests)
# add_subdirectory (man)

# if (USE_NATIVE_LANGUAGE_SUPPORT) add_subdirectory (po) endif(USE_NATIVE_LANGUAGE_SUPPORT)
