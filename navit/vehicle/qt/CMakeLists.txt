navit_add_plugin(vehicle_qt VehicleQtFactory vehicle_qt.h vehicle_qt.cpp)
set_target_properties(vehicle_qt PROPERTIES AUTOMOC ON)
target_link_libraries(vehicle_qt PRIVATE navit_core Qt6::Positioning)
target_include_directories(vehicle_qt PRIVATE ${CMAKE_SOURCE_DIR}/navit ${CMAKE_SOURCE_DIR}/navit/includes)
