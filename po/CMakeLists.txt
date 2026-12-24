# The gettext catalogues <language>.po.in are converted to files that Qt can load, see navit/core/translations.h

if(NOT TARGET Qt6::lconvert)
    message(STATUS "Translations: disabled, Qt's LinguistTools are missing")
    return()
endif()

file(GLOB CATALOGUES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*.po.in)
set(TRANSLATIONS "")
foreach(CATALOGUE ${CATALOGUES})
    get_filename_component(LANGUAGE ${CATALOGUE} NAME)
    string(REPLACE ".po.in" "" LANGUAGE ${LANGUAGE})
    set(TRANSLATION ${CMAKE_BINARY_DIR}/locale/navit_${LANGUAGE}.qm)
    add_custom_command(
        OUTPUT ${TRANSLATION}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/locale
        COMMAND Qt6::lconvert -input-format po -input-file ${CATALOGUE} -target-language ${LANGUAGE} -no-untranslated
                -output-file ${TRANSLATION}
        DEPENDS ${CATALOGUE}
        COMMENT "Converting translation ${LANGUAGE}"
        VERBATIM)
    list(APPEND TRANSLATIONS ${TRANSLATION})
endforeach()
add_custom_target(translations ALL DEPENDS ${TRANSLATIONS})
cmake_path(SET TRANSLATION_DIR NORMALIZE ${SHARE_DIR}/locale)
install(FILES ${TRANSLATIONS} DESTINATION ${TRANSLATION_DIR})
list(LENGTH TRANSLATIONS TRANSLATION_COUNT)
message(STATUS "Translations: ${TRANSLATION_COUNT} languages")

# "cmake --build . --target navit.pot" collects the texts for new translations
find_program(XGETTEXT xgettext)
if(XGETTEXT)
    file(GLOB CXX_SOURCES RELATIVE ${PROJECT_SOURCE_DIR} CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/navit/*.cpp
         ${PROJECT_SOURCE_DIR}/navit/core/*.cpp ${PROJECT_SOURCE_DIR}/navit/graphics/gui/*.cpp
         ${PROJECT_SOURCE_DIR}/navit/routing/*/*.cpp)
    file(GLOB_RECURSE QML_SOURCES RELATIVE ${PROJECT_SOURCE_DIR} CONFIGURE_DEPENDS
         ${PROJECT_SOURCE_DIR}/navit/graphics/gui/*.qml)
    set(TEMPLATE ${CMAKE_CURRENT_BINARY_DIR}/navit.pot)
    add_custom_target(
        navit.pot
        COMMAND ${XGETTEXT} --from-code=UTF-8 --package-name=navit --add-comments --keyword=_n:1,1t
                --keyword=_n:1,2,2t --keyword=translate:1,1t --keyword=translate:1,2,3t --output ${TEMPLATE} ${CXX_SOURCES}
        COMMAND ${XGETTEXT} --from-code=UTF-8 --package-name=navit --language=JavaScript --keyword=qsTr --join-existing
                --output ${TEMPLATE} ${QML_SOURCES}
        WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
        COMMENT "Collecting texts in ${TEMPLATE}"
        VERBATIM)
endif()
