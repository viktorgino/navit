# Find includes in corresponding build directories
set(CMAKE_INCLUDE_CURRENT_DIR ON)
# Instruct CMake to run moc automatically when needed.
set(CMAKE_AUTOMOC ON)
# Instruct CMake to build QRC if needed
set(CMAKE_AUTORCC ON)

# initialize QML and QWIDGET usage to not use
set(QML 0)
set(QWIDGET 0)

qt_add_resources(GUI_QT_QML_QRC "gui/gui_qt_qml.qrc")

navit_add_plugin(
    graphics_qt
    GraphicsQtPlugin
    graphics_qt.cpp
    navitcontroller.h
    navitcontroller.cpp
    gui/entriesmodel.h
    gui/entriesmodel.cpp
    gui/clusterscreen.h
    gui/keymapping.h
    gui/keynavigator.h
    gui/clusterscreen.cpp
    gui/keymapping.cpp
    gui/keynavigator.cpp
    gui/externalprograms.h
    gui/externalprograms.cpp
    gui/buildingstate.h
    gui/buildingstate.cpp
    gui/drivingstate.h
    gui/drivingstate.cpp
    gui/icon.h
    gui/icon.cpp
    gui/keyboardlayout.h
    gui/keyboardlayout.cpp
    gui/linkcontroller.h
    gui/linkcontroller.cpp
    gui/mapscontroller.h
    gui/mapscontroller.cpp
    gui/navigationstate.h
    gui/navigationstate.cpp
    gui/navitfavouritesmodel.h
    gui/navithelper.cpp
    gui/minutetimer.h
    gui/navitalongmodel.h
    gui/navitalongmodel.cpp
    gui/navitalternativesmodel.h
    gui/navitalternativesmodel.cpp
    gui/navithousesmodel.h
    gui/navithousesmodel.cpp
    gui/navitoptionsmodel.h
    gui/navitoptionsmodel.cpp
    gui/navitplacesmodel.h
    gui/navitplacesmodel.cpp
    gui/navitpoimodel.h
    gui/navitpoimodel.cpp
    gui/navitrecentsmodel.h
    gui/navitregionsmodel.h
    gui/navitregionsmodel.cpp
    gui/navitvoicesmodel.h
    gui/navitvoicesmodel.cpp
    gui/navitresultsmodel.h
    gui/navitresultsmodel.cpp
    gui/navitsearchmodel.h
    gui/navitsearchmodel.cpp
    gui/onscreenkeyboard.h
    gui/onscreenkeyboard.cpp
    gui/performancestate.h
    gui/performancestate.cpp
    gui/pinimages.h
    gui/pinimages.cpp
    gui/placecategories.h
    gui/placecategories.cpp
    gui/placechoice.h
    gui/placecontroller.h
    gui/placecontroller.cpp
    gui/placeicons.h
    gui/placeicons.cpp
    gui/resultsfinder.h
    gui/returntimer.h
    gui/showntexts.h
    gui/returntimer.cpp
    gui/routecontroller.h
    gui/routecontroller.cpp
    gui/routeplanreader.h
    gui/routeplanreader.cpp
    gui/savedplaces.h
    gui/savedplaces.cpp
    gui/searchcontroller.h
    gui/searchservicefinder.h
    gui/alertstate.h
    gui/alertstate.cpp
    gui/speedstate.h
    gui/speedstate.cpp
    gui/tourcontroller.h
    gui/tourcontroller.cpp
    gui/stopsuggestion.h
    gui/stopsuggestion.cpp
    gui/voicestate.h
    gui/voicestate.cpp
    gui/windowinsets.h
    QNavitQuick_2.h
    QNavitQuick_2.cpp
    ${GUI_QT_QML_QRC})

# Without this layout nobody could type if the files are missing or damaged
qt_add_resources(
    graphics_qt
    keyboard_layouts
    PREFIX
    /keyboards
    BASE
    ../config
    FILES
    ../config/navit_keyboard_qwerty.json)

# The sound of the speed warning, see "speed_warning" in navit.json
if(TARGET Qt6::Multimedia)
    target_sources(graphics_qt PRIVATE gui/warningsound.h gui/warningsound.cpp)
    qt_add_resources(
        graphics_qt
        warning_sound
        PREFIX
        /sounds
        BASE
        gui
        FILES
        gui/warning.wav)
    target_link_libraries(graphics_qt PRIVATE Qt6::Multimedia)
    target_compile_definitions(graphics_qt PRIVATE NAVIT_HAVE_QT_MULTIMEDIA=1)
