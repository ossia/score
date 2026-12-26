# zlib, for the Dataset process's gzip Parquet files: score's zlib-ng
# submodule in zlib-compatible mode, static, its public functions prefixed and
# its symbols hidden so that a shared build meets neither the system's zlib
# nor Qt's or FFmpeg's in the process; the SDK's zlib in a build with the SDK,
# and the system's with OSSIA_USE_SYSTEM_LIBRARIES or OSSIA_USE_SYSTEM_ZLIB.
# Defines score_zlib.
if(TARGET score_zlib)
  return()
endif()

if(COMMAND score_use_system)
  score_use_system(_score_zlib_system ZLIB)
else()
  set(_score_zlib_system "${OSSIA_USE_SYSTEM_LIBRARIES}")
endif()
# The SDK links Qt and FFmpeg statically against its own zlib-ng: a second
# one in the same executable gives the same internal symbols twice, which the
# prefix of zlib-ng's public functions does not rename.
if(OSSIA_SDK)
  set(_score_zlib_system ON)
endif()

if(_score_zlib_system)
  if(NOT TARGET ZLIB::ZLIB)
    find_package(ZLIB QUIET)
  endif()
  if(TARGET ZLIB::ZLIB)
    add_library(score_zlib INTERFACE)
    target_link_libraries(score_zlib INTERFACE ZLIB::ZLIB)
  endif()
endif()

set(_zng "${CMAKE_CURRENT_LIST_DIR}/zlib-ng")
if(NOT TARGET score_zlib AND EXISTS "${_zng}/zlib.h.in")
  block()
    set(BUILD_SHARED_LIBS OFF)
    set(BUILD_TESTING OFF)
    set(ZLIB_COMPAT ON)
    # No `zlib` / `zlibstatic` targets: those names are another zlib's
    set(ZLIB_ALIASES OFF)
    set(ZLIB_SYMBOL_PREFIX "score_zng_")
    set(WITH_GZFILEOP OFF)
    set(WITH_NATIVE_INSTRUCTIONS OFF)
    set(SKIP_INSTALL_ALL ON)
    set(CMAKE_UNITY_BUILD OFF)
    add_subdirectory("${_zng}" "${CMAKE_BINARY_DIR}/3rdparty/zlib-ng" EXCLUDE_FROM_ALL)
  endblock()

  if(TARGET zlib-ng)
    set_target_properties(zlib-ng PROPERTIES
      C_VISIBILITY_PRESET hidden
      POSITION_INDEPENDENT_CODE ON
      UNITY_BUILD OFF)
    add_library(score_zlib INTERFACE)
    target_link_libraries(score_zlib INTERFACE zlib-ng)
    if(COMMAND score_register_license)
      score_register_license(zlib-ng URL "https://github.com/zlib-ng/zlib-ng" FILES "${_zng}/LICENSE.md")
    endif()
  endif()
endif()
