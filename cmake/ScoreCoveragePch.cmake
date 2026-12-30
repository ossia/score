# With libstdc++ in C++23 mode even <ostream> and <chrono> transitively
# include <format>. Cache that standard-library prefix, not a fake <format>
# header or a change to feature-test macros. Never change imported packages.
function(score_coverage_dependency_pch)
  if(NOT TARGET absl_strings OR NOT TARGET absl_log_severity)
    return()
  endif()
  get_target_property(strings_dir absl_strings SOURCE_DIR)
  get_filename_component(root "${strings_dir}" DIRECTORY)
  if(NOT root STREQUAL "${OSSIA_3RDPARTY_FOLDER}abseil-cpp/absl")
    return()
  endif()
  # log_severity depends only on Abseil's interface headers. Use the same
  # compiler switches and include paths as the other vendored static targets.
  target_precompile_headers(absl_log_severity PRIVATE <chrono> <ostream> <string> <vector>)
  get_property(dirs DIRECTORY "${root}" PROPERTY SUBDIRECTORIES)
  foreach(dir IN LISTS dirs)
    get_property(libs DIRECTORY "${dir}" PROPERTY BUILDSYSTEM_TARGETS)
    foreach(lib IN LISTS libs)
      get_target_property(kind ${lib} TYPE)
      if(kind STREQUAL "STATIC_LIBRARY" AND lib MATCHES "^absl_" AND NOT lib STREQUAL "absl_log_severity")
        target_precompile_headers(${lib} REUSE_FROM absl_log_severity)
      endif()
    endforeach()
  endforeach()
  if(TARGET re2)
    get_target_property(kind re2 TYPE)
    if(kind STREQUAL "STATIC_LIBRARY")
      target_precompile_headers(re2 PRIVATE <chrono> <ostream> <string> <vector>)
    endif()
  endif()
endfunction()

# Keep the fixture selection local to coverage. Only move a fixture into the
# prefix if this single-source test already includes it. Don't pre-include
# application state into standalone tests or plug-in implementation files.
function(score_coverage_test_pch name source)
  set(common <catch2/catch_test_macros.hpp> <algorithm> <array> <cmath> <cstdint>
    <filesystem> <functional> <memory> <optional> <string> <utility> <vector>)
  set(owner score_test_profile_reset)
  get_target_property(headers ${owner} PRECOMPILE_HEADERS)
  if(NOT headers)
    target_link_libraries(${owner} PRIVATE Catch2::Catch2)
    target_precompile_headers(${owner} PRIVATE ${common})
  endif()

  set(family "")
  # Hidden 3D implementations are also compiled into unit, integration and
  # gfx tests. Select by actual source, not by test directory or name.
  get_target_property(sources ${name} SOURCES)
  if(TARGET score_plugin_threedim AND TARGET score_test_fixtures AND
     sources MATCHES "/score-plugin-threedim/Threedim/[^;]+[.]cpp(;|$)")
    set(family geometry)
    set(extra <ossia/dataflow/geometry_port.hpp> <halp/geometry.hpp> <halp/controls.hpp>
      <QMatrix4x4> <QQuaternion>)
  elseif(source MATCHES "[.]cpp$" AND EXISTS "${source}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source}")
    file(STRINGS "${source}" includes REGEX
      "^#include [<\"](score_test/(Gfx|App|Document|Project)|IsfTestCommon|Scenario/Document/Interval/IntervalModel)[.]hpp[>\"]")
    if(includes MATCHES "(score_test/Gfx|IsfTestCommon)" AND TARGET score_plugin_gfx)
      set(family gfx)
      set(extra <score_test/GfxGenerators.hpp>)
    elseif(includes MATCHES "score_test/App")
      set(family app)
      set(extra <score_test/App.hpp>)
      if(TARGET score_plugin_scenario AND includes MATCHES "score_test/Project")
        set(family project)
        list(APPEND extra <score_test/Project.hpp>)
      elseif(includes MATCHES "score_test/Document")
        set(family document)
        list(APPEND extra <score_test/Document.hpp>)
        if(TARGET score_plugin_scenario AND includes MATCHES "Interval/IntervalModel")
          set(family interval)
          list(APPEND extra <Scenario/Document/Interval/IntervalModel.hpp>)
        endif()
      endif()
    endif()
  endif()

  if(family)
    set(owner score_test_pch_${family})
    if(NOT TARGET ${owner})
      set(fixtures "${SCORE_ROOT_SOURCE_DIR}/tests/fixtures/score_test")
      if(family STREQUAL "gfx")
        add_library(${owner} STATIC "${fixtures}/GfxGenerators.cpp")
        target_link_libraries(${owner} PRIVATE score_plugin_gfx)
      else()
        file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/${owner}.cpp" CONTENT "// PCH owner\n")
        add_library(${owner} OBJECT "${CMAKE_CURRENT_BINARY_DIR}/${owner}.cpp")
        if(family STREQUAL "geometry")
          target_include_directories(${owner} SYSTEM PRIVATE
            $<TARGET_PROPERTY:score_plugin_threedim,INCLUDE_DIRECTORIES>)
        elseif(family MATCHES "^(interval|project)$")
          target_link_libraries(${owner} PRIVATE score_plugin_scenario)
        endif()
      endif()
      set_target_properties(${owner} PROPERTIES FOLDER Tests SCORE_CUSTOM_PCH 1
        UNITY_BUILD OFF POSITION_INDEPENDENT_CODE ON PCH_INSTANTIATE_TEMPLATES ON)
      score_set_compile_options(${owner})
      target_compile_definitions(${owner} PRIVATE
        "SCORE_TEST_BINARY_DIR=\"${SCORE_ROOT_BINARY_DIR}\"")
      target_link_libraries(${owner} PRIVATE score_test_fixtures Catch2::Catch2
        ${QT_PREFIX}::Gui ${QT_PREFIX}::Widgets ${QT_PREFIX}::Network ${QT_PREFIX}::Xml)
      target_precompile_headers(${owner} PRIVATE ${common} ${extra})
    endif()
    if(family STREQUAL "gfx")
      target_link_libraries(${name} PRIVATE ${owner})
    endif()
  endif()
  # Producers are PIC; Clang rejects PIE consumers.
  target_compile_options(${name} PRIVATE -fPIC)
  target_precompile_headers(${name} REUSE_FROM ${owner})
endfunction()