endif()

# The map drawn by the graphics hardware, NavitMap is used if it isn't available. There are two ways to draw the same
# tiles
set(NAVIT_RENDERER3D_QML_FILES "")
set(NAVIT_RENDERER3D_SHADERS "")
if(NAVIT_USE_QUICK3D OR NAVIT_USE_GPU_RENDERER)
    target_sources(
        graphics_qt
        PRIVATE ../renderer3d/building_shape.cpp
                ../renderer3d/camera_director.cpp
                ../renderer3d/glyph_atlas.cpp
                ../renderer3d/glyph_field.cpp
                ../renderer3d/glyph_text.cpp
                ../renderer3d/label_overlay_controller.cpp
                ../renderer3d/label_overlay_controller.h
                ../renderer3d/label_selection.cpp
                ../renderer3d/line_label.cpp
                ../renderer3d/map_camera.cpp
                ../renderer3d/map_camera_controller.cpp
                ../renderer3d/map_camera_controller.h
                ../renderer3d/map_clock.cpp
                ../renderer3d/map_clock.h
                ../renderer3d/map_route.cpp
                ../renderer3d/map_route.h
                ../renderer3d/map_style.cpp
                ../renderer3d/map_tile_manager.cpp
                ../renderer3d/map_tile_manager.h
                ../renderer3d/mesh_buffer.cpp
                ../renderer3d/picture_pacer.cpp
                ../renderer3d/road_shield.cpp
                ../renderer3d/route_ribbon.cpp
                ../renderer3d/street_labels.cpp
                ../renderer3d/tile_builder.cpp
                ../renderer3d/tile_builder.h
                ../renderer3d/tile_selection.cpp
                ../renderer3d/vehicle_marker.cpp
                ../renderer3d/vehicle_motion.cpp)
    target_include_directories(graphics_qt PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
    # Used if the file is missing or damaged
    qt_add_resources(
        graphics_qt
        road_shields
        PREFIX
        /shields
        BASE
        ../config
        FILES
        ../config/navit_road_shields.json)
    list(APPEND NAVIT_RENDERER3D_QML_FILES LabelOverlay.qml MapViewBase.qml)
endif()
if(NAVIT_USE_QUICK3D)
    target_sources(
        graphics_qt
        PRIVATE ../renderer3d/mesh_geometry.cpp ../renderer3d/mesh_geometry.h ../renderer3d/route_geometry.cpp
                ../renderer3d/route_geometry.h ../renderer3d/vehicle_marker_geometry.cpp
                ../renderer3d/vehicle_marker_geometry.h)
    target_compile_definitions(graphics_qt PUBLIC HAVE_QUICK3D=1)
    list(APPEND NAVIT_RENDERER3D_QML_FILES MapView3D.qml)
    foreach(SHADER map.vert map.frag route.vert route.frag)
        set(SHADER_PATH "../renderer3d/shaders/${SHADER}")
        set_source_files_properties("${SHADER_PATH}" PROPERTIES QT_RESOURCE_ALIAS "shaders/${SHADER}")
        list(APPEND NAVIT_RENDERER3D_SHADERS "${SHADER_PATH}")
    endforeach()
endif()
if(NAVIT_USE_GPU_RENDERER)
    target_sources(graphics_qt PRIVATE ../renderer3d/map_renderer.cpp ../renderer3d/map_renderer.h
                                       ../renderer3d/map_rhi_item.cpp ../renderer3d/map_rhi_item.h)
    target_compile_definitions(graphics_qt PUBLIC HAVE_GPU_RENDERER=1)
    list(APPEND NAVIT_RENDERER3D_QML_FILES MapViewGpu.qml)
    qt_add_shaders(
        graphics_qt
        map_shaders
        PREFIX
        /NavitGUI/shaders
        FILES
        ../renderer3d/shaders/building.vert
        ../renderer3d/shaders/building.frag
        ../renderer3d/shaders/fade.vert
        ../renderer3d/shaders/fade.frag
        ../renderer3d/shaders/free.vert
        ../renderer3d/shaders/free.frag
        ../renderer3d/shaders/label.vert
        ../renderer3d/shaders/label.frag
        ../renderer3d/shaders/ribbon.vert
        ../renderer3d/shaders/ribbon.frag
        ../renderer3d/shaders/tile.vert
        ../renderer3d/shaders/tile.frag
        OUTPUTS
        building.vert.qsb
        building.frag.qsb
        fade.vert.qsb
        fade.frag.qsb
        free.vert.qsb
        free.frag.qsb
        label.vert.qsb
        label.frag.qsb
        ribbon.vert.qsb
        ribbon.frag.qsb
        tile.vert.qsb
        tile.frag.qsb)
endif()

target_link_libraries(graphics_qt PRIVATE Qt6::Core Qt6::Gui Qt6::Quick Qt6::Svg)
if(NAVIT_USE_QUICK3D)
    target_link_libraries(graphics_qt PRIVATE Qt6::Quick3D)
endif()
# The renderer needs it, and MapClock asks it for the name of the graphics hardware
if(TARGET Qt6::GuiPrivate)
    target_link_libraries(graphics_qt PRIVATE Qt6::GuiPrivate)
    target_compile_definitions(graphics_qt PRIVATE NAVIT_HAVE_QRHI=1)
endif()

target_include_directories(graphics_qt PRIVATE ${CMAKE_SOURCE_DIR}/navit ${CMAKE_SOURCE_DIR}/navit/includes)
# The generated code that registers the types for QML includes their headers without a path
target_include_directories(graphics_qt PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/gui
                                               ${CMAKE_SOURCE_DIR}/navit/renderer3d)
target_compile_definitions(graphics_qt PRIVATE MODULE=graphics_qt)
if(MINGW)
    # plugin_init is marked for export, which would hide everything else from the tests
    target_link_options(graphics_qt PRIVATE -Wl,--export-all-symbols)
endif()

set(NAVIT_GUI_QML_FILES
    AlertSign.qml
    AlertsPage.qml
    Blocker.qml
    ClusterView.qml
    ClusterWindow.qml
    DebugTexts.qml
    DrivingNotice.qml
    EntryList.qml
    FocusFrame.qml
    GlanceList.qml
    Instructions.qml
    JunctionInfo.qml
    KeyPad.qml
    LaneBar.qml
    LinkQuestion.qml
    MainLayout.qml
    MapControls.qml
    MapHint.qml
    MapNavigationBar.qml
    MapPin.qml
    MapRegions.qml
    MapsQuestion.qml
    MapView2D.qml
    MenuDrawer.qml
    NoMapHint.qml
    PageHeader.qml
    PlaceDetails.qml
    PlaceIcon.qml
    PlaceRow.qml
    PlaceSheet.qml
    PlainText.qml
    RoadShield.qml
    RoadSign.qml
    RouteLabel.qml
    RoutePreview.qml
    RouteStops.qml
    RouteTimes.qml
    SavePlace.qml
    SearchCategories.qml
    SearchDrawer.qml
    SearchDrawerBreadcrumbs.qml
    SearchDrawerContextMenu.qml
    SearchDrawerSearchResults.qml
    SearchField.qml
    SearchNumbers.qml
    SearchPlacesList.qml
    SearchResults.qml
    SearchStart.qml
    SearchSteps.qml
    SpeedGauge.qml
    StreetLabel.qml
    SwitchRow.qml
    Theme.qml
    ThemeButton.qml
    Voices.qml
    TourSheet.qml
    ${NAVIT_RENDERER3D_QML_FILES})

set(NAVIT_GUI_QML_PATHS "")
foreach(QML_FILE ${NAVIT_GUI_QML_FILES})
    set(QML_PATH "gui/NavitGUI/${QML_FILE}")
    set_source_files_properties("${QML_PATH}" PROPERTIES QT_RESOURCE_ALIAS "${QML_FILE}")
    list(APPEND NAVIT_GUI_QML_PATHS "${QML_PATH}")
endforeach()
set_source_files_properties(gui/NavitGUI/Theme.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)

# The modules with the base classes of the C++ types, for qmllint
set(NAVIT_GUI_QML_DEPENDENCIES QtQuick QtQml.Models)
if(NAVIT_USE_QUICK3D)
    list(APPEND NAVIT_GUI_QML_DEPENDENCIES QtQuick3D)
endif()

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
    DEPENDENCIES
    ${NAVIT_GUI_QML_DEPENDENCIES}
    QML_FILES
    ${NAVIT_GUI_QML_PATHS}
    RESOURCES
    ${NAVIT_RENDERER3D_SHADERS})

target_compile_definitions(graphics_qt PRIVATE USE_QML=${QML} USE_QWIDGET=${QWIDGET})
