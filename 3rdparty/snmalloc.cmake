# Allocator of the score executable.
#   system   : the platform's malloc and operator new/delete.
#   snmalloc : snmalloc, local to the executable (src/app/Allocator). Shared
#              libraries and plug-ins keep the system malloc; on macOS the
#              executable's operator new/delete serve the whole process.
set(SCORE_ALLOCATOR "system" CACHE STRING "Allocator of the score executable: system or snmalloc")
set_property(CACHE SCORE_ALLOCATOR PROPERTY STRINGS system snmalloc)

# snmalloc's per-thread cache of chunks (ossia/snmalloc): log2 of the most it
# takes from the global range at a time, and of the largest block it keeps.
# Empty: snmalloc's default, 21 (2 MiB) for both. Each thread keeps the unused
# part of its last refill committed: 64 KiB refills hold 22 to 50 MB less
# than 2 MiB ones with ~25 threads, at the same speed (2026-12-18). The refill
# is at least log2 of the page size snmalloc is built for (16 on Linux arm64).
set(SCORE_SNMALLOC_LOCAL_CACHE_REFILL_BITS "16" CACHE STRING "snmalloc: log2 of a thread's chunk cache refill")
set(SCORE_SNMALLOC_LOCAL_CACHE_SIZE_BITS "" CACHE STRING "snmalloc: log2 of the largest block a thread's chunk cache keeps")

function(_score_snmalloc_cache_defs out)
  set(_d "")
  if(NOT SCORE_SNMALLOC_LOCAL_CACHE_REFILL_BITS STREQUAL "")
    list(APPEND _d SNMALLOC_LOCAL_CACHE_REFILL_BITS=${SCORE_SNMALLOC_LOCAL_CACHE_REFILL_BITS})
  endif()
  if(NOT SCORE_SNMALLOC_LOCAL_CACHE_SIZE_BITS STREQUAL "")
    list(APPEND _d SNMALLOC_LOCAL_CACHE_SIZE_BITS=${SCORE_SNMALLOC_LOCAL_CACHE_SIZE_BITS})
  endif()
  set(${out} "${_d}" PARENT_SCOPE)
endfunction()

