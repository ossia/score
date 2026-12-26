# nanoarrow and its IPC decoder, for the Dataset process's Feather / Arrow IPC
# reader. Built from its sources rather than through its CMakeLists, which
# builds static and shared variants side by side, installs them, and needs
# pkg-config's lz4. Symbols are prefixed (NANOARROW_NAMESPACE) and hidden, so
# that another nanoarrow loaded in the process cannot clash with this one.
if(TARGET score_nanoarrow)
  return()
endif()

set(_na "${CMAKE_CURRENT_LIST_DIR}/nanoarrow")
if(NOT EXISTS "${_na}/src/nanoarrow/nanoarrow.h")
  return()
endif()

include("${CMAKE_CURRENT_LIST_DIR}/lz4.cmake")

set(NANOARROW_VERSION_MAJOR 0)
set(NANOARROW_VERSION_MINOR 10)
set(NANOARROW_VERSION_PATCH 0)
set(NANOARROW_VERSION "0.10.0")
set(NANOARROW_NAMESPACE_DEFINE "#define NANOARROW_NAMESPACE ScoreNanoarrow")
set(_na_gen "${CMAKE_BINARY_DIR}/3rdparty/nanoarrow/src")
configure_file(
  "${_na}/src/nanoarrow/nanoarrow_config.h.in"
  "${_na_gen}/nanoarrow/nanoarrow_config.h")

add_library(score_nanoarrow STATIC
  "${_na}/src/nanoarrow/common/array.c"
  "${_na}/src/nanoarrow/common/schema.c"
  "${_na}/src/nanoarrow/common/array_stream.c"
  "${_na}/src/nanoarrow/common/utils.c"
  "${_na}/src/nanoarrow/ipc/codecs.c"
  "${_na}/src/nanoarrow/ipc/decoder.c"
  "${_na}/src/nanoarrow/ipc/reader.c"
  # ArrowIpcFooterInit / Reset, used to decode a footer, live with the encoder
  "${_na}/src/nanoarrow/ipc/encoder.c"
  "${_na}/thirdparty/flatcc/src/runtime/builder.c"
  "${_na}/thirdparty/flatcc/src/runtime/emitter.c"
  "${_na}/thirdparty/flatcc/src/runtime/refmap.c"
  "${_na}/thirdparty/flatcc/src/runtime/verifier.c"
)

target_include_directories(score_nanoarrow
  SYSTEM PUBLIC "${_na}/src" "${_na_gen}"
  PRIVATE "${_na}/thirdparty/flatcc/include")

# Empty NANOARROW_DLL: not exported from the plug-in that links it
target_compile_definitions(score_nanoarrow PUBLIC NANOARROW_DLL=)

set_target_properties(score_nanoarrow PROPERTIES
  C_STANDARD 11
  C_STANDARD_REQUIRED ON
  C_VISIBILITY_PRESET hidden
  POSITION_INDEPENDENT_CODE ON
  UNITY_BUILD OFF)
if(NOT MSVC)
  target_compile_options(score_nanoarrow PRIVATE -w)
endif()

# score's own zstd (3rdparty/zstd.cmake), always there
if(TARGET libzstd_static)
  set(_na_zstd libzstd_static)
elseif(TARGET zstd::libzstd_static)
  set(_na_zstd zstd::libzstd_static)
elseif(TARGET zstd::libzstd_shared)
  set(_na_zstd zstd::libzstd_shared)
endif()
if(_na_zstd)
  target_compile_definitions(score_nanoarrow PRIVATE NANOARROW_IPC_WITH_ZSTD)
  target_link_libraries(score_nanoarrow PRIVATE ${_na_zstd})
endif()

if(TARGET score_lz4)
  target_compile_definitions(score_nanoarrow PRIVATE NANOARROW_IPC_WITH_LZ4)
  target_link_libraries(score_nanoarrow PRIVATE score_lz4)
endif()

if(COMMAND score_register_license)
  score_register_license(nanoarrow URL "https://github.com/apache/arrow-nanoarrow" FILES "${_na}/LICENSE.txt")
endif()
