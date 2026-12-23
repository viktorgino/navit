# Checks that cmake/valhalla/check_headers.cmake finds each kind of forbidden header, with invented records of a
# compiler
#
# cmake -DSCRIPT=<check_headers.cmake> -DFOLDER=<empty folder> -P checkValhallaHeaders.cmake

# Is the text accepted as the headers that an object needs?
function(check TEXT EXPECTED)
    file(REMOVE_RECURSE "${FOLDER}")
    file(WRITE "${FOLDER}/file.cpp.d" "file.cpp.o: /src/file.cpp \\\n /usr/include/string.h \\\n ${TEXT}\n")
    execute_process(
        COMMAND "${CMAKE_COMMAND}" "-DBUILD=${FOLDER}" -P "${SCRIPT}"
        RESULT_VARIABLE RESULT
        OUTPUT_VARIABLE OUTPUT
        ERROR_VARIABLE OUTPUT)
    if(RESULT EQUAL 0)
        set(RESULT accepted)
    elseif(OUTPUT MATCHES "can't be combined with GPL")
        set(RESULT refused)
    endif()
    if(NOT RESULT STREQUAL EXPECTED)
        message(SEND_ERROR "${TEXT} should be ${EXPECTED}, but it is: ${RESULT}\n${OUTPUT}")
    endif()
endfunction()

check("/src/valhalla/third_party/rapidjson/document.h" accepted)
check("/src/navit/absolute.h" accepted)
check("/src/third_party/protozero/include/protozero/varint.hpp" refused)
check("/src/third_party/vtzero/include/vtzero/vector_tile.hpp" refused)
check("/usr/include/absl/strings/string_view.h" refused)
check("/usr/include/absl/base/internal/spinlock_wait.inc" refused)
check("C:\\\\vcpkg\\\\include\\\\absl\\\\base\\\\config.h" refused)
file(REMOVE_RECURSE "${FOLDER}")
