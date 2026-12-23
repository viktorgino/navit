# The prototype for decision G3, see README.md. Not part of Navit.
set(VALHALLA_SOURCE
    ""
    CACHE PATH "Sources of Valhalla")
set(VALHALLA_BUILD
    ""
    CACHE PATH "Folder where Valhalla was built from these sources")
find_package(Protobuf CONFIG REQUIRED)
find_package(Boost REQUIRED)
find_package(ZLIB REQUIRED)

add_executable(valhalla_probe valhalla_probe.cpp)
target_link_libraries(valhalla_probe PRIVATE navit_core "${VALHALLA_BUILD}/src/libvalhalla.a"
                                             protobuf::libprotobuf-lite Boost::headers ZLIB::ZLIB)
target_include_directories(
    valhalla_probe SYSTEM
    PRIVATE "${VALHALLA_SOURCE}" "${VALHALLA_BUILD}/src" "${VALHALLA_BUILD}/src/valhalla"
            "${VALHALLA_SOURCE}/third_party/rapidjson/include" "${VALHALLA_SOURCE}/third_party/unordered_dense/include"
            "${VALHALLA_SOURCE}/third_party/date/include")
target_include_directories(valhalla_probe PRIVATE "${CMAKE_SOURCE_DIR}/navit" "${CMAKE_SOURCE_DIR}/navit/includes")
if(WIN32)
    target_link_libraries(valhalla_probe PRIVATE ole32 psapi)
endif()
