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

# An LV2 plug-in older than state:freePath free()s the paths lilv maps for it.
# With SCORE_ALLOCATOR=snmalloc lilv is inside the executable, so those
# strings must still come from the C library's allocator.
# POSIX only: the fixture bundle is a .so found with dlopen; no Windows SDK
# links lilv into score.
if(SCORE_TESTING AND SCORE_ALLOCATOR STREQUAL "snmalloc" AND NOT WIN32)
  set(_old_state_free_bundle "${CMAKE_CURRENT_BINARY_DIR}/old-state-free.lv2")
  add_library(score_test_lv2_old_state_free MODULE tests/OldStateFreePlugin.c)
  set_target_properties(score_test_lv2_old_state_free PROPERTIES
    PREFIX ""
    OUTPUT_NAME old-state-free
    LIBRARY_OUTPUT_DIRECTORY "${_old_state_free_bundle}"
    FOLDER "Tests")
  target_include_directories(score_test_lv2_old_state_free PRIVATE "${LV2_PATH}")
  file(COPY
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/old-state-free.lv2/manifest.ttl"
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/old-state-free.lv2/old-state-free.ttl"
    DESTINATION "${_old_state_free_bundle}")

  score_add_test(test_lv2_old_state_free
    SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/tests/LV2OldStateFreeTest.cpp"
    STANDALONE
    LIBS Lilv ${CMAKE_DL_LIBS})
  score_target_use_allocator(test_lv2_old_state_free)
  target_include_directories(test_lv2_old_state_free PRIVATE "${LV2_PATH}")
  target_compile_definitions(test_lv2_old_state_free PRIVATE
    "SCORE_TEST_LV2_BUNDLE=\"${_old_state_free_bundle}\"")
  add_dependencies(test_lv2_old_state_free score_test_lv2_old_state_free)
endif()
