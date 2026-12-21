# Find includes in corresponding build directories
set(CMAKE_INCLUDE_CURRENT_DIR ON)
# Instruct CMake to run moc automatically when needed.
set(CMAKE_AUTOMOC ON)
# Instruct CMake to build QRC if needed
set(CMAKE_AUTORCC ON)

# initialize QML and QWIDGET usage to not use
set(QML 0)
set(QWIDGET 0)

qt_add_resources(QT_QRC "graphics_qt.qrc")
qt_add_resources(GUI_QT_QML_QRC "gui/gui_qt_qml.qrc")

add_library(
    graphics_qt SHARED
    graphics_qt.cpp
    event_qt.cpp
    qtgraphicsworker.cpp
    navitinstance.h
    gui/gui_qt_qml.cpp
    gui/navitpoimodel.cpp
    gui/navitrecentsmodel.cpp
    gui/navitfavouritesmodel.cpp
    gui/navitsearchmodel.cpp
    gui/navithelper.cpp
    gui/navitroute.cpp
    gui/navitlayoutsmodel.cpp
    gui/navitlayersmodel.cpp
    gui/navitvehiclesmodel.cpp
    gui/navitmapsmodel.cpp
    QNavitQuick_2.cpp
    ${GUI_QT_QML_QRC}
    ${QT_QRC})

# The map drawn with Qt Quick 3D, NavitMap is used if it isn't available
set(NAVIT_RENDERER3D_QML_FILES "")
set(NAVIT_RENDERER3D_SHADERS "")
if(TARGET Qt6::Quick3D)
    target_sources(
        graphics_qt
        PRIVATE ../renderer3d/core_callbacks.cpp
                ../renderer3d/label_overlay_controller.cpp
                ../renderer3d/map_camera.cpp
                ../renderer3d/map_camera_controller.cpp
                ../renderer3d/map_style.cpp
                ../renderer3d/map_tile_manager.cpp
                ../renderer3d/mesh_buffer.cpp
                ../renderer3d/mesh_geometry.cpp
                ../renderer3d/route_geometry.cpp
                ../renderer3d/tile_builder.cpp
                ../renderer3d/tile_selection.cpp
                ../renderer3d/vehicle_marker_geometry.cpp)
    target_include_directories(graphics_qt PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_definitions(graphics_qt PUBLIC HAVE_QUICK3D=1)
    set(NAVIT_RENDERER3D_QML_FILES LabelOverlay.qml MapView3D.qml)
    foreach(SHADER map.vert map.frag route.vert route.frag)
        set(SHADER_PATH "../renderer3d/shaders/${SHADER}")
        set_source_files_properties("${SHADER_PATH}" PROPERTIES QT_RESOURCE_ALIAS "shaders/${SHADER}")
        list(APPEND NAVIT_RENDERER3D_SHADERS "${SHADER_PATH}")
    endforeach()
endif()

target_link_libraries(graphics_qt PRIVATE PkgConfig::GMODULE PkgConfig::GLIB2 Qt6::Core Qt6::Gui Qt6::Quick Qt6::Svg)
if(TARGET Qt6::Quick3D)
    target_link_libraries(graphics_qt PRIVATE Qt6::Quick3D)
endif()

target_include_directories(graphics_qt PRIVATE ${CMAKE_SOURCE_DIR}/navit ${CMAKE_SOURCE_DIR}/navit/includes)
target_compile_definitions(graphics_qt PRIVATE MODULE=graphics_qt)
if(MINGW)
    # plugin_init is marked for export, which would hide everything else from the tests
    target_link_options(graphics_qt PRIVATE -Wl,--export-all-symbols)
endif()

set(NAVIT_GUI_QML_FILES
    DestinationBar.qml
    DestinationDetailsBar.qml
    Instructions.qml
    MainLayout.qml
    MapControls.qml
    MapNavigationBar.qml
    MapPinpointPopup.qml
    MenuDrawer.qml
    POIs.qml
    SearchDrawer.qml
    SearchDrawerBreadcrumbs.qml
    SearchDrawerContextMenu.qml
    SearchDrawerFavouritesList.qml
    SearchDrawerMain.qml
    SearchDrawerRecentsList.qml
    SearchDrawerSearchResults.qml
    SpeedGauge.qml
    icons.js
    ${NAVIT_RENDERER3D_QML_FILES})

set(NAVIT_GUI_QML_PATHS "")
foreach(QML_FILE ${NAVIT_GUI_QML_FILES})
    set(QML_PATH "gui/NavitGUI/${QML_FILE}")
    set_source_files_properties("${QML_PATH}" PROPERTIES QT_RESOURCE_ALIAS "${QML_FILE}")
    list(APPEND NAVIT_GUI_QML_PATHS "${QML_PATH}")
endforeach()

qt_add_qml_module(
    graphics_qt
    URI
    NavitGUI
    VERSION
    1.0
    RESOURCE_PREFIX
    /
    OUTPUT_DIRECTORY
    "${CMAKE_BINARY_DIR}/NavitGUI"
    NO_PLUGIN
    QML_FILES
    ${NAVIT_GUI_QML_PATHS}
    RESOURCES
    ${NAVIT_RENDERER3D_SHADERS})

target_compile_definitions(graphics_qt PRIVATE USE_QML=${QML} USE_QWIDGET=${QWIDGET})
