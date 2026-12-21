navit_add_plugin(vehicle_file VehicleFileFactory vehicle_file.h vehicle_file.cpp)
set_target_properties(vehicle_file PROPERTIES AUTOMOC ON)
target_link_libraries(vehicle_file PRIVATE navit_core Qt6::Network)
target_include_directories(vehicle_file PRIVATE ${CMAKE_SOURCE_DIR}/navit ${CMAKE_SOURCE_DIR}/navit/includes)
