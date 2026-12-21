if(NOT TARGET Qt6::Test)
    find_package(Qt6 REQUIRED COMPONENTS Test)
endif()

function(navit_add_test TEST_NAME)
    add_executable(${TEST_NAME} ${ARGN})
    target_link_libraries(${TEST_NAME} PRIVATE navit_core Qt6::Test Qt6::Core Qt6::Gui PkgConfig::GMODULE
                                               PkgConfig::GLIB2)
    if(LIBLZMA_FOUND)
        target_link_libraries(${TEST_NAME} PRIVATE ${LIBLZMA_LIBRARIES})
        target_include_directories(${TEST_NAME} PRIVATE ${LIBLZMA_INCLUDE_DIRS})
    endif()
    target_include_directories(${TEST_NAME} PRIVATE ${CMAKE_SOURCE_DIR}/navit ${CMAKE_SOURCE_DIR}/navit/includes)
    target_compile_definitions(
        ${TEST_NAME}
        PRIVATE NAVIT_TEST_CONFIG_DIR="${CMAKE_SOURCE_DIR}/navit/config"
                NAVIT_TEST_ICONS_DIR="${CMAKE_SOURCE_DIR}/navit/icons"
                NAVIT_TEST_DATA_DIR="${CMAKE_SOURCE_DIR}/tests/data"
                NAVIT_TEST_BIN_DIR="${CMAKE_BINARY_DIR}"
                NAVIT_TEST_PLUGINS_DIR="${CMAKE_BINARY_DIR}/navit")
    add_test(NAME ${TEST_NAME} COMMAND $<TARGET_FILE:${TEST_NAME}>)
    if(WIN32)
        set_tests_properties(${TEST_NAME} PROPERTIES ENVIRONMENT_MODIFICATION
                                                     "PATH=path_list_prepend:$<TARGET_FILE_DIR:navit_core>")
    endif()
endfunction()

navit_add_test(test_graphics_polygons testGraphicsPolygons.cpp)
navit_add_test(test_config_loader testConfigLoader.cpp)
navit_add_test(test_displaylist testDisplayList.cpp)
navit_add_test(test_coord testCoord.cpp)
navit_add_test(test_core_thread testCoreThread.cpp)
navit_add_test(test_logging testLogging.cpp)
navit_add_test(test_transform testTransform.cpp)

if(TARGET graphics_qt AND TARGET map_textfile)
    navit_add_test(test_graphics_qt testGraphicsQt.cpp)
    target_link_libraries(test_graphics_qt PRIVATE graphics_qt Qt6::Quick Qt6::Svg)
    add_dependencies(test_graphics_qt map_textfile)
    target_compile_definitions(test_graphics_qt PRIVATE NAVIT_TEST_GRAPHICS_PLUGIN="$<TARGET_FILE:graphics_qt>"
                                                        NAVIT_TEST_TEXTFILE_PLUGIN="$<TARGET_FILE:map_textfile>")
endif()

if(TARGET graphics_qt
   AND TARGET map_textfile
   AND TARGET Qt6::Quick3D)
    navit_add_test(test_renderer3d testRenderer3d.cpp)
    target_link_libraries(test_renderer3d PRIVATE graphics_qt Qt6::Quick Qt6::Quick3D Qt6::Svg)
    add_dependencies(test_renderer3d map_textfile)
    target_compile_definitions(test_renderer3d PRIVATE NAVIT_TEST_GRAPHICS_PLUGIN="$<TARGET_FILE:graphics_qt>"
                                                       NAVIT_TEST_TEXTFILE_PLUGIN="$<TARGET_FILE:map_textfile>")
endif()
