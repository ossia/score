# Allocator of the score executable.
#   system   : the platform's malloc and operator new/delete.
#   snmalloc : snmalloc, local to the executable (src/app/Allocator). Shared
#              libraries and plug-ins keep the system malloc; on macOS the
#              executable's operator new/delete serve the whole process.
set(SCORE_ALLOCATOR "system" CACHE STRING "Allocator of the score executable: system or snmalloc")
set_property(CACHE SCORE_ALLOCATOR PROPERTY STRINGS system snmalloc)

# Builds the executable-local allocator (src/app/Allocator) into an
# executable target. No-op unless SCORE_ALLOCATOR is snmalloc.
function(score_target_use_allocator target)
  if(NOT SCORE_ALLOCATOR STREQUAL "snmalloc")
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
if(NOT (UNIX AND NOT EMSCRIPTEN AND NOT ANDROID AND (APPLE OR CMAKE_SYSTEM_NAME STREQUAL "Linux")))
  set(_score_alloc_refused "it is only implemented for Linux and macOS")
elseif(SCORE_HAS_SANITIZERS)
  set(_score_alloc_refused "sanitizers intercept malloc")
elseif(NOT SCORE_STATIC_QT OR NOT SCORE_STATIC_PLUGINS)
  set(_score_alloc_refused "it needs static Qt and static plug-ins")
elseif(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/snmalloc/src/snmalloc/snmalloc.h")
  set(_score_alloc_refused "the 3rdparty/snmalloc submodule is missing")
elseif(NOT MINGW)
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
