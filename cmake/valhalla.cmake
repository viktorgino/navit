# Valhalla, the library that calculates routes on the routing data of map packages. See navit/routing/valhalla/README.md
#
# It is built from its sources together with protobuf, as two programs of their own: they need other compiler flags than
# Navit, and nothing of them is built again when Navit changes. The result is the target navit_valhalla. Only
# navit/routing/valhalla uses it.

include(ExternalProject)
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()

# The package of the sources on PyPI has the submodules, the archive of the release on GitHub doesn't. Everything else
# is the same in both of them.
set(VALHALLA_VERSION 3.9.3)
set(VALHALLA_URL
    "https://files.pythonhosted.org/packages/17/5d/c0eaeb904c78f639f2d33252287d9664647807683a5953d0a2518bd5c421/pyvalhalla-3.9.3.tar.gz"
)
set(VALHALLA_SHA256 24a593d1b427e33c60e9a41d80ab8d480302086a93b6626f9bf5997f99f8b4ab)

# Never a newer one than 21: they need Abseil, which is under the Apache License 2.0. That can't be combined with GPL
# version 2 only.
set(PROTOBUF_VERSION 3.21.12)
set(PROTOBUF_URL
    "https://github.com/protocolbuffers/protobuf/releases/download/v21.12/protobuf-cpp-${PROTOBUF_VERSION}.tar.gz")
set(PROTOBUF_SHA256 4eab9b524aa5913c6fffb20b2a8abf5ef7f95a80bc0701f3a6dbb4c607f73460)

set(NAVIT_VALHALLA_DIR
    "${CMAKE_BINARY_DIR}/valhalla"
    CACHE PATH "Where Valhalla is downloaded, built and kept. Several builds of Navit can use the same folder")
set(NAVIT_VALHALLA_SOURCE_DIR
    ""
    CACHE PATH "Folder with the sources of Valhalla ${VALHALLA_VERSION}, they are downloaded if it is empty")
set(NAVIT_PROTOBUF_SOURCE_DIR
    ""
    CACHE PATH "Folder with the sources of protobuf 21.12, they are downloaded if it is empty")
option(NAVIT_USE_SYSTEM_PROTOBUF "Use protobuf 21 of the system for Valhalla instead of building it" OFF)

if(CMAKE_CONFIGURATION_TYPES)
    message(FATAL_ERROR "NAVIT_ENABLE_VALHALLA needs a generator for one configuration, use \"-G Ninja\"")
endif()

find_package(Boost 1.71 QUIET CONFIG)
if(NOT TARGET Boost::headers)
    find_package(Boost 1.71 QUIET MODULE)
endif()
if(NOT TARGET Boost::headers)
    message(
        FATAL_ERROR "NAVIT_ENABLE_VALHALLA needs the headers of Boost 1.71 or newer. Install libboost-dev (Debian), "
                    "mingw-w64-ucrt-x86_64-boost (MSYS2) or the packages of ci.yml (vcpkg), or set BOOST_ROOT.")
endif()

# Get the number of the version from the headers of protobuf, like 3021012
function(read_protobuf_number INCLUDE_DIR OUTPUT)
    set(HEADER "${INCLUDE_DIR}/google/protobuf/stubs/common.h")
    if(NOT EXISTS "${HEADER}")
        message(FATAL_ERROR "There is no protobuf in ${INCLUDE_DIR}")
    endif()
    file(STRINGS "${HEADER}" NUMBER REGEX "^#define GOOGLE_PROTOBUF_VERSION [0-9]+")
    string(REGEX REPLACE "[^0-9]" "" NUMBER "${NUMBER}")
    set(${OUTPUT}
        "${NUMBER}"
        PARENT_SCOPE)
endfunction()

