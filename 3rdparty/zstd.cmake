# zstd is not vendored. A build with OSSIA_SDK links the SDK's, the copy its
# static Qt links too; any other build links the system's. Code in score links
# score_zstd; 3rdparty/spz and Qt's FindWrapZSTD call find_package(zstd), which
# the redirect written at the end answers without importing a second copy.
if(TARGET score_zstd)
  return()
endif()

# zstd's config of a multithreaded build does find_dependency(Threads): found
# here first, Threads::Threads is not created inside the directory below.
find_package(Threads)

# The imported targets _t stands for, itself included, through the
# INTERFACE targets it links: zstd::libzstd links zstd::libzstd_static or
# _shared, the pkg-config fallback's target links PkgConfig::ZSTD.
function(_score_zstd_targets _t _out)
  set(_all ${_t})
  get_target_property(_type ${_t} TYPE)
  if(_type STREQUAL "INTERFACE_LIBRARY")
    get_target_property(_deps ${_t} INTERFACE_LINK_LIBRARIES)
    foreach(_d IN LISTS _deps)
      if(TARGET "${_d}" AND NOT _d STREQUAL "Threads::Threads")
        _score_zstd_targets("${_d}" _sub)
        list(APPEND _all ${_sub})
      endif()
    endforeach()
  endif()
  set(${_out} ${_all} PARENT_SCOPE)
endfunction()

# A static Qt has imported its zstd already, through WrapZSTD, in this
# directory: that is the one copy to link, the very target Qt links.
set(SCORE_ZSTD_TARGET)
set(_zstd_extra_inc)
if(TARGET WrapZSTD::WrapZSTD)
  get_target_property(_zstd_qt WrapZSTD::WrapZSTD INTERFACE_LINK_LIBRARIES)
  if(_zstd_qt MATCHES "^zstd::libzstd(_shared|_static)?$" AND TARGET ${_zstd_qt})
    set(SCORE_ZSTD_TARGET ${_zstd_qt})
  endif()
endif()
if(NOT SCORE_ZSTD_TARGET)
  # In the order Qt's FindWrapZSTD picks them
  foreach(_zstd_t zstd::libzstd_shared zstd::libzstd zstd::libzstd_static)
    if(TARGET ${_zstd_t})
      set(SCORE_ZSTD_TARGET ${_zstd_t})
      break()
    endif()
  endforeach()
endif()

if(NOT SCORE_ZSTD_TARGET)
  add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/../cmake/zstd" "${CMAKE_BINARY_DIR}/3rdparty/zstd")
  get_property(SCORE_ZSTD_TARGET GLOBAL PROPERTY SCORE_ZSTD_TARGET)
  get_property(_zstd_extra_inc GLOBAL PROPERTY SCORE_ZSTD_PKGCONFIG_INCLUDE_DIRS)
endif()

_score_zstd_targets(${SCORE_ZSTD_TARGET} _zstd_targets)

# The header that will be compiled against: the first of the target's own
# include directories that has one. find_path would search CMAKE_PREFIX_PATH
# before them and re-root them when cross-compiling.
set(SCORE_ZSTD_INCLUDE_DIR)
set(_zstd_inc_dirs)
foreach(_zstd_t IN LISTS _zstd_targets)
  get_target_property(_zstd_inc ${_zstd_t} INTERFACE_INCLUDE_DIRECTORIES)
  if(_zstd_inc)
    list(APPEND _zstd_inc_dirs ${_zstd_inc})
  endif()
endforeach()
foreach(_zstd_d IN LISTS _zstd_inc_dirs _zstd_extra_inc)
  if(EXISTS "${_zstd_d}/zstd.h")
    set(SCORE_ZSTD_INCLUDE_DIR "${_zstd_d}")
    break()
  endif()
endforeach()
if(NOT SCORE_ZSTD_INCLUDE_DIR AND NOT OSSIA_SDK)
  # pkg-config drops the compiler's implicit include directories (/usr/include)
  find_path(SCORE_ZSTD_INCLUDE_DIR zstd.h NO_CACHE)
