# lz4 is not vendored: the system's (or the SDK's, when it ships one). The
# Dataset readers decompress LZ4 Feather and Parquet files with it, and say so
# when it is not there. Defines the score_lz4 interface target when found.
if(TARGET score_lz4)
  return()
endif()

option(SCORE_USE_LZ4 "Decompress LZ4 data files (needs lz4)" ON)
if(NOT SCORE_USE_LZ4)
  return()
endif()

# On macOS and Windows a system copy would be Homebrew's or vcpkg's: not one
# the release can ship. Only the SDK's or an explicit system build.
set(_score_lz4_hints)
if(OSSIA_SDK)
  list(APPEND _score_lz4_hints "${OSSIA_SDK}/lz4" "${OSSIA_SDK}/sysroot")
endif()
set(_score_lz4_system ON)
if((APPLE OR WIN32) AND NOT SCORE_USE_SYSTEM_LIBRARIES AND NOT OSSIA_USE_SYSTEM_LIBRARIES)
  set(_score_lz4_system OFF)
endif()

set(_score_lz4_target)
if(_score_lz4_system)
  find_package(lz4 CONFIG QUIET NAMES lz4 LZ4)
  foreach(_t LZ4::lz4_static LZ4::lz4_shared lz4::lz4 LZ4::lz4)
    if(TARGET ${_t})
      set(_score_lz4_target ${_t})
      break()
    endif()
  endforeach()
endif()

if(NOT _score_lz4_target)
  if(_score_lz4_system)
    find_path(SCORE_LZ4_INCLUDE_DIR lz4frame.h HINTS ${_score_lz4_hints} PATH_SUFFIXES include)
    find_library(SCORE_LZ4_LIBRARY NAMES lz4 liblz4 HINTS ${_score_lz4_hints} PATH_SUFFIXES lib lib64)
  elseif(_score_lz4_hints)
    find_path(SCORE_LZ4_INCLUDE_DIR lz4frame.h
      PATHS ${_score_lz4_hints} PATH_SUFFIXES include NO_DEFAULT_PATH)
    find_library(SCORE_LZ4_LIBRARY NAMES lz4 liblz4
      PATHS ${_score_lz4_hints} PATH_SUFFIXES lib lib64 NO_DEFAULT_PATH)
  endif()
  mark_as_advanced(SCORE_LZ4_INCLUDE_DIR SCORE_LZ4_LIBRARY)
endif()

if(_score_lz4_target)
  add_library(score_lz4 INTERFACE)
  target_link_libraries(score_lz4 INTERFACE ${_score_lz4_target})
elseif(SCORE_LZ4_INCLUDE_DIR AND SCORE_LZ4_LIBRARY)
  add_library(score_lz4 INTERFACE)
  target_include_directories(score_lz4 SYSTEM INTERFACE "${SCORE_LZ4_INCLUDE_DIR}")
  target_link_libraries(score_lz4 INTERFACE "${SCORE_LZ4_LIBRARY}")
endif()

if(TARGET score_lz4)
  message(STATUS "score: LZ4 data files can be read")
else()
  message(STATUS "score: lz4 not found, LZ4 data files cannot be read")
endif()