# protobuf has to be the same version when the code is generated, compiled and linked
if(NAVIT_USE_SYSTEM_PROTOBUF)
    find_package(Protobuf QUIET MODULE)
    if(NOT Protobuf_INCLUDE_DIR
       OR NOT Protobuf_LITE_LIBRARY
       OR NOT Protobuf_PROTOC_EXECUTABLE)
        message(FATAL_ERROR "NAVIT_USE_SYSTEM_PROTOBUF: protobuf-lite, its headers or protoc weren't found")
    endif()
    # Not Protobuf_VERSION, which newer versions of CMake write in another way
    read_protobuf_number("${Protobuf_INCLUDE_DIR}" NUMBER)
    execute_process(COMMAND "${Protobuf_PROTOC_EXECUTABLE}" --version OUTPUT_VARIABLE COMPILER_VERSION)
    if(NOT NUMBER MATCHES "^3021[0-9][0-9][0-9]$" OR NOT COMPILER_VERSION MATCHES " 3\\.21\\.")
        string(STRIP "${COMPILER_VERSION}" COMPILER_VERSION)
        message(
            FATAL_ERROR
                "NAVIT_USE_SYSTEM_PROTOBUF needs protobuf 21 (3.21), but the headers have the number ${NUMBER} and protoc "
                "is ${COMPILER_VERSION}. Version 22 and newer need Abseil, which is under the Apache License 2.0. That "
                "can't be combined with Navit, which is GPL version 2 only. Switch NAVIT_USE_SYSTEM_PROTOBUF off to "
                "build the right version.")
    endif()
elseif(CMAKE_CROSSCOMPILING AND NOT Protobuf_PROTOC_EXECUTABLE)
    message(FATAL_ERROR "Set Protobuf_PROTOC_EXECUTABLE to protoc 3.21.12 for the computer that builds Navit")
endif()
if(NAVIT_PROTOBUF_SOURCE_DIR AND NOT NAVIT_USE_SYSTEM_PROTOBUF)
    read_protobuf_number("${NAVIT_PROTOBUF_SOURCE_DIR}/src" NUMBER)
    if(NOT NUMBER STREQUAL "3021012")
        message(
            FATAL_ERROR "${NAVIT_PROTOBUF_SOURCE_DIR} has protobuf with the number ${NUMBER}, but 3021012 (21.12) is "
                        "needed. Version 22 and newer can't be used because of their licence.")
    endif()
endif()

# An optimized library also for debug builds of Navit, it is very slow otherwise. MSVC can't link both kinds together.
set(LIBRARY_BUILD_TYPE Release)
if(MSVC AND CMAKE_BUILD_TYPE STREQUAL "Debug")
    set(LIBRARY_BUILD_TYPE Debug)
endif()
set(LIBRARY_FLAGS "${CMAKE_CXX_FLAGS}")
if(NOT MSVC)
    # The same results on all processors, see CMakeLists.txt
    string(APPEND LIBRARY_FLAGS " -ffp-contract=off")
endif()
if(MINGW)
    # Valhalla renames files with a function of Windows 10 1709. The headers of MinGW only show it if this is asked for.
    string(APPEND LIBRARY_FLAGS " -D_WIN32_WINNT=0x0A00 -DNTDDI_VERSION=0x0A000007")
endif()

# How to find the compiler and the libraries, the same as for Navit. Without CMAKE_C_COMPILER: CMake looks for the one
# beside the compiler for C++, and only a part of the builds of Navit has C. As a part of the KEY below it would make a
# second library, or even in the same build when CMake runs again.
set(LIBRARY_ARGUMENTS
    "-DCMAKE_BUILD_TYPE:STRING=${LIBRARY_BUILD_TYPE}" "-DCMAKE_CXX_FLAGS:STRING=${LIBRARY_FLAGS}"
    "-DCMAKE_POSITION_INDEPENDENT_CODE:BOOL=ON" "-DBUILD_SHARED_LIBS:BOOL=OFF" "-DCMAKE_INSTALL_LIBDIR:STRING=lib"
    "-DCMAKE_INSTALL_INCLUDEDIR:STRING=include")
foreach(
    VARIABLE
    ANDROID_ABI
    ANDROID_PLATFORM
    BOOST_ROOT
    Boost_DIR
    Boost_INCLUDE_DIR
    CMAKE_CXX_COMPILER
    CMAKE_CXX_COMPILER_LAUNCHER
    CMAKE_FIND_ROOT_PATH
    CMAKE_MAKE_PROGRAM
    CMAKE_MSVC_RUNTIME_LIBRARY
    CMAKE_OSX_ARCHITECTURES
    CMAKE_OSX_DEPLOYMENT_TARGET
    CMAKE_OSX_SYSROOT
    CMAKE_PREFIX_PATH
    CMAKE_SYSROOT
    CMAKE_TOOLCHAIN_FILE
    VCPKG_TARGET_TRIPLET
    ZLIB_INCLUDE_DIR
    ZLIB_LIBRARY
    ZLIB_ROOT)
    if(DEFINED ${VARIABLE} AND NOT "${${VARIABLE}}" STREQUAL "")
        list(APPEND LIBRARY_ARGUMENTS "-D${VARIABLE}:STRING=${${VARIABLE}}")
    endif()
