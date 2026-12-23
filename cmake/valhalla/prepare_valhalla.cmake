# Copies the sources of Valhalla that Navit needs, and changes them where they don't fit.
#
# cmake -DFROM=<archive or folder> -DTO=<folder> -DVERSION=<expected version> -P prepare_valhalla.cmake
#
# A new version of Valhalla: every change below stops the build if the text that it replaces isn't there any more.
# README.md in navit/routing/valhalla tells what else to check.

cmake_minimum_required(VERSION 3.21)

# Without the tests, tools and most of the submodules. protozero, vtzero and libosmium must not be here: protozero is
# partly under the Apache License 2.0, see tile_action.cc. vcpkg.json must not be here either, because the toolchain
# file of vcpkg would install everything that it lists.
set(PARTS
    CMakeLists.txt
    CHANGELOG.md
    COPYING
    LICENSE.md
    README.md
    libvalhalla.pc.in
    cmake
    date_time
    locales
    proto
    scripts
    src
    valhalla
    third_party/cpp-statsd-client/include
    third_party/date/include
    third_party/dirent/include
    third_party/flatbush/flatbush.h
    third_party/rapidjson/include
    third_party/tz
    third_party/unordered_dense/include)

file(REMOVE_RECURSE "${TO}" "${TO}.tmp")
if(IS_DIRECTORY "${FROM}")
    set(SOURCE "${FROM}")
else()
    # Only these parts: the paths of others are too long for Windows
    list(TRANSFORM PARTS PREPEND "*/" OUTPUT_VARIABLE PATTERNS)
    file(
        ARCHIVE_EXTRACT
        INPUT
        "${FROM}"
        DESTINATION
        "${TO}.tmp"
        PATTERNS
        ${PATTERNS})
    file(GLOB SOURCE "${TO}.tmp/*")
endif()
foreach(PART ${PARTS})
    if(NOT EXISTS "${SOURCE}/${PART}")
        message(FATAL_ERROR "${FROM} has no ${PART}. A copy from Git needs its submodules, too.")
    endif()
    cmake_path(GET PART PARENT_PATH FOLDER)
    file(COPY "${SOURCE}/${PART}" DESTINATION "${TO}/${FOLDER}")
endforeach()
file(REMOVE_RECURSE "${TO}.tmp")

file(READ "${TO}/valhalla/valhalla.h" HEADER)
set(FOUND "")
foreach(PART MAJOR MINOR PATCH)
    string(REGEX MATCH "VALHALLA_VERSION_${PART} ([0-9]+)" IGNORED "${HEADER}")
    list(APPEND FOUND "${CMAKE_MATCH_1}")
endforeach()
list(JOIN FOUND "." FOUND)
if(NOT FOUND STREQUAL VERSION)
    message(FATAL_ERROR "${FROM} is Valhalla ${FOUND}, but Navit needs ${VERSION}")
endif()

# Replace a text that has to be there
function(replace_in FILE OLD NEW)
    file(READ "${TO}/${FILE}" TEXT)
    string(FIND "${TEXT}" "${OLD}" POSITION)
    if(POSITION EQUAL -1)
        message(FATAL_ERROR "Can't change ${FILE} of Valhalla ${VERSION}, it doesn't have this text:\n${OLD}")
    endif()
    string(REPLACE "${OLD}" "${NEW}" TEXT "${TEXT}")
    file(WRITE "${TO}/${FILE}" "${TEXT}")
endfunction()

# Licence: the only file that uses protozero, and the places where its headers would be
file(COPY_FILE "${CMAKE_CURRENT_LIST_DIR}/tile_action.cc" "${TO}/src/loki/tile_action.cc")
replace_in(src/loki/CMakeLists.txt "\${vtzero_include_dirs}" "")
replace_in(src/tyr/CMakeLists.txt "\${VALHALLA_SOURCE_DIR}/third_party/protozero/include" "")

# This file is made with nmake or make, and awk. They aren't always there, and nmake can't be used with MSYS2. It is a
# copy of the result, the leap seconds until 2016 (there was none since then). Git can have changed its line ends.
file(READ "${CMAKE_CURRENT_LIST_DIR}/leapseconds" TEXT)
file(
    CONFIGURE
    OUTPUT
    "${TO}/third_party/tz/leapseconds"
    CONTENT
    "${TEXT}"
    @ONLY
    NEWLINE_STYLE
    UNIX)
replace_in(src/baldr/CMakeLists.txt "COMMAND \${MAKE_CMD} leapseconds" "COMMAND \${CMAKE_COMMAND} -E true")

# zlib is found with pkg-config, which is rare on Windows. CMake finds it without that, like for Navit itself.
replace_in(
    CMakeLists.txt
    "pkg_check_modules(ZLIB REQUIRED IMPORTED_TARGET zlib)"
    "find_package(ZLIB REQUIRED)
add_library(PkgConfig::ZLIB INTERFACE IMPORTED)
set_target_properties(PkgConfig::ZLIB PROPERTIES INTERFACE_LINK_LIBRARIES ZLIB::ZLIB
                                                 INTERFACE_INCLUDE_DIRECTORIES \"\${ZLIB_INCLUDE_DIRS}\")")
replace_in(CMakeLists.txt "find_package(PkgConfig REQUIRED)" "")

# There is no C code. CMake would use any C compiler that it finds, which can be another one than for C++.
replace_in(CMakeLists.txt "project(valhalla LANGUAGES CXX C)" "project(valhalla LANGUAGES CXX)")
