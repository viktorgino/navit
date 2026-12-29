if(NOT TARGET Qt6::Test)
    find_package(Qt6 REQUIRED COMPONENTS Test)
endif()

# Run a test executable, the rest are its arguments
function(navit_add_test_run RUN_NAME TARGET_NAME)
    add_test(NAME ${RUN_NAME} COMMAND $<TARGET_FILE:${TARGET_NAME}> ${ARGN})
    # Otherwise the results are only shown to debuggers on Windows
    set_tests_properties(${RUN_NAME} PROPERTIES ENVIRONMENT "QT_FORCE_STDERR_LOGGING=1")
    if(WIN32)
        set_tests_properties(${RUN_NAME} PROPERTIES ENVIRONMENT_MODIFICATION
                                                    "PATH=path_list_prepend:$<TARGET_FILE_DIR:navit_core>")
    endif()
endfunction()

function(navit_add_test_executable TEST_NAME)
    add_executable(${TEST_NAME} ${ARGN})
    target_link_libraries(${TEST_NAME} PRIVATE navit_plugins navit_core Qt6::Test Qt6::Core Qt6::Gui)
    if(LIBLZMA_FOUND)
        target_link_libraries(${TEST_NAME} PRIVATE ${LIBLZMA_LIBRARIES})
        target_include_directories(${TEST_NAME} PRIVATE ${LIBLZMA_INCLUDE_DIRS})
    endif()
    target_include_directories(${TEST_NAME} PRIVATE ${CMAKE_SOURCE_DIR}/navit ${CMAKE_SOURCE_DIR}/navit/includes)
    target_compile_definitions(
        ${TEST_NAME}
        PRIVATE $<$<BOOL:${NAVIT_STATIC_PLUGINS}>:NAVIT_TEST_STATIC_PLUGINS=1>
                NAVIT_TEST_CONFIG_DIR="${CMAKE_SOURCE_DIR}/navit/config"
                NAVIT_TEST_ICONS_DIR="${CMAKE_SOURCE_DIR}/navit/icons"
                NAVIT_TEST_DATA_DIR="${CMAKE_SOURCE_DIR}/tests/data")
endfunction()

function(navit_add_test TEST_NAME)
    navit_add_test_executable(${TEST_NAME} ${ARGN})
    navit_add_test_run(${TEST_NAME} ${TEST_NAME})
endfunction()

# Run a test executable several times at the same time, each run has another part of its functions. See test_parts.h
function(navit_add_test_parts TEST_NAME COUNT)
    foreach(PART RANGE 1 ${COUNT})
        navit_add_test_run(${TEST_NAME}_${PART} ${TEST_NAME} --part ${PART}/${COUNT})
    endforeach()
endfunction()