endforeach()
if(CMAKE_CROSSCOMPILING AND NOT CMAKE_TOOLCHAIN_FILE)
    list(APPEND LIBRARY_ARGUMENTS "-DCMAKE_SYSTEM_NAME:STRING=${CMAKE_SYSTEM_NAME}"
         "-DCMAKE_SYSTEM_PROCESSOR:STRING=${CMAKE_SYSTEM_PROCESSOR}")
endif()

set(PROTOBUF_OPTIONS "-Dprotobuf_BUILD_TESTS:BOOL=OFF" "-Dprotobuf_WITH_ZLIB:BOOL=OFF"
                     "-Dprotobuf_MSVC_STATIC_RUNTIME:BOOL=OFF" "-Dprotobuf_DEBUG_POSTFIX:STRING=")
if(CMAKE_CROSSCOMPILING)
    list(APPEND PROTOBUF_OPTIONS "-Dprotobuf_BUILD_PROTOC_BINARIES:BOOL=OFF")
endif()
# Only what calculates routes: no server, no downloads, no tools for making tiles
set(VALHALLA_OPTIONS
    "-DENABLE_TOOLS:BOOL=OFF"
    "-DENABLE_DATA_TOOLS:BOOL=OFF"
    "-DENABLE_SERVICES:BOOL=OFF"
    "-DENABLE_HTTP:BOOL=OFF"
    "-DENABLE_PYTHON_BINDINGS:BOOL=OFF"
    "-DENABLE_TESTS:BOOL=OFF"
    "-DENABLE_GEOTIFF:BOOL=OFF"
    "-DENABLE_LZ4:BOOL=OFF"
    "-DENABLE_CCACHE:BOOL=OFF"
    # Other compilers have other warnings
    "-DENABLE_SINGLE_FILES_WERROR:BOOL=OFF"
    "-DENABLE_THREAD_SAFE_TILE_REF_COUNT:BOOL=ON"
    "-DLOGGING_LEVEL:STRING=NONE")

# Everything that changes the result gets into the name of its folder. So it is never mixed with an older one, and a
# finished one is used by all builds that fit to it.
set(KEY "${VALHALLA_SHA256}${PROTOBUF_SHA256}${NAVIT_VALHALLA_SOURCE_DIR}${NAVIT_PROTOBUF_SOURCE_DIR}")
string(APPEND KEY "${CMAKE_CXX_COMPILER_ID}${CMAKE_CXX_COMPILER_VERSION}${CMAKE_SYSTEM_NAME}${CMAKE_SYSTEM_PROCESSOR}")
string(
    APPEND KEY
    "${Boost_VERSION}${NAVIT_USE_SYSTEM_PROTOBUF}${NUMBER}${LIBRARY_ARGUMENTS}${PROTOBUF_OPTIONS}${VALHALLA_OPTIONS}")
