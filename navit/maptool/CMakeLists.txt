# Makes maps from the data of OpenStreetMap. It is a program of its own that isn't needed to use Navit, only what is
# here needs GLib and protobuf-c. See the option BUILD_MAPTOOL.

if(CMAKE_SIZEOF_VOID_P LESS 8)
    message(FATAL_ERROR "maptool needs a 64 bit system")
endif()

find_package(PkgConfig REQUIRED)
pkg_check_modules(GLIB2 REQUIRED IMPORTED_TARGET glib-2.0>=2.32)
pkg_check_modules(PROTOBUF_C REQUIRED IMPORTED_TARGET libprotobuf-c)
find_program(PROTOC_C protoc-c REQUIRED)

set(PROTOBUF_SOURCES "")
foreach(PROTO fileformat osmformat)
    set(OUTPUTS ${CMAKE_CURRENT_BINARY_DIR}/${PROTO}.pb-c.c ${CMAKE_CURRENT_BINARY_DIR}/${PROTO}.pb-c.h)
    add_custom_command(
        OUTPUT ${OUTPUTS}
        COMMAND ${PROTOC_C} --c_out=${CMAKE_CURRENT_BINARY_DIR} --proto_path=${CMAKE_CURRENT_SOURCE_DIR}
                ${CMAKE_CURRENT_SOURCE_DIR}/${PROTO}.proto
        DEPENDS ${PROTO}.proto
        VERBATIM)
    list(APPEND PROTOBUF_SOURCES ${OUTPUTS})
endforeach()

add_executable(
    maptool
    boundaries.c
    buffer.c
    ch.c
    coastline.c
    geom_segments.c
    itembin.c
    itembin_buffer.c
    itembin_slicer.c
    maptool.c
    misc.c
    osm.c
    osm_o5m.c
    osm_protobuf.c
    osm_protobufdb.c
    osm_psql.c
    osm_relations.c
    osm_xml.c
    sourcesink.c
    tempfile.c
    tile.c
    zip.c
    ${PROTOBUF_SOURCES})
set_target_properties(
    maptool
    PROPERTIES AUTOMOC OFF
               AUTOUIC OFF
               AUTORCC OFF)
target_compile_definitions(maptool PRIVATE MODULE=maptool HAVE_GLIB=1)
target_include_directories(maptool PRIVATE ${CMAKE_CURRENT_BINARY_DIR} ${CMAKE_SOURCE_DIR}/navit
                                           ${CMAKE_SOURCE_DIR}/navit/includes)
target_link_libraries(maptool PRIVATE navit_core PkgConfig::GLIB2 PkgConfig::PROTOBUF_C ZLIB::ZLIB)
if(NOT WIN32)
    target_link_libraries(maptool PRIVATE m)
endif()

install(TARGETS maptool DESTINATION ${BIN_DIR})