navit_add_test(test_graphics_polygons testGraphicsPolygons.cpp)
navit_add_test(test_bookmarks testBookmarks.cpp)
navit_add_test(test_config_loader testConfigLoader.cpp)
navit_add_test(test_displaylist testDisplayList.cpp)
navit_add_test(test_coord testCoord.cpp)
navit_add_test(test_core_thread testCoreThread.cpp)
navit_add_test(test_logging testLogging.cpp)
navit_add_test(test_map testMap.cpp)
navit_add_test(test_map_collection testMapCollection.cpp)
navit_add_test(test_map_swapper testMapSwapper.cpp ../navit/map/pmtiles/tile_address.cpp)
target_link_libraries(test_map_swapper PRIVATE ZLIB::ZLIB)
navit_add_test(test_map_ground testMapGround.cpp)
navit_add_test(test_sea_merger testSeaMerger.cpp)
navit_add_test(test_map_dump testMapDump.cpp)
navit_add_test(test_map_drivers testMapDrivers.cpp ../navit/map/pmtiles/tile_address.cpp)
target_link_libraries(test_map_drivers PRIVATE ZLIB::ZLIB)
navit_add_test(test_pmtiles testPmtiles.cpp ../navit/map/pmtiles/tile_address.cpp ../navit/map/pmtiles/vector_tile.cpp)
target_link_libraries(test_pmtiles PRIVATE ZLIB::ZLIB)
navit_add_test(test_region_package testRegionPackage.cpp ../navit/map/pmtiles/tile_address.cpp)
target_link_libraries(test_region_package PRIVATE ZLIB::ZLIB)
navit_add_test(test_search testSearch.cpp)
navit_add_test(test_address testAddress.cpp)
navit_add_test(test_coordinate_text testCoordinateText.cpp)
navit_add_test(test_open_links testOpenLinks.cpp)
target_link_libraries(test_open_links PRIVATE Qt6::Network)
navit_add_test(test_tour_file testTourFile.cpp zip_writer.h)
target_link_libraries(test_tour_file PRIVATE ZLIB::ZLIB)
navit_add_test(test_opening_hours testOpeningHours.cpp benchmark/allocations.cpp)
navit_add_test(test_place_index testPlaceIndex.cpp)
navit_add_test(test_place_search testPlaceSearch.cpp)
navit_add_test(test_poi_search testPoiSearch.cpp)
navit_add_test(test_query_parser testQueryParser.cpp)
navit_add_test(test_search_ranking testSearchRanking.cpp)
navit_add_test(test_search_words testSearchWords.cpp)
navit_add_test(test_step_search testStepSearch.cpp)
navit_add_test(test_street_houses testStreetHouses.cpp)
navit_add_test(test_text_search testTextSearch.cpp)
# If it is started in the build folder it finds the words there
add_dependencies(test_text_search navit_search_words)
add_dependencies(test_step_search navit_search_words)
navit_add_test(test_text_normaliser testTextNormaliser.cpp)
navit_add_test(test_vocabulary testVocabulary.cpp)
navit_add_test(test_plugins testPlugins.cpp)
navit_add_test(test_transform testTransform.cpp)
navit_add_test(test_tracking testTracking.cpp)
navit_add_test(test_routing testRouting.cpp)
navit_add_test(test_routing_backend testRoutingBackend.cpp)
navit_add_test(test_route_following testRouteFollowing.cpp)
navit_add_test(test_given_way testGivenWay.cpp)
navit_add_test(test_route_options testRouteOptions.cpp)
navit_add_test(test_performance testPerformance.cpp)
navit_add_test(test_route_alternatives testRouteAlternatives.cpp)
navit_add_test(test_unconnected_streets testUnconnectedStreets.cpp)
navit_add_test(test_lane_guidance testLaneGuidance.cpp)
navit_add_test(test_maneuvers testManeuvers.cpp)
navit_add_test(test_route_lanes testRouteLanes.cpp)
navit_add_test(test_route_signs testRouteSigns.cpp)
navit_add_test(test_road_signs testRoadSigns.cpp)
navit_add_test(test_navigation testNavigation.cpp benchmark/allocations.cpp)
navit_add_test(test_map_matching testMapMatching.cpp benchmark/allocations.cpp)
# A program that takes the place of a voice, so that nothing can be heard
add_executable(test_speech_engine speechEngine.cpp)
target_link_libraries(test_speech_engine PRIVATE Qt6::Core)
navit_add_test(test_speech testSpeech.cpp)
target_compile_definitions(test_speech PRIVATE NAVIT_TEST_SPEECH_ENGINE="$<TARGET_FILE:test_speech_engine>")
add_dependencies(test_speech test_speech_engine)
if(TARGET Qt6::TextToSpeech)
    # The engine for QTextToSpeech in late_speech_engine.h is a plugin that is part of the test
    target_sources(test_speech PRIVATE late_speech_engine.h)
    target_link_libraries(test_speech PRIVATE Qt6::TextToSpeech)
    target_compile_definitions(test_speech PRIVATE NAVIT_HAVE_QT_TTS=1 QT_STATICPLUGIN=1)
endif()
navit_add_test(test_driver_alerts testDriverAlerts.cpp benchmark/allocations.cpp)
navit_add_test(test_driving_monitor testDrivingMonitor.cpp)
navit_add_test(test_speed_monitor testSpeedMonitor.cpp)
navit_add_test(test_paused_trip testPausedTrip.cpp)
navit_add_test(test_stop_position testStopPosition.cpp)
navit_add_test(test_along_route testAlongRoute.cpp)
navit_add_test(test_utilities testUtilities.cpp)
navit_add_test(test_vehicles testVehicles.cpp)
target_link_libraries(test_vehicles PRIVATE Qt6::Network)
if(TARGET Qt6::Positioning)
    target_sources(test_vehicles PRIVATE testPositionSource.h)
    target_link_libraries(test_vehicles PRIVATE Qt6::Positioning)
    target_compile_definitions(test_vehicles PRIVATE HAVE_POSITIONING=1)
endif()
navit_add_test(test_vehicle_profiles testVehicleProfiles.cpp)

if(NAVIT_ENABLE_DOWNLOADS)
    navit_add_test_executable(test_downloader testDownloader.cpp file_server.h)
    navit_add_test_parts(test_downloader 3)
    target_link_libraries(test_downloader PRIVATE Qt6::Network)
    navit_add_test(test_link_lookup testLinkLookup.cpp file_server.h)
    target_link_libraries(test_link_lookup PRIVATE Qt6::Network)
endif()

