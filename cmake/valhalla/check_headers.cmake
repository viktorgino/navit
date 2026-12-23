# Fails if an object of a build was compiled with a header that must not get into Navit because of its licence:
# protozero and vtzero (which includes it) are partly under the Apache License 2.0, and Abseil is under it completely.
#
# cmake -DBUILD=<build folder> [-DNINJA=<program>] [-DLIST=<file>] -P check_headers.cmake
#
# LIST: a file for the names of the headers of third_party that were used, to look up their licences

cmake_minimum_required(VERSION 3.21)

# What each object depends on, as the compiler reported it
set(FILES "")
if(EXISTS "${BUILD}/build.ninja")
    set(FILES "${BUILD}/CMakeFiles/dependencies.txt")
    execute_process(
        COMMAND "${NINJA}" -C "${BUILD}" -t deps
        OUTPUT_FILE "${FILES}"
        RESULT_VARIABLE RESULT)
    if(NOT RESULT EQUAL 0)
        message(FATAL_ERROR "${NINJA} can't list the headers that were used in ${BUILD}")
    endif()
else()
    file(GLOB_RECURSE FILES "${BUILD}/compiler_depend.internal" "${BUILD}/*.d")
endif()

set(COUNT 0)
set(USED "")
set(FORBIDDEN "")
foreach(FILE ${FILES})
    file(STRINGS "${FILE}" HEADERS REGEX "\\.(h|hpp|inc|ipp)[ \\]*$")
    list(LENGTH HEADERS LENGTH)
    math(EXPR COUNT "${COUNT} + ${LENGTH}")
    file(STRINGS "${FILE}" HEADERS REGEX "[/\\](third_party|protozero|vtzero|absl)[/\\]")
    string(REPLACE "\\" "/" HEADERS "${HEADERS}")
    list(TRANSFORM HEADERS STRIP)
    list(REMOVE_DUPLICATES HEADERS)
    foreach(HEADER ${HEADERS})
        if(HEADER MATCHES "/(protozero|vtzero|absl)/.*\\.(h|hpp|inc|ipp)")
            list(APPEND FORBIDDEN "${HEADER}")
        elseif(HEADER MATCHES "third_party/.*\\.(h|hpp)")
            list(APPEND USED "${CMAKE_MATCH_0}")
        endif()
    endforeach()
endforeach()

if(COUNT EQUAL 0)
    message(FATAL_ERROR "There are no records of the headers that were used in ${BUILD}")
endif()
if(FORBIDDEN)
    list(REMOVE_DUPLICATES FORBIDDEN)
    list(JOIN FORBIDDEN "\n  " FORBIDDEN)
    message(FATAL_ERROR "These headers can't be combined with GPL version 2 only:\n  ${FORBIDDEN}")
endif()
if(LIST)
    list(SORT USED)
    list(REMOVE_DUPLICATES USED)
    list(JOIN USED "\n" USED)
    file(WRITE "${LIST}" "${USED}\n")
endif()
message(STATUS "No header of protozero, vtzero or Abseil in ${BUILD} (${COUNT} records checked)")
