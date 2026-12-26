# Monocypher, see README.md
add_library(navit_monocypher STATIC monocypher.c monocypher.h monocypher-ed25519.c monocypher-ed25519.h)
set_target_properties(
    navit_monocypher
    PROPERTIES AUTOMOC OFF
               AUTOUIC OFF
               AUTORCC OFF
               # Another library in the same process can have its own one
               C_VISIBILITY_PRESET hidden
               POSITION_INDEPENDENT_CODE ON)
if(NOT CMAKE_C_COMPILER_LAUNCHER AND CMAKE_CXX_COMPILER_LAUNCHER)
    set_target_properties(navit_monocypher PROPERTIES C_COMPILER_LAUNCHER "${CMAKE_CXX_COMPILER_LAUNCHER}")
endif()
target_compile_options(navit_monocypher PRIVATE $<IF:$<C_COMPILER_ID:MSVC>,/w,-w>)
target_include_directories(navit_monocypher SYSTEM INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
