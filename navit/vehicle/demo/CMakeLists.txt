set(CMAKE_INCLUDE_CURRENT_DIR ON)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

navit_add_plugin(vehicle_demo VehicleDemoFactory vehicle_demo.cpp)

target_link_libraries(vehicle_demo Qt6::Core)

target_include_directories(vehicle_demo PRIVATE ${CMAKE_SOURCE_DIR}/navit ${CMAKE_SOURCE_DIR}/navit/includes)
