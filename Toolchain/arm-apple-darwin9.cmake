# specify the cross compiler
set(CMAKE_C_COMPILER "arm-apple-darwin9-gcc")
set(CMAKE_CXX_COMPILER "arm-apple-darwin9-g++")
set(CMAKE_RC_COMPILER_INIT "arm-apple-darwin9-windres")
set(PKG_CONFIG_EXECUTABLE "arm-apple-darwin9-pkg-config")

get_filename_component(COMPILER_PATH ${CMAKE_C_COMPILER} PATH)
set(SDKROOT
    "/work/compile/cc/iphone/trunk/toolchain"
    CACHE STRING "PATH to iPhone SDK")
set(CMAKE_FIND_ROOT_PATH "${SDKROOT}/sys")
include_directories("${SDKROOT}/sys/usr/include")

set(USE_UIKIT TRUE)
set(APPLE_BUILD TRUE)

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

add_definitions(-D__IPHONE_OS_VERSION_MIN_REQUIRED=20200)
set(CMAKE_EXE_LINKER_FLAGS_INIT "${CMAKE_REQUIRED_FLAGS} -lobjc -framework CoreFoundation -bind_at_load")
