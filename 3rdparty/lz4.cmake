# lz4, for the Dataset readers' LZ4 Feather and Parquet files. score's
# submodule, built into a small static library whose symbols stay inside the
# plug-in that links it; the system's lz4 with OSSIA_USE_SYSTEM_LIBRARIES or
# OSSIA_USE_SYSTEM_lz4. Defines score_lz4.
if(TARGET score_lz4)
  return()
endif()

option(SCORE_USE_LZ4 "Decompress LZ4 data files" ON)
if(NOT SCORE_USE_LZ4)
  return()
endif()

if(COMMAND score_use_system)
  score_use_system(_score_lz4_system lz4)
else()
  set(_score_lz4_system "${OSSIA_USE_SYSTEM_LIBRARIES}")
endif()

if(_score_lz4_system)
  find_package(lz4 CONFIG QUIET NAMES lz4 LZ4)
  foreach(_t LZ4::lz4_shared LZ4::lz4_static lz4::lz4 LZ4::lz4)
    if(TARGET ${_t})
      add_library(score_lz4 INTERFACE)
      target_link_libraries(score_lz4 INTERFACE ${_t})
      break()
    endif()
  endforeach()
  if(NOT TARGET score_lz4)
    find_path(SCORE_LZ4_INCLUDE_DIR lz4frame.h)
    find_library(SCORE_LZ4_LIBRARY NAMES lz4 liblz4)
    mark_as_advanced(SCORE_LZ4_INCLUDE_DIR SCORE_LZ4_LIBRARY)
    if(SCORE_LZ4_INCLUDE_DIR AND SCORE_LZ4_LIBRARY)
      add_library(score_lz4 INTERFACE)
      target_include_directories(score_lz4 SYSTEM INTERFACE "${SCORE_LZ4_INCLUDE_DIR}")
      target_link_libraries(score_lz4 INTERFACE "${SCORE_LZ4_LIBRARY}")
    endif()
  endif()
endif()

set(_lz4 "${CMAKE_CURRENT_LIST_DIR}/lz4/lib")
if(NOT TARGET score_lz4 AND EXISTS "${_lz4}/lz4frame.c")
  add_library(score_lz4 STATIC
    "${_lz4}/lz4.c"
    "${_lz4}/lz4hc.c"
    "${_lz4}/lz4frame.c"
    "${_lz4}/xxhash.c")
  target_include_directories(score_lz4 SYSTEM PUBLIC "${_lz4}")
  # lz4 marks its API visibility("default"): hidden here, so that the plug-in
  # does not export it. Its xxhash is namespaced: zstd and others ship one too.
  target_compile_definitions(score_lz4
    PUBLIC LZ4LIB_VISIBILITY= LZ4FLIB_VISIBILITY=
    PRIVATE XXH_NAMESPACE=score_lz4_)
  set_target_properties(score_lz4 PROPERTIES
    C_VISIBILITY_PRESET hidden
    POSITION_INDEPENDENT_CODE ON
    UNITY_BUILD OFF)
  if(NOT MSVC)
    target_compile_options(score_lz4 PRIVATE -w)
  endif()
  if(COMMAND score_register_license)
    score_register_license(lz4 URL "https://github.com/lz4/lz4" FILES "${_lz4}/LICENSE")
  endif()
endif()

if(TARGET score_lz4)
  message(STATUS "score: LZ4 data files can be read")
else()
  message(STATUS "score: lz4 not found, LZ4 data files cannot be read")
endif()