endif()

# A build with OSSIA_SDK links the SDK's zstd and nothing else. What Qt
# imported before, or a zstd_DIR left in the cache, which find_package
# follows even with NO_DEFAULT_PATH, may name another one.
if(OSSIA_SDK)
  file(REAL_PATH "${OSSIA_SDK}" _zstd_sdk)
  set(_zstd_files)
  foreach(_zstd_t IN LISTS _zstd_targets)
    get_target_property(_zstd_cfgs ${_zstd_t} IMPORTED_CONFIGURATIONS)
    foreach(_zstd_p IMPORTED_LOCATION IMPORTED_IMPLIB)
      get_target_property(_zstd_f ${_zstd_t} ${_zstd_p})
      if(_zstd_f)
        list(APPEND _zstd_files "${_zstd_f}")
      endif()
      foreach(_zstd_c IN LISTS _zstd_cfgs)
        get_target_property(_zstd_f ${_zstd_t} ${_zstd_p}_${_zstd_c})
        if(_zstd_f)
          list(APPEND _zstd_files "${_zstd_f}")
        endif()
      endforeach()
    endforeach()
  endforeach()
  list(APPEND _zstd_files "${SCORE_ZSTD_INCLUDE_DIR}/zstd.h")
  foreach(_zstd_f IN LISTS _zstd_files)
    file(REAL_PATH "${_zstd_f}" _zstd_real)
    cmake_path(IS_PREFIX _zstd_sdk "${_zstd_real}" NORMALIZE _zstd_in_sdk)
    if(NOT _zstd_in_sdk OR NOT EXISTS "${_zstd_real}")
      message(FATAL_ERROR
        "zstd: ${SCORE_ZSTD_TARGET} uses ${_zstd_f}, which is not in the SDK "
        "in ${OSSIA_SDK}. A build with OSSIA_SDK links the SDK's zstd, never "
        "a system one: use an SDK that ships it, and remove from the cache a "
        "zstd_DIR that points elsewhere.")
    endif()
  endforeach()
endif()

# From the header that will be compiled against, whichever way it was found
set(SCORE_ZSTD_VERSION)
if(EXISTS "${SCORE_ZSTD_INCLUDE_DIR}/zstd.h")
  file(STRINGS "${SCORE_ZSTD_INCLUDE_DIR}/zstd.h" _zstd_v
       REGEX "^#define ZSTD_VERSION_(MAJOR|MINOR|RELEASE) +[0-9]+")
  string(REGEX REPLACE ".*MAJOR +([0-9]+).*MINOR +([0-9]+).*RELEASE +([0-9]+).*"
         "\\1.\\2.\\3" SCORE_ZSTD_VERSION "${_zstd_v}")
endif()

add_library(score_zstd INTERFACE)
target_link_libraries(score_zstd INTERFACE ${SCORE_ZSTD_TARGET})
message(STATUS "zstd ${SCORE_ZSTD_VERSION}: ${SCORE_ZSTD_TARGET} (${SCORE_ZSTD_INCLUDE_DIR})")

# Every later find_package(zstd) -- 3rdparty/spz, a static Qt's FindWrapZSTD in
# another directory -- finds this, which imports nothing: they see the target
# above. Without it, spz would download zstd 1.5.6 and build it, and a config
# importing both a static and a shared zstd would hand spz the static one.
file(WRITE "${CMAKE_FIND_PACKAGE_REDIRECTS_DIR}/zstd-config.cmake"
  "set(zstd_VERSION \"${SCORE_ZSTD_VERSION}\")\n")
file(WRITE "${CMAKE_FIND_PACKAGE_REDIRECTS_DIR}/zstd-config-version.cmake"
  "set(PACKAGE_VERSION \"${SCORE_ZSTD_VERSION}\")\nset(PACKAGE_VERSION_COMPATIBLE TRUE)\n")
