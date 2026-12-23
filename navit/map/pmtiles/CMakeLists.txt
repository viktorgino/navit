set(CMAKE_AUTOMOC ON)
navit_add_plugin(
    map_pmtiles
    PmtilesMapPlugin
    pmtiles.cpp
    pmtiles_archive.cpp
    pmtiles_reader.cpp
    tile_address.cpp
    vector_tile.cpp)
target_link_libraries(map_pmtiles PRIVATE Qt6::Core ZLIB::ZLIB)
target_include_directories(map_pmtiles PRIVATE "../" "../../" "../../includes")
target_compile_definitions(map_pmtiles PRIVATE MODULE=map_pmtiles)
