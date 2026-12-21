navit_add_plugin(vehicle_gpsd VehicleGpsdFactory vehicle_gpsd.h vehicle_gpsd.cpp)
set_target_properties(vehicle_gpsd PROPERTIES AUTOMOC ON)
target_link_libraries(vehicle_gpsd PRIVATE navit_core Qt6::Network)
target_include_directories(vehicle_gpsd PRIVATE ${CMAKE_SOURCE_DIR}/navit ${CMAKE_SOURCE_DIR}/navit/includes)
