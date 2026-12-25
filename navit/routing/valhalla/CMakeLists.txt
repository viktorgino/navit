# Only these files use the headers of Valhalla. They have no Qt, so that moc doesn't read all of its headers.
add_library(
    routing_valhalla_engine OBJECT
    driving_costs.cpp
    driving_costs.h
    road_clock.h
    road_hours.cpp
    road_hours.h
    route_engine.cpp
    route_engine.h
    street_tiles.cpp
    street_tiles.h
    tile_index.cpp
    tile_index.h)
set_target_properties(
    routing_valhalla_engine
    PROPERTIES AUTOMOC OFF
               AUTOUIC OFF
               AUTORCC OFF
               POSITION_INDEPENDENT_CODE ON)
target_link_libraries(routing_valhalla_engine PRIVATE navit_valhalla)
target_include_directories(routing_valhalla_engine PRIVATE ${CMAKE_SOURCE_DIR}/navit)
if(NAVIT_ENABLE_SANITIZERS)
    # Valhalla itself is built without them. The linker takes any copy of an inline function, so these files must not
    # bring checked ones into the library.
    set_source_files_properties(driving_costs.cpp road_hours.cpp route_engine.cpp PROPERTIES COMPILE_OPTIONS
                                                                                             -fno-sanitize=all)
endif()

navit_add_plugin(routing_valhalla ValhallaRoutingPlugin valhalla_plugin.cpp valhalla_plugin.h street_driver.cpp
                 street_driver.h)
target_link_libraries(routing_valhalla PRIVATE routing_valhalla_engine Qt6::Core)
target_include_directories(routing_valhalla PRIVATE ${CMAKE_SOURCE_DIR}/navit ${CMAKE_SOURCE_DIR}/navit/includes)
if(NOT WIN32 AND NOT APPLE)
    # Another library of the program could have another version of protobuf
    target_link_options(routing_valhalla PRIVATE -Wl,--exclude-libs,ALL)
endif()

cmake_path(SET LICENSE_DIR NORMALIZE ${SHARE_DIR}/licenses/valhalla)
install(FILES THIRD_PARTY_LICENSES.txt DESTINATION ${LICENSE_DIR})
