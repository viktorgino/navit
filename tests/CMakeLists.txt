# testing binary
add_executable(test_graphics_polygons testGraphicsPolygons.cpp)
target_link_libraries(test_graphics_polygons PRIVATE navit_core Qt5::Core Qt5::Gui PkgConfig::GMODULE PkgConfig::GLIB2)
if(LIBLZMA_FOUND)
    target_link_libraries(test_graphics_polygons PRIVATE ${LIBLZMA_LIBRARIES})
    target_include_directories(test_graphics_polygons PRIVATE ${LIBLZMA_INCLUDE_DIRS})
endif()

target_include_directories(test_graphics_polygons PRIVATE ${CMAKE_SOURCE_DIR}/navit ${CMAKE_SOURCE_DIR}/navit/includes)
target_compile_definitions(test_graphics_polygons PRIVATE NAVIT_TEST_CONFIG_DIR="${CMAKE_SOURCE_DIR}/navit/config"
                                                          NAVIT_TEST_ICONS_DIR="${CMAKE_SOURCE_DIR}/navit/icons")

add_test(NAME test_graphics_polygons COMMAND $<TARGET_FILE:test_graphics_polygons>)
if(WIN32)
    set_tests_properties(test_graphics_polygons PROPERTIES ENVIRONMENT_MODIFICATION
                                                           "PATH=path_list_prepend:$<TARGET_FILE_DIR:navit_core>")
endif()
