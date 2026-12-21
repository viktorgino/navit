# Find includes in corresponding build directories
set(CMAKE_INCLUDE_CURRENT_DIR ON)
# Instruct CMake to run moc automatically when needed.
set(CMAKE_AUTOMOC ON)
# Instruct CMake to build QRC if needed
set(CMAKE_AUTORCC ON)

# initialize QML and QWIDGET usage to not use
set(QML 0)
set(QWIDGET 0)

set(HAVE_FREETYPE 0)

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

target_link_libraries(
    graphics_qt
    PkgConfig::GMODULE
    PkgConfig::GLIB2
    Qt6::Core
    Qt6::Gui
    Qt6::Quick
    Qt6::Svg)
if(TARGET Qt6::Quick3D)
    target_link_libraries(graphics_qt Qt6::Quick3D)
endif()

target_include_directories(graphics_qt PRIVATE ${CMAKE_SOURCE_DIR}/navit ${CMAKE_SOURCE_DIR}/navit/includes)
set_target_properties(graphics_qt PROPERTIES COMPILE_DEFINITIONS "MODULE=graphics_qt")
# pass QML and QWIDGET preference to source

add_custom_target(
    graphics_qml_files ALL
    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/navit/NavitGUI
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/gui/NavitGUI
            ${CMAKE_BINARY_DIR}/navit/NavitGUI)
add_custom_target(
    qraphics_qmldir ALL
    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/navit/graphics
    COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/qmldir ${CMAKE_BINARY_DIR}/navit/graphics/qmldir)

target_compile_definitions(graphics_qt PRIVATE USE_QML=${QML} USE_QWIDGET=${QWIDGET} HAVE_FREETYPE=${HAVE_FREETYPE})
