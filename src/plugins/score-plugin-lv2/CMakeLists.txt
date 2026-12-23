project(score_plugin_lv2 LANGUAGES CXX)

include(ExternalProject)
score_common_setup()

if(NOT TARGET score_plugin_media)
  return()
endif()

if(SCORE_FAST_DEV_BUILD)
  return()
endif()

find_path(LV2_PATH lv2/lv2plug.in/ns/ext/atom/atom.h
          HINTS "${OSSIA_SDK}/lv2/include")

find_package(Lilv)
if(NOT TARGET Lilv)
  return()
endif()

find_package(Suil)

if(NOT TARGET Lilv
   OR NOT TARGET Suil
   OR NOT LV2_PATH)
  return()
endif()

set(HDRS
    "${CMAKE_CURRENT_SOURCE_DIR}/LV2/ApplicationPlugin.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/LV2/EffectModel.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/LV2/lv2_atom_helpers.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/LV2/Context.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/LV2/Suil.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/LV2/Node.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/LV2/PatchMessage.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/LV2/PatchParameter.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/LV2/UiChannel.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/LV2/Window.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/LV2/Library.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/LV2/Settings.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/score_plugin_lv2.hpp")

set(SRCS
    "${CMAKE_CURRENT_SOURCE_DIR}/LV2/ApplicationPlugin.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/LV2/EffectModel.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/LV2/Context.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/LV2/Window.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/LV2/Settings.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/score_plugin_lv2.cpp")

add_library(${PROJECT_NAME} ${SRCS} ${HDRS})

score_generate_command_list_file(${PROJECT_NAME} "${HDRS}")
target_link_libraries(
  ${PROJECT_NAME} PUBLIC ${QT_PREFIX}::Core ${QT_PREFIX}::Widgets
                         ${CMAKE_DL_LIBS} score_plugin_media)

target_link_libraries(${PROJECT_NAME} PRIVATE Lilv)

if(UNIX AND NOT APPLE)
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(SCORE_LV2_XCB QUIET IMPORTED_TARGET xcb)
  endif()
  if(SCORE_LV2_XCB_FOUND)
    target_link_libraries(${PROJECT_NAME} PRIVATE PkgConfig::SCORE_LV2_XCB)
    target_compile_definitions(${PROJECT_NAME} PRIVATE SCORE_LV2_HAS_XCB=1)
  endif()
endif()
target_include_directories(${PROJECT_NAME} PRIVATE
    $<TARGET_PROPERTY:Suil,INTERFACE_INCLUDE_DIRECTORIES>
    "${OSSIA_3RDPARTY_FOLDER}/readerwriterqueue"
    "${LV2_PATH}"
)

setup_score_plugin(${PROJECT_NAME})

score_register_license(lv2_atom_helpers NOTICES "${CMAKE_CURRENT_SOURCE_DIR}/LV2/lv2_atom_helpers.hpp")
score_register_license(Lilv URL "https://drobilla.net/software/lilv" HEADER "ISC License")
score_register_license(Suil URL "https://drobilla.net/software/suil" HEADER "ISC License")