if(NAVIT_USE_MAP_MANAGER)
    navit_add_test(test_map_catalog testMapCatalog.cpp published_package.h ../navit/map/pmtiles/tile_address.cpp)
    navit_add_test_executable(test_map_manager testMapManager.cpp map_program.h published_package.h
                              ../navit/map/pmtiles/tile_address.cpp)
    navit_add_test_parts(test_map_manager 6)
    navit_add_test(test_map_file testMapFile.cpp map_program.h published_package.h
                   ../navit/map/pmtiles/tile_address.cpp)
    navit_add_test(test_map_updates testMapUpdates.cpp map_program.h published_package.h
                   ../navit/map/pmtiles/tile_address.cpp)
    navit_add_test_executable(test_map_move testMapMove.cpp map_program.h published_package.h
                              ../navit/map/pmtiles/tile_address.cpp)
    navit_add_test_parts(test_map_move 3)
    navit_add_test(test_voice_package testVoicePackage.cpp tiny_voice.h)
    navit_add_test_executable(test_voice_manager testVoiceManager.cpp voice_fixture.h
                              ../navit/map/pmtiles/tile_address.cpp)
    navit_add_test_parts(test_voice_manager 3)
    target_compile_definitions(test_voice_manager PRIVATE NAVIT_TEST_SPEECH_ENGINE="$<TARGET_FILE:test_speech_engine>")
    add_dependencies(test_voice_manager test_speech_engine)
    # The tool that makes the packages, for whoever has Python
    find_package(Python3 3.9 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME test_voice_tool COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/testVoiceTool.py)
        target_compile_definitions(
            test_voice_package PRIVATE NAVIT_TEST_PYTHON="${Python3_EXECUTABLE}"
                                       NAVIT_TEST_VOICE_TOOL="${CMAKE_SOURCE_DIR}/contrib/speech/voice_package.py")
    endif()
    if(NAVIT_STATIC_PLUGINS)
        # Most of their packages have no real index and no real routes, the plugins for them would refuse the packages
        foreach(TEST_NAME test_map_manager test_map_file test_map_updates test_map_move)
            get_target_property(LIBRARIES ${TEST_NAME} LINK_LIBRARIES)
            list(REMOVE_ITEM LIBRARIES navit_plugins)
            set_target_properties(${TEST_NAME} PROPERTIES LINK_LIBRARIES "${LIBRARIES}")
            target_link_libraries(${TEST_NAME} PRIVATE map_binfile map_textfile map_pmtiles)
        endforeach()
    endif()
    foreach(TEST_NAME test_map_catalog test_map_manager test_map_file test_map_updates test_map_move test_voice_manager)
        target_link_libraries(${TEST_NAME} PRIVATE Qt6::Network ZLIB::ZLIB)
        target_include_directories(${TEST_NAME} SYSTEM PRIVATE ${NAVIT_ZSTD_INCLUDE_DIR})
    endforeach()
    if(NAVIT_ENABLE_PACKAGE_SEARCH)
        # To make an index, the one of Navit is in the plugin
        target_link_libraries(test_map_manager PRIVATE navit_sqlite)
        target_compile_definitions(test_map_manager PRIVATE NAVIT_ENABLE_PACKAGE_SEARCH)
    endif()
endif()

if(NAVIT_ENABLE_TRAFFIC)
    navit_add_test(test_traffic testTraffic.cpp)
endif()

if(NAVIT_ENABLE_VALHALLA)
    navit_add_test(test_valhalla testValhalla.cpp)
    navit_add_test(test_package_routing testPackageRouting.cpp ../navit/map/pmtiles/tile_address.cpp)
    navit_add_test(test_package_options testPackageOptions.cpp ../navit/map/pmtiles/tile_address.cpp)
    navit_add_test(test_package_hours testPackageHours.cpp ../navit/map/pmtiles/tile_address.cpp)
    navit_add_test(test_first_route testFirstRoute.cpp ../navit/map/pmtiles/tile_address.cpp)
    # Without the plugins, they have the engine too if they are static
    add_executable(test_route_engine testRouteEngine.cpp)
    target_link_libraries(test_route_engine PRIVATE routing_valhalla_engine navit_valhalla Qt6::Test Qt6::Core)
    target_include_directories(test_route_engine PRIVATE ${CMAKE_SOURCE_DIR}/navit/routing/valhalla)
    target_compile_definitions(test_route_engine PRIVATE NAVIT_TEST_DATA_DIR="${CMAKE_SOURCE_DIR}/tests/data")
    navit_add_test_run(test_route_engine test_route_engine)
    add_executable(test_driving_costs testDrivingCosts.cpp)
    target_link_libraries(test_driving_costs PRIVATE routing_valhalla_engine navit_valhalla Qt6::Test Qt6::Core)
    target_include_directories(test_driving_costs PRIVATE ${CMAKE_SOURCE_DIR}/navit/routing/valhalla)
    navit_add_test_run(test_driving_costs test_driving_costs)
    add_executable(test_road_hours testRoadHours.cpp)
    target_link_libraries(test_road_hours PRIVATE routing_valhalla_engine navit_valhalla Qt6::Test Qt6::Core)
    target_include_directories(test_road_hours PRIVATE ${CMAKE_SOURCE_DIR}/navit/routing/valhalla)
    target_compile_definitions(test_road_hours PRIVATE NAVIT_TEST_DATA_DIR="${CMAKE_SOURCE_DIR}/tests/data")
    navit_add_test_run(test_road_hours test_road_hours)
    add_executable(test_street_tiles testStreetTiles.cpp)
    target_link_libraries(test_street_tiles PRIVATE routing_valhalla_engine navit_valhalla Qt6::Test Qt6::Core)
    target_include_directories(test_street_tiles PRIVATE ${CMAKE_SOURCE_DIR}/navit
                                                         ${CMAKE_SOURCE_DIR}/navit/routing/valhalla)
    target_compile_definitions(test_street_tiles PRIVATE NAVIT_TEST_DATA_DIR="${CMAKE_SOURCE_DIR}/tests/data")
    navit_add_test_run(test_street_tiles test_street_tiles)
    navit_add_test(test_street_driver testStreetDriver.cpp ../navit/map/pmtiles/tile_address.cpp)
    # Protozero is partly under the Apache License 2.0, and Navit can't be combined with that. The library is checked
    # after it was built, this checks the files of Navit.
    add_test(NAME test_valhalla_headers
             COMMAND ${CMAKE_COMMAND} -DBUILD=${CMAKE_BINARY_DIR} -DNINJA=${CMAKE_MAKE_PROGRAM} -P
                     ${CMAKE_SOURCE_DIR}/cmake/valhalla/check_headers.cmake)
    add_test(
        NAME test_valhalla_headers_check
        COMMAND
            ${CMAKE_COMMAND} -DSCRIPT=${CMAKE_SOURCE_DIR}/cmake/valhalla/check_headers.cmake
            -DFOLDER=${CMAKE_CURRENT_BINARY_DIR}/valhalla_headers -P
            ${CMAKE_CURRENT_SOURCE_DIR}/checkValhallaHeaders.cmake)
