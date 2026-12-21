set(CMAKE_AUTOMOC ON)

navit_add_plugin(traffic_mock TrafficMockFactory traffic_mock.cpp traffic_mock.h)

target_link_libraries(traffic_mock PRIVATE Qt6::Core)

target_include_directories(traffic_mock PRIVATE ${CMAKE_SOURCE_DIR}/navit ${CMAKE_SOURCE_DIR}/navit/includes)