file(GLOB FILES CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/valhalla/*")
foreach(FILE ${FILES})
    # Without the line ends, Git changes them on Windows
    file(STRINGS "${FILE}" TEXT)
    string(APPEND KEY "${TEXT}")
endforeach()
string(SHA256 KEY "${KEY}")
string(SUBSTRING "${KEY}" 0 12 KEY)
set(WORK "${NAVIT_VALHALLA_DIR}/${VALHALLA_VERSION}-${KEY}")
set(PREFIX "${WORK}/install")
set(VALHALLA_LIBRARY "${PREFIX}/lib/${CMAKE_STATIC_LIBRARY_PREFIX}valhalla${CMAKE_STATIC_LIBRARY_SUFFIX}")
if(NAVIT_USE_SYSTEM_PROTOBUF)
    set(PROTOBUF_LIBRARY "${Protobuf_LITE_LIBRARY}")
    set(PROTOBUF_INCLUDE_DIR "${Protobuf_INCLUDE_DIR}")
else()
    # MSVC has the "lib" of other systems in the name
    set(PROTOBUF_LIBRARY "${PREFIX}/lib/libprotobuf-lite${CMAKE_STATIC_LIBRARY_SUFFIX}")
    set(PROTOBUF_INCLUDE_DIR "${PREFIX}/include")
endif()

add_library(navit_valhalla INTERFACE)
set(RESULT "${WORK}/finished" "${VALHALLA_LIBRARY}")
if(NOT NAVIT_USE_SYSTEM_PROTOBUF)
    list(APPEND RESULT "${PROTOBUF_LIBRARY}")
endif()
set(FINISHED TRUE)
foreach(FILE ${RESULT})
    if(NOT EXISTS "${FILE}")
        set(FINISHED FALSE)
    endif()
endforeach()
if(FINISHED)
    message(STATUS "Valhalla ${VALHALLA_VERSION}: ${PREFIX}")
    # The rules for building it aren't there now. If somebody deletes it, CMake has to run again to make them.
    set_property(
        DIRECTORY
        APPEND
        PROPERTY CMAKE_CONFIGURE_DEPENDS ${RESULT})
else()
    message(STATUS "Valhalla ${VALHALLA_VERSION}: will be built in ${WORK}, this takes some minutes")
    if(EXISTS "${WORK}/finished")
        # The library was deleted, but the steps that built it are still marked as done
        file(REMOVE_RECURSE "${WORK}/finished" "${WORK}/stamp")
    endif()
    # The target "clean" deletes what the rules below make, also for the other builds that share the folder. So this
    # file is changed when the library is finished: CMake runs again before anything else is done, and leaves the rules
    # out.
    set(FINISHED_HERE "${CMAKE_BINARY_DIR}/CMakeFiles/valhalla_finished.txt")
    file(WRITE "${FINISHED_HERE}" "")
    set_property(
        DIRECTORY
        APPEND
        PROPERTY CMAKE_CONFIGURE_DEPENDS "${FINISHED_HERE}")
    set(COMMON_ARGUMENTS
        PREFIX
        "${WORK}"
        STAMP_DIR
        "${WORK}/stamp"
        TMP_DIR
        "${WORK}/tmp"
        DOWNLOAD_DIR
        "${NAVIT_VALHALLA_DIR}/downloads"
        INSTALL_DIR
        "${PREFIX}")
    # With all processors, or as many as CMAKE_BUILD_PARALLEL_LEVEL says
    set(BUILD_ARGUMENTS BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> USES_TERMINAL_BUILD TRUE)

    if(NAVIT_USE_SYSTEM_PROTOBUF)
        set(PROTOBUF_ARGUMENTS
            "-DProtobuf_INCLUDE_DIR:PATH=${Protobuf_INCLUDE_DIR}"
            "-DProtobuf_LITE_LIBRARY:FILEPATH=${Protobuf_LITE_LIBRARY}"
            "-DProtobuf_PROTOC_EXECUTABLE:FILEPATH=${Protobuf_PROTOC_EXECUTABLE}")
        set(DEPENDS "")
    else()
        if(NAVIT_PROTOBUF_SOURCE_DIR)
            set(SOURCE SOURCE_DIR "${NAVIT_PROTOBUF_SOURCE_DIR}" DOWNLOAD_COMMAND "")
        else()
            set(SOURCE URL "${PROTOBUF_URL}" URL_HASH "SHA256=${PROTOBUF_SHA256}" SOURCE_DIR "${WORK}/protobuf")
        endif()
        set(PROTOBUF_ARGUMENTS "-DProtobuf_DIR:PATH=${PREFIX}/lib/cmake/protobuf")
        if(CMAKE_CROSSCOMPILING)
            list(APPEND PROTOBUF_ARGUMENTS "-DProtobuf_PROTOC_EXECUTABLE:FILEPATH=${Protobuf_PROTOC_EXECUTABLE}")
        endif()
        ExternalProject_Add(
            navit_protobuf_build
            ${COMMON_ARGUMENTS} ${SOURCE}
            BINARY_DIR "${WORK}/protobuf-build"
            CMAKE_CACHE_ARGS ${LIBRARY_ARGUMENTS} ${PROTOBUF_OPTIONS} "-DCMAKE_INSTALL_PREFIX:PATH=${PREFIX}"
                             "-DCMAKE_INSTALL_CMAKEDIR:STRING=lib/cmake/protobuf" ${BUILD_ARGUMENTS}
            BUILD_BYPRODUCTS "${PROTOBUF_LIBRARY}")
        set(DEPENDS DEPENDS navit_protobuf_build)
    endif()

    if(NAVIT_VALHALLA_SOURCE_DIR)
        # Its copy is changed, not the folder itself
        set(SOURCE DOWNLOAD_COMMAND ${CMAKE_COMMAND} -E true)
        set(FROM "${NAVIT_VALHALLA_SOURCE_DIR}")
    else()
        set(SOURCE URL "${VALHALLA_URL}" URL_HASH "SHA256=${VALHALLA_SHA256}" DOWNLOAD_NO_EXTRACT TRUE)
        set(FROM <DOWNLOADED_FILE>)
    endif()
    ExternalProject_Add(
        navit_valhalla_build
        ${COMMON_ARGUMENTS} ${SOURCE}
        SOURCE_DIR "${WORK}/valhalla"
        BINARY_DIR "${WORK}/valhalla-build"
        ${DEPENDS}
        PATCH_COMMAND ${CMAKE_COMMAND} "-DFROM=${FROM}" "-DTO=<SOURCE_DIR>" "-DVERSION=${VALHALLA_VERSION}" -P
                      "${CMAKE_CURRENT_LIST_DIR}/valhalla/prepare_valhalla.cmake"
        CMAKE_CACHE_ARGS ${LIBRARY_ARGUMENTS} ${PROTOBUF_ARGUMENTS} ${VALHALLA_OPTIONS}
                         "-DCMAKE_INSTALL_PREFIX:PATH=${PREFIX}" ${BUILD_ARGUMENTS}
        BUILD_BYPRODUCTS "${VALHALLA_LIBRARY}")
    # Check the licences and delete everything but the result, it is 10 times as large
    ExternalProject_Add_Step(
        navit_valhalla_build finish
        COMMAND ${CMAKE_COMMAND} "-DBUILD=<BINARY_DIR>" "-DNINJA=${CMAKE_MAKE_PROGRAM}"
                "-DLIST=${PREFIX}/third_party_headers.txt" -P "${CMAKE_CURRENT_LIST_DIR}/valhalla/check_headers.cmake"
        COMMAND ${CMAKE_COMMAND} -E rm -rf "${WORK}/protobuf" "${WORK}/protobuf-build" "${WORK}/valhalla"
                "${WORK}/valhalla-build"
        COMMAND ${CMAKE_COMMAND} -E touch "${WORK}/finished" "${FINISHED_HERE}"
        DEPENDEES install)
    add_dependencies(navit_valhalla navit_valhalla_build)
endif()

# The headers don't exist yet when Valhalla is built for the first time
file(MAKE_DIRECTORY "${PREFIX}/include/valhalla/third_party" "${PROTOBUF_INCLUDE_DIR}")
target_include_directories(
    navit_valhalla SYSTEM INTERFACE "${PREFIX}/include" "${PREFIX}/include/valhalla"
                                    "${PREFIX}/include/valhalla/third_party" "${PROTOBUF_INCLUDE_DIR}")
# The same ones as in the library, some of them change its classes
target_compile_definitions(
    navit_valhalla
    INTERFACE ENABLE_THREAD_SAFE_TILE_REF_COUNT
              LOGGING_LEVEL_NONE
              HAS_REMOTE_API=0
              AUTO_DOWNLOAD=0
              BOOST_NO_CXX11_SCOPED_ENUMS
              BOOST_ALLOW_DEPRECATED_HEADERS
              BOOST_BIND_GLOBAL_PLACEHOLDERS
              $<$<BOOL:${WIN32}>:NOGDI>
              $<$<BOOL:${WIN32}>:WIN32_LEAN_AND_MEAN>)
# As targets, so that CMake knows their order in the command of the linker. It matters when the plugins are static.
add_library(navit_valhalla_protobuf UNKNOWN IMPORTED)
set_target_properties(navit_valhalla_protobuf PROPERTIES IMPORTED_LOCATION "${PROTOBUF_LIBRARY}")
add_library(navit_valhalla_library STATIC IMPORTED)
set_target_properties(navit_valhalla_library PROPERTIES IMPORTED_LOCATION "${VALHALLA_LIBRARY}")
target_link_libraries(
    navit_valhalla_library INTERFACE navit_valhalla_protobuf ZLIB::ZLIB
                                     $<$<BOOL:${CMAKE_USE_PTHREADS_INIT}>:Threads::Threads> $<$<BOOL:${WIN32}>:ws2_32>)
target_link_libraries(navit_valhalla INTERFACE navit_valhalla_library Boost::headers)
