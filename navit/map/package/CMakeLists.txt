# What reads the search index of a map package. Only the plugin map_package and the tests link this library, nothing
# else needs SQLite.
add_subdirectory(sqlite)

add_library(
    map_package_index OBJECT
    house_list.cpp
    house_list.h
    package_index.cpp
    package_index.h
    safe_database.cpp
    safe_database.h
    search_schema.h)
set_target_properties(map_package_index PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_link_libraries(
    map_package_index
    PUBLIC navit_sqlite Qt6::Core
    PRIVATE navit_core)
target_include_directories(map_package_index PUBLIC ${CMAKE_SOURCE_DIR}/navit)

set(CMAKE_AUTOMOC ON)
navit_add_plugin(map_package PackageMapPlugin map_package.cpp)
target_link_libraries(map_package PRIVATE map_package_index navit_core Qt6::Core)
target_include_directories(map_package PRIVATE "../../" "../../includes")
target_compile_definitions(map_package PRIVATE MODULE=map_package)
