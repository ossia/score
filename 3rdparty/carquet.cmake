# carquet, for the Dataset process's Parquet reader: through its own
# CMakeLists, with every codec it would otherwise look for or download given
# here. zstd is score's; zlib and lz4 are the system's (or the SDK's), and when
# one is missing a stand-in (3rdparty/carquet-stubs) fails its codec: the
# reader then refuses the files that use it, and reads the others. Snappy is
# carquet's own; brotli is left out.
if(TARGET carquet)
  return()
endif()

set(_cq "${CMAKE_CURRENT_LIST_DIR}/carquet")
if(NOT EXISTS "${_cq}/include/carquet/carquet.h")
  return()
endif()

include("${CMAKE_CURRENT_LIST_DIR}/lz4.cmake")

if(TARGET libzstd_static)
  set(_cq_zstd libzstd_static)
elseif(TARGET zstd::libzstd_static)
  set(_cq_zstd zstd::libzstd_static)
elseif(TARGET zstd::libzstd_shared)
  set(_cq_zstd zstd::libzstd_shared)
else()
  message(WARNING "carquet: no zstd target, Parquet files will not be read")
  return()
endif()

set(_cq_stubs "${CMAKE_CURRENT_LIST_DIR}/carquet-stubs")

if(NOT TARGET ZLIB::ZLIB AND NOT (WIN32 AND NOT MINGW))
  find_package(ZLIB QUIET)
endif()
if(TARGET ZLIB::ZLIB)
  set(_cq_zlib ZLIB::ZLIB)
  set(SCORE_CARQUET_HAS_ZLIB 1)
else()
  add_library(score_carquet_zlib_stub STATIC "${_cq_stubs}/zlib/zlib_stub.c")
  target_include_directories(score_carquet_zlib_stub PUBLIC "${_cq_stubs}/zlib")
  set(_cq_zlib score_carquet_zlib_stub)
  set(SCORE_CARQUET_HAS_ZLIB 0)
endif()

if(TARGET score_lz4)
  set(_cq_lz4 score_lz4)
  set(SCORE_CARQUET_HAS_LZ4 1)
else()
  add_library(score_carquet_lz4_stub STATIC "${_cq_stubs}/lz4/lz4_stub.c")
  target_include_directories(score_carquet_lz4_stub PUBLIC "${_cq_stubs}/lz4")
  set(_cq_lz4 score_carquet_lz4_stub)
  set(SCORE_CARQUET_HAS_LZ4 0)
endif()

foreach(_t score_carquet_zlib_stub score_carquet_lz4_stub)
  if(TARGET ${_t})
    set_target_properties(${_t} PROPERTIES
      C_VISIBILITY_PRESET hidden
      POSITION_INDEPENDENT_CODE ON
      UNITY_BUILD OFF)
  endif()
endforeach()

block()
  set(CARQUET_BUILD_SHARED OFF)
  set(CARQUET_BUILD_CLI OFF)
  set(CARQUET_BUILD_TESTS OFF)
  set(CARQUET_BUILD_EXAMPLES OFF)
  set(CARQUET_BUILD_BENCHMARKS OFF)
  set(CARQUET_BUILD_INTEROP OFF)
  set(CARQUET_BUNDLE_DEPS OFF)
  set(CARQUET_ENABLE_BROTLI OFF)
  set(CARQUET_NATIVE_ARCH OFF)
  set(CARQUET_ZSTD_TARGET ${_cq_zstd})
  set(CARQUET_ZLIB_TARGET ${_cq_zlib})
  set(CARQUET_LZ4_TARGET ${_cq_lz4})
  # Nothing is downloaded. OpenMP would only serve its batch reader, and would
  # make the plug-in depend on an OpenMP runtime.
  set(FETCHCONTENT_FULLY_DISCONNECTED ON)
  set(CMAKE_DISABLE_FIND_PACKAGE_OpenMP ON)
  set(CMAKE_UNITY_BUILD OFF)
  set(BUILD_SHARED_LIBS OFF)

  # carquet forces CMAKE_AR / CMAKE_RANLIB in the cache for its LTO builds
  set(_cq_ar "${CMAKE_AR}")
  set(_cq_ranlib "${CMAKE_RANLIB}")
  add_subdirectory("${_cq}" "${CMAKE_BINARY_DIR}/3rdparty/carquet" EXCLUDE_FROM_ALL)
  if(NOT "${CMAKE_AR}" STREQUAL "${_cq_ar}")
    set(CMAKE_AR "${_cq_ar}" CACHE FILEPATH "Archiver" FORCE)
  endif()
  if(NOT "${CMAKE_RANLIB}" STREQUAL "${_cq_ranlib}")
    set(CMAKE_RANLIB "${_cq_ranlib}" CACHE FILEPATH "Ranlib" FORCE)
  endif()
endblock()

if(NOT TARGET carquet)
  return()
endif()

set_target_properties(carquet PROPERTIES
  C_VISIBILITY_PRESET hidden
  POSITION_INDEPENDENT_CODE ON
  UNITY_BUILD OFF)
# Its Release flags have -flto=auto: LTO objects in a static library need the
# final link of each plug-in and test to be an LTO link of the same compiler,
# which score does not ask of its toolchains.
if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU" AND NOT CMAKE_C_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
  target_compile_options(carquet PRIVATE -fno-lto -w)
endif()

if(COMMAND score_register_license)
  score_register_license(carquet URL "https://github.com/Vitruves/carquet" FILES "${_cq}/LICENSE")
endif()
