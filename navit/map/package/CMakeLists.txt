# What reads the search index of a map package. The plugin that searches in it links this library, nothing else needs
# SQLite.
add_subdirectory(sqlite)

add_library(map_package_index OBJECT house_list.cpp house_list.h safe_database.cpp safe_database.h search_schema.h)
set_target_properties(map_package_index PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_link_libraries(
    map_package_index
    PUBLIC navit_sqlite Qt6::Core
    PRIVATE navit_core)
target_include_directories(map_package_index PUBLIC ${CMAKE_SOURCE_DIR}/navit)
