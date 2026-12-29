include(GenerateExportHeader)

add_subdirectory(graphics)
add_subdirectory(map/binfile)
add_subdirectory(map/pmtiles)
add_subdirectory(map/textfile)
if(NAVIT_ENABLE_PACKAGE_SEARCH)
    add_subdirectory(map/package)
endif()
add_subdirectory(vehicle/demo)
add_subdirectory(vehicle/file)
add_subdirectory(vehicle/gpsd)
if(TARGET Qt6::Positioning)
    add_subdirectory(vehicle/qt)
endif()
if(NAVIT_ENABLE_TRAFFIC)
    add_subdirectory(traffic/mock)
endif()
if(NAVIT_ENABLE_VALHALLA)
    add_subdirectory(routing/valhalla)
endif()
if(NAVIT_USE_MAP_MANAGER)
    add_subdirectory(core/monocypher)
endif()

set(NAVIT_LIBS Qt6::Core Qt6::Gui Qt6::Quick Qt6::Svg ZLIB::ZLIB)
if(TARGET Qt6::TextToSpeech)
    list(APPEND NAVIT_LIBS Qt6::TextToSpeech)
endif()
if(LIBLZMA_FOUND)
    list(APPEND NAVIT_LIBS ${LIBLZMA_LIBRARIES})
endif()

set(CMAKE_WINDOWS_EXPORT_ALL_SYMBOLS ON)

add_library(
    navit_core
    ${NAVIT_LIBRARY_TYPE}
    core/cached_file.cpp
    core/clock.cpp
    core/coordinates.cpp
    core/camera_rules.h
    core/camera_rules.cpp
    core/countries.cpp
    core/attribute_type.cpp
    core/coordinate_text.h
    core/coordinate_text.cpp
    core/core_thread.cpp
    core/crash_handler.cpp
    core/disk_files.h
    core/disk_files.cpp
    core/geometry.cpp
    core/house_numbers.cpp
    core/installed_maps.h
    core/installed_maps.cpp
    core/json_fields.h
    core/json_fields.cpp
    core/address.cpp
    core/bookmarks_import.cpp
    core/bookmarks_store.cpp
    core/item_type.cpp
    core/logging.cpp
    core/maneuver.h
    core/maneuver.cpp
    core/map_search.cpp
    core/map_set.cpp
    core/map_settings.h
    core/map_settings.cpp
    core/map_swapper.h
    core/map_swapper.cpp
    core/map_transform.cpp
    core/alert_places.h
    core/alert_places.cpp
    core/alert_watcher.h
    core/alert_watcher.cpp
    core/along_route.h
    core/along_route.cpp
    core/announce_times.h
    core/navigation.h
    core/navigation.cpp
    core/nmea.h
    core/nmea.cpp
    core/plugin_registry.cpp
    core/found_place.h
    core/opening_hours.h
    core/opening_hours.cpp
    core/opening_texts.h
    core/opening_texts.cpp
    core/shown_text.h
    core/shown_text.cpp
    core/place_finder.h
    core/place_finder.cpp
    core/paused_trip.h
    core/paused_trip.cpp
    core/place_details.h
    core/place_details.cpp
    core/place_index.h
    core/place_questions.h
    core/place_questions.cpp
    core/place_search.h
    core/place_search.cpp
    core/place_texts.h
    core/place_texts.cpp
    core/query_parser.h
    core/query_parser.cpp
    core/region_package.h
    core/mapped_file.h
    core/mapped_file.cpp
    core/read_failures.h
    core/read_failures.cpp
    core/region_package.cpp
    core/position.h
    core/position_vehicle.h
    core/position_vehicle.cpp
    core/prompt_builder.cpp
    core/prompt_info.h
    core/prompt_parts.cpp
    core/indexed_heap.h
    core/graph_routing.h
    core/graph_routing.cpp
    core/lane_guidance.h
    core/lane_guidance.cpp
    core/known_routes.h
    core/known_routes.cpp
    core/package_routing.h
    core/package_routing.cpp
    core/road_signs.h
    core/road_signs.cpp
    core/route.h
    core/route.cpp
    core/route_alternatives.h
    core/route_alternatives.cpp
    core/route_plan.h
    core/route_details.h
    core/route_details.cpp
    core/chosen_way.h
    core/chosen_way.cpp
    core/given_way.h
    core/given_way.cpp
    core/given_way_routing.h
    core/given_way_routing.cpp
    core/performance.h
    core/performance.cpp
    core/route_corridor.h
    core/route_corridor.cpp
    core/route_follower.h
    core/route_follower.cpp
    core/route_graph.h
    core/route_graph.cpp
    core/route_lanes.h
    core/route_lanes.cpp
    core/route_options.h
    core/route_options.cpp
    core/route_signs.h
    core/route_signs.cpp
    core/route_solver.h
    core/route_solver.cpp
    core/water_areas.h
    core/water_areas.cpp
    core/router.h
    core/router.cpp
    core/routing_backend.h
    core/sea_merger.h
    core/sea_merger.cpp
    core/map_ground.h
    core/map_ground.cpp
    core/search_ranking.h
    core/search_ranking.cpp
    core/search_service.cpp
    core/search_words.h
    core/search_words.cpp
    core/shop_search.h
    core/shop_search.cpp
    core/spelling.h
    core/spelling.cpp
    core/step_search.h
    core/step_search.cpp
    core/street_houses.h
    core/street_houses.cpp
    core/text_search.h
    core/text_search.cpp
    core/vocabulary.h
    core/vocabulary.cpp
    core/speech.h
    core/speech.cpp
    core/speech_backends.h
    core/speech_backends.cpp
    core/speech_player.h
    core/speech_player.cpp
    core/speech_process.h
    core/speech_process.cpp
    core/driver_alerts.h
    core/driver_alerts.cpp
    core/driving_monitor.h
    core/driving_monitor.cpp
    core/speed_monitor.h
    core/speed_monitor.cpp
    core/stop_detour.h
    core/stop_detour.cpp
    core/stop_position.h
    core/stop_position.cpp
    core/street_closure.cpp
    core/sun.cpp
    core/text_normaliser.h
    core/text_normaliser.cpp
    core/tour_file.h
    core/tour_file.cpp
    core/tour_folders.h
    core/tour_folders.cpp
    core/storage_drives.h
    core/storage_drives.cpp
    core/zip_reader.h
    core/zip_reader.cpp
    core/track_file.h
    core/track_file.cpp
    core/map_matcher.h
    core/map_matcher.cpp
    core/nearby_streets.h
    core/nearby_streets.cpp
    core/tracking.h
    core/tracking.cpp
    core/translations.cpp
    core/vehicle_profile.cpp
    core/link_registration.h
    core/link_registration.cpp
    core/open_requests.h
    core/open_requests.cpp
    core/running_instance.h
    core/running_instance.cpp
    core/only_way.h
    core/only_way.cpp
    core/tunnel_drive.h
    core/tunnel_drive.cpp
    core/way_ahead.h
    core/way_ahead.cpp
    graphics.cpp
    graphics_displaylist.cpp
    linguistics.cpp
    navit.cpp
    place_pins.h
    place_pins.cpp
    core/geo_coord.h
    vehicle.cpp
    includes/NavitSignals.h
    includes/NavitSpeechPlugin.h
    config_loader.cpp
    plugin_loader.cpp
    runtime_paths.cpp
    config_loader_navit.h
    config_loader_layout.h
    config_loader_profiles.h
    graphics_polygons.cpp)