endif()

if(NAVIT_ENABLE_PACKAGE_SEARCH)
    target_compile_definitions(test_plugins PRIVATE NAVIT_ENABLE_PACKAGE_SEARCH)
    # Without the plugins, they have the same classes if they are static
    add_executable(test_safe_database testSafeDatabase.cpp search_file.h)
    add_executable(test_house_list testHouseList.cpp search_file.h)
    add_executable(test_package_index testPackageIndex.cpp search_file.h ../navit/map/pmtiles/tile_address.cpp)
    target_link_libraries(test_package_index PRIVATE ZLIB::ZLIB)
    foreach(TEST_NAME test_safe_database test_house_list test_package_index)
        target_link_libraries(${TEST_NAME} PRIVATE map_package_index navit_core Qt6::Test Qt6::Core)
        target_compile_definitions(${TEST_NAME} PRIVATE NAVIT_TEST_DATA_DIR="${CMAKE_SOURCE_DIR}/tests/data")
        navit_add_test_run(${TEST_NAME} ${TEST_NAME})
    endforeach()
    # Measures how good the search is, see docs/development/building.rst. It needs a real package, so it is no test.
    add_executable(navit_search_quality benchmark/search_quality.cpp slow_disk.h)
    target_link_libraries(navit_search_quality PRIVATE map_package_index navit_core Qt6::Core)
    target_include_directories(navit_search_quality PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    add_dependencies(navit_search_quality navit_search_words)
    if(WIN32)
        target_link_libraries(navit_search_quality PRIVATE psapi)
    endif()
    if(NOT NAVIT_STATIC_PLUGINS)
        target_compile_definitions(test_package_index PRIVATE NAVIT_TEST_PLUGIN)
        add_dependencies(test_package_index navit_plugins)
        add_library(search_module MODULE searchModule.cpp)
        target_link_libraries(search_module PRIVATE map_package_index navit_core Qt6::Core)
        target_compile_definitions(test_safe_database PRIVATE NAVIT_TEST_SEARCH_MODULE="$<TARGET_FILE:search_module>")
        add_dependencies(test_safe_database search_module)
    endif()
endif()

navit_add_test(test_file testFile.cpp)
target_link_libraries(test_file PRIVATE ZLIB::ZLIB)

if(TARGET translations)
    navit_add_test(test_translations testTranslations.cpp)
    target_compile_definitions(test_translations PRIVATE NAVIT_TEST_LOCALE_DIR="${CMAKE_BINARY_DIR}/locale")
    add_dependencies(test_translations translations)
    navit_add_test(test_prompts testPrompts.cpp)
    target_compile_definitions(test_prompts PRIVATE NAVIT_TEST_LOCALE_DIR="${CMAKE_BINARY_DIR}/locale")
    add_dependencies(test_prompts translations)
    target_compile_definitions(test_navigation PRIVATE NAVIT_TEST_LOCALE_DIR="${CMAKE_BINARY_DIR}/locale")
    add_dependencies(test_navigation translations)
    navit_add_test(test_place_texts testPlaceTexts.cpp)
    target_compile_definitions(test_place_texts PRIVATE NAVIT_TEST_LOCALE_DIR="${CMAKE_BINARY_DIR}/locale")
    add_dependencies(test_place_texts translations)
    navit_add_test(test_place_details testPlaceDetails.cpp)
    target_compile_definitions(test_place_details PRIVATE NAVIT_TEST_LOCALE_DIR="${CMAKE_BINARY_DIR}/locale")
    add_dependencies(test_place_details translations)
    navit_add_test(test_shown_text testShownText.cpp)
    target_compile_definitions(test_shown_text PRIVATE NAVIT_TEST_LOCALE_DIR="${CMAKE_BINARY_DIR}/locale")
    add_dependencies(test_shown_text translations)
    navit_add_test(test_opening_texts testOpeningTexts.cpp)
    target_compile_definitions(test_opening_texts PRIVATE NAVIT_TEST_LOCALE_DIR="${CMAKE_BINARY_DIR}/locale")
    add_dependencies(test_opening_texts translations)
endif()

if(TARGET graphics_qt)
    navit_add_test(test_graphics_qt testGraphicsQt.cpp ../navit/map/pmtiles/tile_address.cpp)
    target_link_libraries(test_graphics_qt PRIVATE graphics_qt Qt6::Quick Qt6::Svg)
    navit_add_test(test_place_pins testPlacePins.cpp)
    target_link_libraries(test_place_pins PRIVATE graphics_qt Qt6::Qml Qt6::Quick Qt6::Svg)
    # On screens with more pixels, also with parts of them
    foreach(FACTOR 1.2 2)
        navit_add_test_run(test_place_pins_${FACTOR}x test_place_pins symbolsOnTheMap)
        set_property(
            TEST test_place_pins_${FACTOR}x
            APPEND
            PROPERTY ENVIRONMENT "QT_SCALE_FACTOR=${FACTOR}")
    endforeach()
    navit_add_test(test_keyboard_layout testKeyboardLayout.cpp)
    target_link_libraries(test_keyboard_layout PRIVATE graphics_qt Qt6::Quick)
    navit_add_test(test_return_timer testReturnTimer.cpp)
    target_link_libraries(test_return_timer PRIVATE graphics_qt Qt6::Quick)
endif()

if(TARGET graphics_qt)
    # The whole program, with the main window
    navit_add_test_executable(test_gui testGui.cpp testMapPlugin.h ../navit/navit.qrc)
    navit_add_test_parts(test_gui 3)
    set_target_properties(test_gui PROPERTIES AUTORCC ON)
    target_link_libraries(test_gui PRIVATE graphics_qt Qt6::Network Qt6::Qml Qt6::Quick Qt6::Svg)
    # The rows of the one search field, with an invented search
    if(TARGET translations)
        navit_add_test(test_results_model testResultsModel.cpp ../navit/navit.qrc)
        set_target_properties(test_results_model PROPERTIES AUTORCC ON)
        target_link_libraries(test_results_model PRIVATE graphics_qt Qt6::Qml Qt6::Quick Qt6::Svg)
        target_compile_definitions(test_results_model PRIVATE NAVIT_TEST_LOCALE_DIR="${CMAKE_BINARY_DIR}/locale")
        add_dependencies(test_results_model translations)
    endif()
    # Other maps for the whole program
    navit_add_test(test_map_swap testMapSwap.cpp testMapPlugin.h ../navit/map/pmtiles/tile_address.cpp
                   ../navit/navit.qrc)
    set_target_properties(test_map_swap PROPERTIES AUTORCC ON)
    target_link_libraries(test_map_swap PRIVATE graphics_qt Qt6::Qml Qt6::Quick Qt6::Svg ZLIB::ZLIB)
    # What the voice says while a vehicle of the program drives
    navit_add_test(test_voice_guidance testVoiceGuidance.cpp)
    target_link_libraries(test_voice_guidance PRIVATE graphics_qt Qt6::Qml)
    # The user interface of a driver
    navit_add_test_executable(test_driving testDriving.cpp ../navit/navit.qrc)
    navit_add_test_parts(test_driving 3)
    set_target_properties(test_driving PROPERTIES AUTORCC ON)
    target_link_libraries(test_driving PRIVATE graphics_qt Qt6::Qml Qt6::Quick Qt6::Svg)
    # One search field for packages, from the first letter to the route
    navit_add_test_executable(test_search_field testSearchField.cpp ../navit/navit.qrc)
    navit_add_test_parts(test_search_field 4)
    set_target_properties(test_search_field PROPERTIES AUTORCC ON)
    target_link_libraries(test_search_field PRIVATE graphics_qt Qt6::Qml Qt6::Quick Qt6::Svg)
    # Links to places, from outside and in the search field
    navit_add_test(test_link_gui testLinkGui.cpp file_server.h ../navit/navit.qrc)
    set_target_properties(test_link_gui PROPERTIES AUTORCC ON)
    target_link_libraries(test_link_gui PRIVATE graphics_qt Qt6::Network Qt6::Qml Qt6::Quick Qt6::Svg)
    navit_add_test(test_tour_gui testTourGui.cpp ../navit/navit.qrc)
    set_target_properties(test_tour_gui PROPERTIES AUTORCC ON)
    target_link_libraries(test_tour_gui PRIVATE graphics_qt Qt6::Qml Qt6::Quick Qt6::Svg)
    # The places along the route, up to the stop
    navit_add_test(test_along_route_gui testAlongRouteGui.cpp ../navit/navit.qrc)
    set_target_properties(test_along_route_gui PROPERTIES AUTORCC ON)
    target_link_libraries(test_along_route_gui PRIVATE graphics_qt Qt6::Qml Qt6::Quick Qt6::Svg)
    # A vehicle without a position in a tunnel, also if that is switched off
    navit_add_test_executable(test_tunnel_gui testTunnelGui.cpp ../navit/navit.qrc)
    navit_add_test_run(test_tunnel_gui test_tunnel_gui)
    navit_add_test_run(test_tunnel_gui_off test_tunnel_gui --off)
    set_target_properties(test_tunnel_gui PROPERTIES AUTORCC ON)
    target_link_libraries(test_tunnel_gui PRIVATE graphics_qt Qt6::Qml Qt6::Quick Qt6::Svg)
    # The whole program on roads with something that the driver should know in time
    navit_add_test(test_alert_gui testAlertGui.cpp ../navit/navit.qrc)
    set_target_properties(test_alert_gui PROPERTIES AUTORCC ON)
    target_link_libraries(test_alert_gui PRIVATE graphics_qt Qt6::Qml Qt6::Quick Qt6::Svg)
    # The view for a second screen, also while that is plugged in and out
    navit_add_test_executable(test_cluster testCluster.cpp ../navit/navit.qrc)
    navit_add_test_parts(test_cluster 2)
    set_target_properties(test_cluster PROPERTIES AUTORCC ON)
    target_link_libraries(test_cluster PRIVATE graphics_qt Qt6::Qml Qt6::Quick Qt6::Svg)
    if(TARGET translations)
        target_compile_definitions(test_cluster PRIVATE NAVIT_TEST_LOCALE_DIR="${CMAKE_BINARY_DIR}/locale")
        add_dependencies(test_cluster translations)
        navit_add_test_run(test_cluster_mirrored test_cluster sizes)
        set_property(
            TEST test_cluster_mirrored
            APPEND
            PROPERTY ENVIRONMENT "NAVIT_TEST_LANGUAGE=ckb")
    endif()
    if(TARGET Qt6::GuiPrivate)
        target_link_libraries(test_cluster PRIVATE Qt6::GuiPrivate)
        target_compile_definitions(test_cluster PRIVATE NAVIT_TEST_SCREENS=1)
    endif()
    # Everything without a touch, with a knob or with a keyboard
    navit_add_test(test_key_mapping testKeyMapping.cpp)
    target_link_libraries(test_key_mapping PRIVATE graphics_qt Qt6::Quick)
    navit_add_test_executable(test_keys testKeys.cpp ../navit/navit.qrc)
    navit_add_test_parts(test_keys 4)
    set_target_properties(test_keys PROPERTIES AUTORCC ON)
    target_link_libraries(test_keys PRIVATE graphics_qt Qt6::Qml Qt6::Quick Qt6::Svg)
    # The keys on the screen, for devices without a keyboard
    navit_add_test_executable(test_keyboard testKeyboard.cpp ../navit/navit.qrc)
    navit_add_test_parts(test_keyboard 3)
    set_target_properties(test_keyboard PROPERTIES AUTORCC ON)
    target_link_libraries(test_keyboard PRIVATE graphics_qt Qt6::Qml Qt6::Quick Qt6::Svg)
    if(TARGET translations)
        target_compile_definitions(test_keyboard PRIVATE NAVIT_TEST_LOCALE_DIR="${CMAKE_BINARY_DIR}/locale")
        add_dependencies(test_keyboard translations)
    endif()
    # The start page of the search with home and work
    navit_add_test_executable(test_home_and_work testHomeAndWork.cpp ../navit/navit.qrc)
    navit_add_test_parts(test_home_and_work 3)
    set_target_properties(test_home_and_work PROPERTIES AUTORCC ON)
    target_link_libraries(test_home_and_work PRIVATE graphics_qt Qt6::Qml Qt6::Quick Qt6::Svg)
    # The card of a place with its opening hours and so on
    navit_add_test_executable(test_house_numbers testHouseNumbers.cpp ../navit/navit.qrc)
    navit_add_test_parts(test_house_numbers 3)
    set_target_properties(test_house_numbers PROPERTIES AUTORCC ON)
    target_link_libraries(test_house_numbers PRIVATE graphics_qt Qt6::Qml Qt6::Quick Qt6::Svg)

    navit_add_test(test_place_card testPlaceCard.cpp ../navit/navit.qrc)
    set_target_properties(test_place_card PROPERTIES AUTORCC ON)
    target_link_libraries(test_place_card PRIVATE graphics_qt Qt6::Qml Qt6::Quick Qt6::Svg)
    if(TARGET translations)
        target_compile_definitions(test_place_card PRIVATE NAVIT_TEST_LOCALE_DIR="${CMAKE_BINARY_DIR}/locale")
        add_dependencies(test_place_card translations)
    endif()
    if(NAVIT_ENABLE_VALHALLA)
        # The sign and the lanes of a junction, from the map to the screen
        navit_add_test(test_junction_drive testJunctionDrive.cpp ../navit/map/pmtiles/tile_address.cpp
                       ../navit/navit.qrc)
        set_target_properties(test_junction_drive PROPERTIES AUTORCC ON)
        target_link_libraries(test_junction_drive PRIVATE graphics_qt Qt6::Qml Qt6::Quick Qt6::Svg ZLIB::ZLIB)
    endif()
    navit_add_test(test_trip_restart testTripRestart.cpp ../navit/navit.qrc)
    set_target_properties(test_trip_restart PROPERTIES AUTORCC ON)
    target_link_libraries(test_trip_restart PRIVATE graphics_qt Qt6::Qml Qt6::Quick Qt6::Svg)
    # All of its screens, saved as pictures if NAVIT_TEST_SCREENSHOTS is set
    navit_add_test_executable(test_screens testScreens.cpp ../navit/navit.qrc)
    navit_add_test_parts(test_screens 5)
    set_target_properties(test_screens PROPERTIES AUTORCC ON)
    target_link_libraries(test_screens PRIVATE graphics_qt Qt6::Qml Qt6::Quick Qt6::Svg)
    if(TARGET translations)
        target_compile_definitions(test_screens PRIVATE NAVIT_TEST_LOCALE_DIR="${CMAKE_BINARY_DIR}/locale")
        add_dependencies(test_screens translations)
        # Everything once more in a language that is written from right to left, on fewer screens and without the checks
        # that don't depend on the direction. GitHub stops a run after 300 s, and its debug builds need about 5 times as
        # long as an optimized one.
        foreach(PART RANGE 1 5)
            navit_add_test_run(test_screens_mirrored_${PART} test_screens --part ${PART}/5)
            set_property(
                TEST test_screens_mirrored_${PART}
                APPEND
                PROPERTY ENVIRONMENT "NAVIT_TEST_LANGUAGE=ckb")
        endforeach()
        navit_add_test_executable(test_right_to_left testRightToLeft.cpp ../navit/navit.qrc)
        navit_add_test_parts(test_right_to_left 2)
        set_target_properties(test_right_to_left PROPERTIES AUTORCC ON)
        target_link_libraries(test_right_to_left PRIVATE graphics_qt Qt6::Qml Qt6::Quick Qt6::Svg)
        target_compile_definitions(test_right_to_left PRIVATE NAVIT_TEST_LOCALE_DIR="${CMAKE_BINARY_DIR}/locale")
        add_dependencies(test_right_to_left translations)
    endif()
endif()

if(TARGET graphics_qt AND NAVIT_USE_MAP_MANAGER)
    # What the screen for maps shows, and the way from no map to the first one
    navit_add_test(test_regions_model testRegionsModel.cpp map_offer.h ../navit/map/pmtiles/tile_address.cpp)
    navit_add_test(test_voices_model testVoicesModel.cpp voice_fixture.h ../navit/map/pmtiles/tile_address.cpp)
    navit_add_test(test_first_map testFirstMap.cpp map_offer.h ../navit/map/pmtiles/tile_address.cpp ../navit/navit.qrc)
    set_target_properties(test_first_map PROPERTIES AUTORCC ON)
    target_sources(test_screens PRIVATE map_offer.h ../navit/map/pmtiles/tile_address.cpp)
    foreach(TEST_NAME test_regions_model test_voices_model test_first_map test_screens)
        target_link_libraries(${TEST_NAME} PRIVATE graphics_qt Qt6::Network Qt6::Qml Qt6::Quick Qt6::Svg ZLIB::ZLIB)
        target_include_directories(${TEST_NAME} SYSTEM PRIVATE ${NAVIT_ZSTD_INCLUDE_DIR})
    endforeach()
endif()

if(TARGET graphics_qt AND NAVIT_USE_GPU_RENDERER)
    navit_add_test(test_map_renderer testMapRenderer.cpp)
    target_link_libraries(test_map_renderer PRIVATE graphics_qt Qt6::GuiPrivate Qt6::Quick)
    navit_add_test(test_ground_pictures testGroundPictures.cpp ../navit/map/pmtiles/tile_address.cpp)
    target_link_libraries(test_ground_pictures PRIVATE graphics_qt Qt6::GuiPrivate Qt6::Quick ZLIB::ZLIB)

    navit_add_test(test_map_symbols testMapSymbols.cpp ../navit/navit.qrc)
    set_target_properties(test_map_symbols PROPERTIES AUTORCC ON)
    target_link_libraries(test_map_symbols PRIVATE graphics_qt Qt6::Qml Qt6::Quick Qt6::Svg)

    # It needs longer than all other tests together
    navit_add_test_executable(test_map_view testMapView.cpp)
    navit_add_test_parts(test_map_view 6)
    target_link_libraries(test_map_view PRIVATE graphics_qt Qt6::GuiPrivate Qt6::Quick Qt6::Svg)

    # Measures how long it takes to build the tiles of a map, see docs/development/building.rst. The test only checks
    # that it works.
    add_executable(navit_tile_times benchmark/tile_times.cpp)
    target_link_libraries(navit_tile_times PRIVATE navit_plugins navit_core graphics_qt Qt6::Quick)
    if(WIN32)
        target_link_libraries(navit_tile_times PRIVATE psapi)
    endif()
    target_include_directories(navit_tile_times PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/navit
                                                        ${CMAKE_SOURCE_DIR}/navit/includes)
    target_compile_definitions(navit_tile_times PRIVATE NAVIT_TEST_CONFIG_DIR="${CMAKE_SOURCE_DIR}/navit/config")
    add_test(NAME tile_times COMMAND navit_tile_times --map ${CMAKE_CURRENT_SOURCE_DIR}/data/search_test.bin --center
                                     48.1,11.5)
    if(WIN32)
        set_tests_properties(tile_times PROPERTIES ENVIRONMENT_MODIFICATION
                                                   "PATH=path_list_prepend:$<TARGET_FILE_DIR:navit_core>")
    endif()

    # Measures the graphics hardware, see docs/development/building.rst. The test only checks that it works.
    add_executable(navit_frame_times benchmark/drive_times.h benchmark/drive_times.cpp benchmark/frame_times.cpp)
    target_link_libraries(navit_frame_times PRIVATE navit_plugins navit_core graphics_qt Qt6::GuiPrivate Qt6::Quick
                                                    Qt6::Test)
    target_include_directories(navit_frame_times PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/navit
                                                         ${CMAKE_SOURCE_DIR}/navit/includes)
    target_compile_definitions(navit_frame_times PRIVATE NAVIT_TEST_CONFIG_DIR="${CMAKE_SOURCE_DIR}/navit/config")
    add_test(NAME frame_times COMMAND navit_frame_times --frames 2)
    add_test(NAME drive_times COMMAND navit_frame_times --drive town --seconds 1)
    set_tests_properties(frame_times drive_times PROPERTIES SKIP_RETURN_CODE 77)
    if(WIN32)
        set_tests_properties(frame_times drive_times PROPERTIES ENVIRONMENT_MODIFICATION
                                                                "PATH=path_list_prepend:$<TARGET_FILE_DIR:navit_core>")
    endif()
endif()

if(TARGET graphics_qt AND (NAVIT_USE_QUICK3D OR NAVIT_USE_GPU_RENDERER))
    navit_add_test(test_vehicle_motion testVehicleMotion.cpp)
    target_link_libraries(test_vehicle_motion PRIVATE graphics_qt)
    navit_add_test_executable(test_tunnel_drive testTunnelDrive.cpp)
    navit_add_test_parts(test_tunnel_drive 6)
    target_link_libraries(test_tunnel_drive PRIVATE graphics_qt)
    navit_add_test_executable(test_camera_director testCameraDirector.cpp)
    navit_add_test_parts(test_camera_director 4)
    target_link_libraries(test_camera_director PRIVATE graphics_qt)

    # The shape of buildings, without graphics hardware
    navit_add_test(test_buildings testBuildings.cpp)
    target_link_libraries(test_buildings PRIVATE graphics_qt)

    # The names and numbers along the streets, without graphics hardware
    navit_add_test_executable(test_street_labels testStreetLabels.cpp)
    navit_add_test_parts(test_street_labels 3)
    target_link_libraries(test_street_labels PRIVATE graphics_qt Qt6::Quick)

    # Areas of maps that consist of tiles, in both renderers
    navit_add_test(test_cut_areas testCutAreas.cpp ../navit/map/pmtiles/tile_address.cpp)
    target_link_libraries(test_cut_areas PRIVATE graphics_qt Qt6::Quick ZLIB::ZLIB)

    # What both ways to draw the tiles have in common, and the views of the ones that are available
    navit_add_test(test_map_clock testMapClock.cpp)
    target_link_libraries(test_map_clock PRIVATE graphics_qt Qt6::Quick)
    navit_add_test(test_renderer3d testRenderer3d.cpp)
    target_link_libraries(test_renderer3d PRIVATE graphics_qt Qt6::Quick Qt6::Svg)
    if(NAVIT_USE_QUICK3D)
        target_link_libraries(test_renderer3d PRIVATE Qt6::Quick3D)
    endif()
    if(NAVIT_USE_GPU_RENDERER)
        target_link_libraries(test_renderer3d PRIVATE Qt6::GuiPrivate)
    endif()
endif()

# Counts how often a vehicle is on the right street, see docs/development/building.rst. The test only checks that it
# works.
add_executable(navit_matching_quality benchmark/matching_quality.cpp road_drive.h road_quality.h road_situations.h)
target_link_libraries(navit_matching_quality PRIVATE navit_plugins navit_core Qt6::Gui)
target_include_directories(navit_matching_quality PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/navit
                                                          ${CMAKE_SOURCE_DIR}/navit/includes)
target_compile_definitions(navit_matching_quality PRIVATE NAVIT_TEST_CONFIG_DIR="${CMAKE_SOURCE_DIR}/navit/config")
add_test(NAME matching_quality COMMAND navit_matching_quality --seeds 1 --only roundabout)
if(WIN32)
    set_tests_properties(matching_quality PROPERTIES ENVIRONMENT_MODIFICATION
                                                     "PATH=path_list_prepend:$<TARGET_FILE_DIR:navit_core>")
endif()

if(TARGET graphics_qt)
    # Measures how long something takes, see docs/development/building.rst. The test only checks that it works.
    add_executable(navit_benchmark benchmark/main.cpp benchmark/allocations.cpp benchmark/gps_fix.cpp
                                   benchmark/route.cpp)
    target_link_libraries(navit_benchmark PRIVATE navit_plugins navit_core graphics_qt Qt6::Gui Qt6::Quick)
    if(NAVIT_USE_GPU_RENDERER)
        target_link_libraries(navit_benchmark PRIVATE Qt6::GuiPrivate Qt6::Test)
    endif()
    target_include_directories(navit_benchmark PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/navit
                                                       ${CMAKE_SOURCE_DIR}/navit/includes)
    target_compile_definitions(navit_benchmark PRIVATE NAVIT_TEST_CONFIG_DIR="${CMAKE_SOURCE_DIR}/navit/config"
                                                       NAVIT_BENCHMARK_BUILD_TYPE="$<CONFIG>")
    add_test(NAME benchmark COMMAND navit_benchmark --quick --filter "/100$")
    if(WIN32)
        set_tests_properties(benchmark PROPERTIES ENVIRONMENT_MODIFICATION
                                                  "PATH=path_list_prepend:$<TARGET_FILE_DIR:navit_core>")
    endif()
endif()