# Builds the executable-local allocator (src/app/Allocator) into an
# executable target when SCORE_ALLOCATOR is snmalloc. On Windows it also
# stages, next to the executable, the score_alloc.dll its libc++.dll imports:
# score's own, or the SDK's when score uses the system allocator, so that a
# build directory switched from one to the other does not keep a stale one.
function(score_target_use_allocator target)
  if(MINGW)
    _score_stage_allocator_dll(${target})
  endif()
  if(NOT SCORE_ALLOCATOR STREQUAL "snmalloc")
    return()
  endif()

  if(WIN32)
    # score_alloc.dll holds the heap; the module's own malloc family is
    # mapped onto it by the same shim as add-ons get.
    _score_alloc_windows_dll()
    set(_shim "${SCORE_ROOT_SOURCE_DIR}/cmake/score_alloc_shim.cpp")
    target_sources(${target} PRIVATE "${_shim}")
    set_source_files_properties("${_shim}" TARGET_DIRECTORY ${target} PROPERTIES
      SKIP_UNITY_BUILD_INCLUSION ON
      SKIP_PRECOMPILE_HEADERS ON
      INCLUDE_DIRECTORIES "${SCORE_ROOT_SOURCE_DIR}/src/lib")
    # An explicit import: the DLL is loaded before the module's first malloc.
    target_link_libraries(${target} PRIVATE score_alloc)
    return()
  endif()
  set(_src "${SCORE_ROOT_SOURCE_DIR}/src/app/Allocator/ScoreAllocator.cpp")
  target_sources(${target} PRIVATE
    "${_src}"
    "${SCORE_ROOT_SOURCE_DIR}/src/app/Allocator/ScorePAL.hpp")
  # Foreign frees go to the process's free(), found with dlsym.
  target_link_libraries(${target} PRIVATE ${CMAKE_DL_LIBS})
  if(NOT APPLE AND SCORE_READELF)
    # What the configure check verified, on the linked executable: no shared
    # C++ runtime, whatever flags or link options brought it in.
    add_custom_command(TARGET ${target} POST_BUILD
      COMMAND "${CMAKE_COMMAND}" "-DBINARY=$<TARGET_FILE:${target}>"
              "-DREADELF=${SCORE_READELF}"
              -P "${SCORE_ROOT_SOURCE_DIR}/cmake/ScoreCheckStaticCxxRuntime.cmake"
      VERBATIM)
  endif()

  set(_defs "SNMALLOC_EXPORT=" SNMALLOC_USE_WAIT_ON_ADDRESS=1)
  _score_snmalloc_cache_defs(_cache_defs)
  list(APPEND _defs ${_cache_defs})
  set(_opts
    -isystem "${SCORE_SNMALLOC_INCLUDE_DIR}"
    -fvisibility=hidden
    -fvisibility-inlines-hidden)
  if(APPLE)
    if(CMAKE_OSX_ARCHITECTURES MATCHES "x86_64"
       OR (NOT CMAKE_OSX_ARCHITECTURES AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64"))
      list(APPEND _opts -mcx16)
    endif()
  else()
    # Thread teardown through pthread keys: the default, __cxa_thread_atexit,
    # takes glibc's loader lock on a thread's first allocation, which waits
    # for any dlopen() in progress (plug-in scan).
    # The pagemap (256 GiB on x86-64) is reserved inaccessible and committed
    # where used: jack1 clients mlockall(MCL_CURRENT) without MCL_ONFAULT,
    # which would otherwise fault all of it in (ossia/snmalloc).
    list(APPEND _defs
      SNMALLOC_PAGEMAP_COMMIT_ON_DEMAND
      SNMALLOC_USE_PTHREAD_DESTRUCTORS
      SNMALLOC_HAS_LINUX_FUTEX_H
      SNMALLOC_HAS_LINUX_RANDOM_H
      SNMALLOC_PLATFORM_HAS_GETENTROPY)
    list(APPEND _opts -ftls-model=initial-exec)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
      list(APPEND _opts -mcx16 -mprfchw)
    elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$")
      # 64 KiB is the largest arm64 page: one build runs on 4, 16 and 64 KiB kernels.
      list(APPEND _defs SNMALLOC_PAGESIZE=65536)
    endif()
  endif()

  set_source_files_properties("${_src}" TARGET_DIRECTORY ${target} PROPERTIES
    SKIP_UNITY_BUILD_INCLUSION ON
    SKIP_PRECOMPILE_HEADERS ON
    COMPILE_DEFINITIONS "${_defs}"
    COMPILE_OPTIONS "${_opts}")
endfunction()

# llvm-mingw: the runtime DLLs of the target architecture. The compiler's own
# bin/ holds those of the host, which differ when cross-compiling to ARM64.
function(_score_mingw_target_runtime_dir out)
  get_filename_component(_cxx_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
  execute_process(COMMAND "${CMAKE_CXX_COMPILER}" -print-target-triple
                  OUTPUT_VARIABLE _triple OUTPUT_STRIP_TRAILING_WHITESPACE
                  RESULT_VARIABLE _rc)
  set(_dir "${_cxx_dir}")
  if(NOT _rc AND _triple MATCHES "^([^-]+)-")
    set(_target_dir "${_cxx_dir}/../${CMAKE_MATCH_1}-w64-mingw32/bin")
    if(EXISTS "${_target_dir}/libc++.dll")
      get_filename_component(_dir "${_target_dir}" ABSOLUTE)
    endif()
  endif()
  set(${out} "${_dir}" PARENT_SCOPE)
endfunction()

# Windows: copies the score_alloc.dll that goes with the build's allocator
# next to the executable, on every build.
function(_score_stage_allocator_dll target)
  if(SCORE_ALLOCATOR STREQUAL "snmalloc")
    _score_alloc_windows_dll()
    set(_dll "$<TARGET_FILE:score_alloc>")
  else()
    _score_mingw_target_runtime_dir(_rt)
    if(NOT EXISTS "${_rt}/score_alloc.dll")
      return() # a stock runtime: libc++.dll imports no score_alloc.dll
    endif()
    set(_dll "${_rt}/score_alloc.dll")
  endif()
  add_custom_target(${target}_stage_score_alloc
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${_dll}" "$<TARGET_FILE_DIR:${target}>"
    VERBATIM)
  set_target_properties(${target}_stage_score_alloc PROPERTIES FOLDER "Tests")
  add_dependencies(${target} ${target}_stage_score_alloc)
endfunction()

# Windows: score_alloc.dll, built once, next to every module that uses it.
function(_score_alloc_windows_dll)
  if(TARGET score_alloc)
    return()
  endif()
  set(_dir "${SCORE_ROOT_SOURCE_DIR}/src/app/Allocator")
  add_library(score_alloc SHARED
    "${_dir}/ScoreAllocatorWindows.cpp"
    "${_dir}/score_alloc.def"
    "${_dir}/ScorePAL.hpp"
    "${SCORE_ROOT_SOURCE_DIR}/src/lib/score/tools/AllocatorABIWindows.hpp")
  target_include_directories(score_alloc PRIVATE "${SCORE_ROOT_SOURCE_DIR}/src/lib")
  set_target_properties(score_alloc PROPERTIES
    PREFIX ""
    OUTPUT_NAME score_alloc
    UNITY_BUILD OFF
    DISABLE_PRECOMPILE_HEADERS ON)
  target_compile_definitions(score_alloc PRIVATE
    "SNMALLOC_EXPORT="
    SNMALLOC_USE_WAIT_ON_ADDRESS=1
    _WIN32_WINNT=0x0A00 WINVER=0x0A00 NOMINMAX WIN32_LEAN_AND_MEAN)
  _score_snmalloc_cache_defs(_cache_defs)
  target_compile_definitions(score_alloc PRIVATE ${_cache_defs})
  # libc++.dll imports operator new/delete from this DLL: it must not import
  # libc++.dll itself, so no C++ runtime, exceptions or RTTI. Its frames keep
  # unwind tables, for the std::bad_alloc that libc++.dll throws through them.
  target_compile_options(score_alloc PRIVATE
    -isystem "${SCORE_SNMALLOC_INCLUDE_DIR}"
    -fno-exceptions -funwind-tables -fno-threadsafe-statics -fno-rtti
    -fno-stack-protector)
  if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
    target_compile_options(score_alloc PRIVATE -mcx16)
  endif()
  target_link_options(score_alloc PRIVATE -nostdlib++)
  target_link_libraries(score_alloc PRIVATE kernel32 mincore ntdll synchronization bcrypt)
endfunction()

if(SCORE_DISABLE_SNMALLOC)
  set(SCORE_ALLOCATOR "system" CACHE STRING "" FORCE)
endif()

if(NOT SCORE_ALLOCATOR STREQUAL "snmalloc")
  return()
endif()

# The executable must contain every C++ runtime and Qt allocation site:
# a shared libc++/libstdc++ or Qt would grow buffers allocated here with
# their own operator new.
set(_score_alloc_refused "")
get_filename_component(_score_cxx_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
if(NOT ((UNIX AND NOT EMSCRIPTEN AND NOT ANDROID AND (APPLE OR CMAKE_SYSTEM_NAME STREQUAL "Linux"))
        OR (MINGW AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")))
  set(_score_alloc_refused "it is only implemented for Linux, macOS and Windows with llvm-mingw")
elseif(SCORE_HAS_SANITIZERS)
  set(_score_alloc_refused "sanitizers intercept malloc")
elseif(NOT SCORE_STATIC_QT OR NOT SCORE_STATIC_PLUGINS)
  set(_score_alloc_refused "it needs static Qt and static plug-ins")
elseif(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/snmalloc/src/snmalloc/snmalloc.h")
  set(_score_alloc_refused "the 3rdparty/snmalloc submodule is missing")
elseif(MINGW)
  # The SDK's libc++.dll of the target architecture must export operator
  # new/delete as forwarders to score_alloc.dll (ossia/sdk): with a stock one
  # C++ allocations stay on UCRT, and libc++'s out-of-line string growth frees
  # score's blocks with UCRT. The nothrow operator new may stay in libc++.dll
  # (it calls the forwarded throwing one).
  _score_mingw_target_runtime_dir(_score_rt)
  find_program(SCORE_LLVM_READOBJ llvm-readobj HINTS "${_score_cxx_dir}")
  set(_score_rt_exports "")
  if(SCORE_LLVM_READOBJ AND EXISTS "${_score_rt}/libc++.dll")
    execute_process(COMMAND "${SCORE_LLVM_READOBJ}" --coff-exports "${_score_rt}/libc++.dll"
                    OUTPUT_VARIABLE _score_rt_exports)
  endif()
  set(_score_unforwarded "")
  foreach(_op _Znwy _Znay _ZnwySt11align_val_t _ZnaySt11align_val_t
              _ZdlPv _ZdaPv _ZdlPvy _ZdaPvy _ZdlPvRKSt9nothrow_t _ZdaPvRKSt9nothrow_t
              _ZdlPvSt11align_val_t _ZdaPvSt11align_val_t
              _ZdlPvySt11align_val_t _ZdaPvySt11align_val_t
              _ZdlPvSt11align_val_tRKSt9nothrow_t _ZdaPvSt11align_val_tRKSt9nothrow_t)
    if(NOT _score_rt_exports MATCHES "Name: ${_op}\n[ \t]*ForwardedTo: score_alloc\\.${_op}\n")
      list(APPEND _score_unforwarded ${_op})
    endif()
  endforeach()
  if(NOT SCORE_LLVM_READOBJ)
    set(_score_alloc_refused "llvm-readobj was not found next to the compiler, to check its libc++.dll")
  elseif(NOT EXISTS "${_score_rt}/libc++.dll" OR NOT EXISTS "${_score_rt}/score_alloc.dll")
    set(_score_alloc_refused "no libc++.dll and score_alloc.dll in ${_score_rt}: the SDK does not provide a forwarding C++ runtime for this target")
  elseif(_score_unforwarded)
    set(_score_alloc_refused "${_score_rt}/libc++.dll does not forward ${_score_unforwarded} to score_alloc.dll: a stock libc++, or an SDK without ossia/sdk's forwarding runtime for this target")
  endif()
else()
  # Linux, macOS: a shared C++ runtime (clang's default on Linux) grows and
  # frees strings out of line with the system allocator.
  if(NOT APPLE)
    set(_score_static_rt_dir "${CMAKE_BINARY_DIR}/CMakeFiles/score_static_cxx_runtime")
    file(WRITE "${_score_static_rt_dir}/main.cpp" [=[
#include <sstream>
#include <string>
int main(int argc, char**) {
  std::istringstream in{"a line"};
  std::string s(static_cast<std::size_t>(argc), 'x');
  std::getline(in, s);
  return int(s.size());
}
]=])
    try_compile(_score_static_rt_ok
      SOURCES "${_score_static_rt_dir}/main.cpp"
      CMAKE_FLAGS "-DCMAKE_CXX_STANDARD_LIBRARIES=${CMAKE_CXX_STANDARD_LIBRARIES}"
      COPY_FILE "${_score_static_rt_dir}/probe"
      OUTPUT_VARIABLE _score_static_rt_log)
    get_filename_component(_score_cxx_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
    find_program(SCORE_READELF NAMES llvm-readelf readelf HINTS "${_score_cxx_dir}")
    set(_score_static_rt_needed "")
    if(_score_static_rt_ok AND SCORE_READELF)
      execute_process(COMMAND "${SCORE_READELF}" -d "${_score_static_rt_dir}/probe"
                      OUTPUT_VARIABLE _score_static_rt_dynamic)
      string(REGEX MATCHALL "\\[lib(std)?c\\+\\+\\.so[^]]*\\]" _score_static_rt_needed
             "${_score_static_rt_dynamic}")
    endif()
    if(NOT _score_static_rt_ok OR NOT SCORE_READELF)
      set(_score_alloc_refused "a C++ probe did not link or readelf was not found, to check the C++ runtime")
    elseif(_score_static_rt_needed)
      set(_score_alloc_refused "it needs a static C++ runtime (-static-libstdc++ in CMAKE_EXE_LINKER_FLAGS), the executable links ${_score_static_rt_needed}")
    endif()
  endif()
endif()
if(_score_alloc_refused)
  message(FATAL_ERROR "SCORE_ALLOCATOR=snmalloc: ${_score_alloc_refused}.")
endif()

set(SCORE_SNMALLOC_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/snmalloc/src"
    CACHE INTERNAL "")