# The pins for places on the map, see place_pins.h
file(GLOB PLACE_PICTURES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/icons/places/*.svg)
qt_add_resources(
    navit_core
    place_icons
    PREFIX
    /places
    BASE
    ${CMAKE_CURRENT_SOURCE_DIR}/icons/places
    FILES
    ${CMAKE_CURRENT_SOURCE_DIR}/icons/places/places.json
    ${PLACE_PICTURES})

# Changes the classes of the core, so that everything that uses them needs to know it
if(NAVIT_ENABLE_TRAFFIC)
    target_sources(navit_core PRIVATE core/traffic.h core/traffic.cpp)
    target_compile_definitions(navit_core PUBLIC NAVIT_ENABLE_TRAFFIC=1)
endif()

if(NAVIT_ENABLE_DOWNLOADS)
    target_sources(navit_core PRIVATE core/download_rules.h core/download_rules.cpp core/downloader.h
                                      core/downloader.cpp core/link_lookup.h core/link_lookup.cpp)
    target_compile_definitions(navit_core PUBLIC NAVIT_ENABLE_DOWNLOADS=1)
endif()

# Changes the class Navit, so that everything that uses it needs to know it
if(NAVIT_USE_MAP_MANAGER)
    target_sources(
        navit_core
        PRIVATE core/map_catalog.h
                core/map_catalog.cpp
                core/map_file.h
                core/map_file.cpp
                core/map_manager.h
                core/map_manager.cpp
                core/map_move.cpp
                core/map_store.h
                core/map_store.cpp
                core/network_watcher.h
                core/network_watcher.cpp
                core/signature.h
                core/signature.cpp
                core/signed_list.h
                core/signed_list.cpp
                core/small_download.h
                core/small_download.cpp
                core/unpacker.h
                core/unpacker.cpp
                core/voice_catalog.h
                core/voice_catalog.cpp
                core/voice_engine.h
                core/voice_engine.cpp
                core/voice_manager.h
                core/voice_manager.cpp
                core/voice_package.h
                core/voice_package.cpp
                core/voice_settings.h
                core/voice_settings.cpp
                core/voice_store.h
                core/voice_store.cpp)
    target_compile_definitions(navit_core PUBLIC NAVIT_USE_MAP_MANAGER=1)
    target_include_directories(navit_core SYSTEM PRIVATE ${NAVIT_ZSTD_INCLUDE_DIR})
    target_link_libraries(navit_core PUBLIC navit_monocypher ${NAVIT_ZSTD_LIBRARY})
endif()

# For the packages that need a newer version
set_property(
    SOURCE core/region_package.cpp
    APPEND
    PROPERTY COMPILE_DEFINITIONS NAVIT_VERSION="${PROJECT_VERSION}"
             $<$<BOOL:${NAVIT_ENABLE_VALHALLA}>:NAVIT_VALHALLA_VERSION="${VALHALLA_VERSION}">
             $<$<BOOL:${NAVIT_ENABLE_PACKAGE_SEARCH}>:NAVIT_ENABLE_PACKAGE_SEARCH>)

generate_export_header(navit_core EXPORT_MACRO_NAME NAVIT_CORE_EXPORT EXPORT_FILE_NAME
                       "${CMAKE_BINARY_DIR}/navit_core_export.h")

if(MSVC)
    target_compile_options(navit_core PRIVATE /W4)
else()
    target_compile_options(navit_core PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

if(MINGW)
    target_link_options(navit_core PRIVATE -Wl,--export-all-symbols)
endif()

target_compile_definitions(navit_core PRIVATE $<$<OR:$<CONFIG:Debug>,$<CONFIG:RelWithDebInfo>>:QT_QML_DEBUG>)
if(TARGET Qt6::TextToSpeech)
    target_compile_definitions(navit_core PRIVATE NAVIT_HAVE_QT_TTS=1)
endif()
if(TARGET Qt6::Multimedia)
    target_compile_definitions(navit_core PRIVATE NAVIT_HAVE_QT_MULTIMEDIA=1)
    target_link_libraries(navit_core PRIVATE Qt6::Multimedia)
endif()
# Another start of Navit gives its link to the one that runs, also without the downloads
target_link_libraries(navit_core PUBLIC ${NAVIT_LIBS} Qt6::Network)

target_include_directories(navit_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/graphics/
                                             ${CMAKE_CURRENT_SOURCE_DIR}/includes/ ${CMAKE_BINARY_DIR})

target_compile_definitions(navit_core PRIVATE MODULE=navit "PREFIX=\"${CMAKE_INSTALL_PREFIX}\"")
if(NAVIT_STATIC_PLUGINS)
    target_compile_definitions(navit_core PUBLIC NAVIT_CORE_STATIC_DEFINE)
endif()

# Install/copy all JSON files
file(GLOB JSON_FILES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/config/*.json)
install(FILES ${JSON_FILES} DESTINATION ${SHARE_DIR})
add_custom_target(navit_config_json ALL COMMAND ${CMAKE_COMMAND} -E copy ${JSON_FILES} ${CMAKE_BINARY_DIR})

# The words that the search knows, see core/search_words.h
install(DIRECTORY search DESTINATION ${SHARE_DIR})
add_custom_target(navit_search_words ALL COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/search
                                                 ${CMAKE_BINARY_DIR}/search)

target_link_libraries(graphics_qt PRIVATE navit_core)
target_link_libraries(map_binfile PRIVATE navit_core)
target_link_libraries(map_pmtiles PRIVATE navit_core)
target_link_libraries(map_textfile PRIVATE navit_core)
target_link_libraries(vehicle_demo navit_core)
if(NAVIT_ENABLE_TRAFFIC)
    target_link_libraries(traffic_mock PRIVATE navit_core)
endif()
if(NAVIT_ENABLE_VALHALLA)
    target_link_libraries(routing_valhalla PRIVATE navit_core)
endif()

navit_create_plugins_target()

qt_add_resources(NAVIT_QRC "navit.qrc")

add_executable(navit_app main.cpp ${NAVIT_QRC})
target_link_libraries(navit_app PRIVATE navit_plugins navit_core ${NAVIT_LIBS})
if(MSVC)
    target_compile_options(navit_app PRIVATE /W4)
else()
    target_compile_options(navit_app PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()
target_include_directories(navit_app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/graphics/ ${CMAKE_CURRENT_SOURCE_DIR}/includes/)

add_custom_command(
    TARGET navit_app
    POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:navit_app> ${CMAKE_BINARY_DIR})
