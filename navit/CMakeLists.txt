include(GenerateExportHeader)

add_subdirectory(graphics)
add_subdirectory(map/binfile)
add_subdirectory(map/textfile)
add_subdirectory(vehicle/demo)
add_subdirectory(vehicle/file)
add_subdirectory(vehicle/gpsd)
if(TARGET Qt6::Positioning)
    add_subdirectory(vehicle/qt)
endif()
if(NAVIT_ENABLE_TRAFFIC)
    add_subdirectory(traffic/mock)
endif()

set(NAVIT_LIBS
    Qt6::Core
    Qt6::Gui
    Qt6::Quick
    Qt6::Svg
    PkgConfig::GLIB2
    PkgConfig::FONTCONFIG
    PkgConfig::ZLIB)
if(TARGET Qt6::Quick3D)
    list(APPEND NAVIT_LIBS Qt6::Quick3D)
endif()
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
    attr.c
    callback.c
    core/c_memory.cpp
    core/coord_c.cpp
    core/coordinates.cpp
    core/countries.cpp
    core/core_thread.cpp
    core/crash_handler.cpp
    core/event_c.cpp
    core/geometry.cpp
    core/house_numbers.cpp
    core/address.cpp
    core/bookmarks_import.cpp
    core/bookmarks_store.cpp
    core/logging.cpp
    core/map_search.cpp
    core/map_set.cpp
    core/map_transform.cpp
    core/navigation.h
    core/navigation.cpp
    core/nmea.h
    core/nmea.cpp
    core/plugin_registry.cpp
    core/position.h
    core/position_vehicle.h
    core/position_vehicle.cpp
    core/indexed_heap.h
    core/router.h
    core/router.cpp
    core/search_service.cpp
    core/speech.h
    core/speech.cpp
    core/sun.cpp
    core/track_file.h
    core/track_file.cpp
    core/tracking.h
    core/tracking.cpp
    core/translations.cpp
    core/vehicle_profile.cpp
    data_window.c
    file.cpp
    geom.cpp
    graphics.cpp
    graphics_displaylist.cpp
    item.c
    log.c
    main.c
    map.c
    linguistics.cpp
    mapset.c
    messages.c
    navit.cpp
    navit_object.c
    param.c
    core/geo_coord.h
    util.cpp
    vehicle.cpp
    includes/NavitConfig.h
    includes/NavitSignals.h
    config_loader.cpp
    plugin_loader.cpp
    runtime_paths.cpp
    config_loader_navit.h
    config_loader_layout.h
    config_loader_profiles.h
    graphics_polygons.cpp)

# Changes the classes of the core, so that everything that uses them needs to know it
if(NAVIT_ENABLE_TRAFFIC)
    target_sources(navit_core PRIVATE core/traffic.h core/traffic.cpp)
    target_compile_definitions(navit_core PUBLIC NAVIT_ENABLE_TRAFFIC=1)
endif()

generate_export_header(navit_core EXPORT_MACRO_NAME NAVIT_CORE_EXPORT EXPORT_FILE_NAME
                       "${CMAKE_BINARY_DIR}/navit_core_export.h")

if(MSVC)
    target_compile_options(navit_core PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/W4>)
else()
    target_compile_options(navit_core PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -Wno-unused-parameter>
                                              $<$<COMPILE_LANGUAGE:C>:-Wall>)
endif()

if(WIN32)
    target_compile_definitions(navit_core PUBLIC HAVE_API_WIN32_BASE=1 HAVE_API_WIN32=1)
    if(MINGW)
        target_link_options(navit_core PRIVATE -Wl,--export-all-symbols)
    endif()
    target_link_libraries(navit_core ws2_32 winmm)
endif()

target_compile_definitions(navit_core PRIVATE $<$<OR:$<CONFIG:Debug>,$<CONFIG:RelWithDebInfo>>:QT_QML_DEBUG>)
if(TARGET Qt6::TextToSpeech)
    target_compile_definitions(navit_core PRIVATE NAVIT_HAVE_QT_TTS=1)
endif()
target_link_libraries(navit_core ${NAVIT_LIBS})

target_include_directories(navit_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/graphics/
                                             ${CMAKE_CURRENT_SOURCE_DIR}/includes/ ${CMAKE_BINARY_DIR})

target_compile_definitions(navit_core PRIVATE MODULE=navit "LIBDIR=\"${CMAKE_INSTALL_PREFIX}/${LIB_DIR}\""
                                              "PREFIX=\"${CMAKE_INSTALL_PREFIX}\"")
if(NAVIT_STATIC_PLUGINS)
    target_compile_definitions(navit_core PUBLIC NAVIT_CORE_STATIC_DEFINE)
endif()

# Install/copy all XML files
set(XMLCFG_ALL_FILE_PREFIXES
    "navit;navit_layout_car;navit_layout_car_dark;navit_layout_car_android;navit_layout_car_simple;navit_layout_bike;navit_layout_th;navit_layout_car_modern"
)
set(XML_FILES "")
foreach(XMLFILE_PREFIX ${XMLCFG_ALL_FILE_PREFIXES})
    list(APPEND XML_FILES ${CMAKE_CURRENT_SOURCE_DIR}/config/${XMLFILE_PREFIX}.xml)
    install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/config/${XMLFILE_PREFIX}.xml DESTINATION ${SHARE_DIR})
endforeach()
add_custom_target(navit_config_xml ALL COMMAND ${CMAKE_COMMAND} -E copy ${XML_FILES} ${CMAKE_BINARY_DIR})

# Install/copy all JSON files
set(JSONCFG_ALL_FILE_PREFIXES "navit;navit_layout_car_modern;navit_vehicleprofiles")
set(JSON_FILES "")
foreach(JSONFILE_PREFIX ${JSONCFG_ALL_FILE_PREFIXES})
    list(APPEND JSON_FILES ${CMAKE_CURRENT_SOURCE_DIR}/config/${JSONFILE_PREFIX}.json)
    install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/config/${JSONFILE_PREFIX}.json DESTINATION ${SHARE_DIR})
endforeach()
add_custom_target(navit_config_json ALL COMMAND ${CMAKE_COMMAND} -E copy ${JSON_FILES} ${CMAKE_BINARY_DIR})

target_link_libraries(graphics_qt PRIVATE navit_core)
target_link_libraries(map_binfile PRIVATE navit_core)
target_link_libraries(map_textfile PRIVATE navit_core)
target_link_libraries(vehicle_demo navit_core)
if(NAVIT_ENABLE_TRAFFIC)
    target_link_libraries(traffic_mock PRIVATE navit_core)
endif()

navit_create_plugins_target()

qt_add_resources(NAVIT_QRC "navit.qrc")

add_executable(navit_app start_real.cpp ${NAVIT_QRC})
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
