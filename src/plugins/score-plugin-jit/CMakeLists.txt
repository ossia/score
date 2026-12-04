project(score_plugin_jit LANGUAGES CXX)

if(NOT APPLE)
  if(CMAKE_SYSTEM_PROCESSOR MATCHES arm)
    return()
  endif()
endif()

if(SCORE_FAST_DEV_BUILD)
  return()
endif()

# Find dependencies
find_package(LLVM PATHS ${LLVM_DIR})

if(NOT LLVM_FOUND)
  message(" -- LLVM was not found, skipping JIT plug-in")
  return()
endif()

if(LLVM_VERSION VERSION_GREATER_EQUAL "20.0")
  message(" -- LLVM version: ${LLVM_VERSION}")
  # LLVM 20 required for EHFrameRegistrationPlugin
else()
  message(" -- LLVM Version ${LLVM_VERSION} incompatible, skipping JIT plug-in")
  return()
endif()

# Clang and Polly are searched next to the LLVM that was found first: with
# several LLVMs installed (a distribution's and apt.llvm.org's, say) the default
# search can find another version's, which does not link with this LLVM.
# LLVM_DIR is the directory find_package(LLVM) found LLVMConfig.cmake in.
set(_score_jit_llvm_cmake_dirs
  "${LLVM_DIR}"
  "${LLVM_DIR}/.."
  "${LLVM_INSTALL_PREFIX}/lib/cmake"
  "${LLVM_INSTALL_PREFIX}/lib64/cmake"
)
find_package(Clang CONFIG QUIET NO_DEFAULT_PATH
  PATHS ${_score_jit_llvm_cmake_dirs}
  PATH_SUFFIXES clang Clang
)
if(NOT Clang_FOUND)
  find_package(Clang CONFIG)
  if(Clang_FOUND)
    message(WARNING
      "Clang was not found next to LLVM ${LLVM_PACKAGE_VERSION} (${LLVM_DIR}) "
      "but in ${Clang_DIR}: set Clang_DIR if it is another version's.")
  endif()
endif()
if(NOT Clang_FOUND)
  message(" -- libclang was not found, skipping JIT plug-in")
  return()
endif()
message(" -- Clang: ${Clang_DIR}")

find_package(Polly CONFIG QUIET NO_DEFAULT_PATH
  PATHS ${_score_jit_llvm_cmake_dirs}
  PATH_SUFFIXES polly Polly
)
if(NOT Polly_FOUND)
  find_package(Polly CONFIG)
endif()
if(NOT Polly_FOUND)
  message(" -- Polly was not found, not all optimizations may be available")
endif()

# Based on the code in
# https://github.com/weliveindetail/JitFromScratch

# General initialization
score_common_setup()

# Source files
set(HDRS
    JitCpp/AddonCompiler.hpp
    JitCpp/JitBuildTree.hpp
    JitCpp/EditScript.hpp
    JitCpp/ClangDriver.hpp
    JitCpp/JitModel.hpp
    JitCpp/JitOptions.hpp
    JitCpp/JitPlatform.hpp
    JitCpp/JitSearchPaths.hpp
    JitCpp/JitUtils.hpp
    JitCpp/ApplicationPlugin.hpp
    JitCpp/MetadataGenerator.hpp
    JitCpp/Compiler/Compiler.hpp
    JitCpp/Compiler/Driver.hpp
    JitCpp/Compiler/MinGWCOFFPlatform.hpp

    Bytebeat/Bytebeat.hpp
    Bytebeat/BytebeatCodegen.hpp
    Expr2/Expr2.hpp

    score_plugin_jit.hpp
)

set(SRCS
    JitCpp/Compiler/Compiler.cpp
    JitCpp/Compiler/MinGWCOFFPlatform.cpp
    JitCpp/AddonCompiler.cpp
    JitCpp/JitBuildTree.cpp
    JitCpp/JitModel.cpp
    JitCpp/ApplicationPlugin.cpp

    Bytebeat/Bytebeat.cpp
    Bytebeat/BytebeatCodegen.cpp
    Expr2/Expr2.cpp

    score_plugin_jit.cpp

    # Note: has to be last as it uses some macros that conflicts with Qt's
    # which we have to #undef, which can break unity builds
    JitCpp/ClangDriver.cpp
)

# MinGWCOFFPlatform.cpp includes llvm/BinaryFormat/COFF.h, whose SectionCharacteristics
# enum collides with <windows.h>'s IMAGE_SCN_* macros. In a unity build it can be
# concatenated after a sibling that pulls in <windows.h>, breaking COFF.h. Compile
# it on its own so its include order is self-contained.
set_source_files_properties(
    JitCpp/Compiler/MinGWCOFFPlatform.cpp
    PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)

add_library(${PROJECT_NAME} ${SRCS} ${HDRS})
if(TARGET score_plugin_gfx)
  set(HDRS ${HDRS} Texgen/Texgen.hpp)
  target_sources(${PROJECT_NAME} PRIVATE Texgen/Texgen.hpp Texgen/Texgen.cpp)
  target_link_libraries(${PROJECT_NAME} PRIVATE score_plugin_gfx)
endif()

if(TARGET score_plugin_avnd)
  set(HDRS ${HDRS} JitCpp/AvndJit.hpp)
  target_sources(${PROJECT_NAME} PRIVATE JitCpp/AvndJit.hpp JitCpp/AvndJit.cpp)
  target_link_libraries(${PROJECT_NAME} PRIVATE score_plugin_avnd)
endif()


# LLVM definitions
separate_arguments(LLVM_DEFINITIONS)

# Project-specific definitions
target_include_directories(score_plugin_jit PUBLIC
    ${LLVM_INCLUDE_DIRS}
)
target_compile_definitions(score_plugin_jit PUBLIC
    ${LLVM_DEFINITIONS}
)

if("${LLVM_PACKAGE_VERSION}" MATCHES "(.*)svn")
  set(LLVM_PACKAGE_VERSION "${CMAKE_MATCH_1}")
endif()

target_compile_definitions(score_plugin_jit
  PUBLIC
    SCORE_LLVM_VERSION="${LLVM_PACKAGE_VERSION}"
    SCORE_ROOT_SOURCE_DIR="${SCORE_ROOT_SOURCE_DIR}"
    SCORE_ROOT_BINARY_DIR="${SCORE_ROOT_BINARY_DIR}"
)

# Clang dependencies
find_library(CLANG_REWRITE_FRONTEND_LIB clangRewriteFrontend)
if(LLVM_VERSION VERSION_LESS "10.*" OR (UNIX AND NOT APPLE AND SCORE_DEPLOYMENT_BUILD AND ${CLANG_REWRITE_FRONTEND_LIB}) OR OSSIA_SDK)
  set(CLANG_LIBS
    clangBasic
    clangCodeGen
    clangDriver
    clangFrontend
    clangFrontendTool
    clangRewriteFrontend
    clangStaticAnalyzerFrontend
    clangParse
    clangSerialization
    clangSema
    clangEdit
    clangStaticAnalyzerCheckers
    clangASTMatchers
    clangStaticAnalyzerCore
    clangAnalysis
    clangAST
    clangRewrite
    clangLex
    clangCrossTU
    clangIndex
  )

  if(LLVM_VERSION VERSION_LESS "16.*")
    set(CLANG_LIBS ${CLANG_LIBS} clangARCMigrate)
  endif()
else()
  set(CLANG_LIBS
      clang
      clang-cpp
  )
endif()

if(Polly_FOUND)
  set(POLLY_LIBS Polly PollyISL)
  if(LLVM_VERSION VERSION_LESS "13.*")
    set(POLLY_LIBS ${POLLY_LIBS} PollyPPCG)
  endif()
endif()

llvm_map_components_to_libnames(LLVM_LIBS
  all
)

if("${LLVM_LIBS}" STREQUAL "")
  set(LLVM_LIBS "${LLVM_AVAILABLE_LIBS}")
  list(REMOVE_ITEM LLVM_LIBS LTO)
  list(REMOVE_ITEM LLVM_LIBS OptRemarks)
  list(REMOVE_ITEM LLVM_LIBS Remarks)
endif()

if("${LLVM_LIBS}" STREQUAL "")
  set(LLVM_LIBS LLVM)
endif()

list(FIND LLVM_LIBS LLVM LLVM_HAS_SHARED_LIBS)
if("${LLVM_HAS_SHARED_LIBS}" GREATER 0)
  set(LLVM_LIBS LLVM)
endif()

if(TARGET score_plugin_media)
  get_target_property(LIBS score_plugin_media LINK_LIBRARIES)
  list (FIND LIBS "/usr/local/lib/libfaust.so" _index)
  if (${_index} GREATER -1)
    set(LLVM_LIBS LLVM)
  endif()
endif()

# We have a dynamic libLLVM.so, we don't want to link against Polly
if("${LLVM_LIBS}" STREQUAL "LLVM")
  unset(POLLY_LIBS)
endif()

if(WIN32)
  list(REMOVE_ITEM LLVM_LIBS LTO)
  list(REMOVE_ITEM LLVM_LIBS OptRemarks)
  target_link_libraries(score_plugin_jit PUBLIC -Wl,--start-group ${LLVM_LIBS} ${CLANG_LIBS} -Wl,--end-group)
elseif(APPLE)
  target_link_libraries(score_plugin_jit PUBLIC ${CLANG_LIBS} ${POLLY_LIBS} ${LLVM_LIBS})
else()
  target_link_libraries(score_plugin_jit PUBLIC -Wl,--start-group ${CLANG_LIBS} ${POLLY_LIBS} ${LLVM_LIBS} -Wl,--end-group)

  # Also hides the static LLVM's global-namespace names (cl::opt, pass IDs),
  # which the version script cannot match.
  file(GLOB _llvm_archives RELATIVE "${LLVM_LIBRARY_DIR}"
    "${LLVM_LIBRARY_DIR}/libLLVM*.a" "${LLVM_LIBRARY_DIR}/libclang*.a"
    "${LLVM_LIBRARY_DIR}/libPolly*.a" "${LLVM_LIBRARY_DIR}/liblld*.a")
  if(_llvm_archives)
    list(JOIN _llvm_archives ":" _llvm_archives)
    target_link_options(score_plugin_jit PUBLIC "LINKER:--exclude-libs,${_llvm_archives}")
  endif()
endif()

# Code generation
score_generate_command_list_file(${PROJECT_NAME} "${HDRS}")

# Link
target_link_libraries(${PROJECT_NAME} PUBLIC score_lib_process score_plugin_library score_plugin_engine)

# Target-specific options
setup_score_plugin(${PROJECT_NAME})

# Without an installed SDK, the JIT compiles against this build tree. Its
# include directories and definitions are those CMake gives to a target linking
# all of score's own libraries and plug-ins, whose headers an SDK's
# include/score holds, plus the definitions the JIT plug-in itself is compiled
# with, transitive over what it links: the compiled code then agrees with the
# host on the layout of every type.
# Deferred to the end of the configuration, once every plug-in is declared.
#
# The definitions differ between configurations (NDEBUG, QT_NO_DEBUG...):
# multi-configuration generators get one header per configuration, in a
# directory only the compilation of that configuration searches. Only
# JitBuildTree.cpp includes it, so the directory stays private and no header
# an SDK installs refers to it.
get_property(_jit_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(_jit_multi_config)
  target_include_directories(score_plugin_jit PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}/build_tree/$<CONFIG>")
endif()

# The -D and -U of a command line, escaped for a generator expression
function(_score_jit_flag_definitions _out _cmdline)
  separate_arguments(_args NATIVE_COMMAND "${_cmdline}")
  list(FILTER _args INCLUDE REGEX "^-[DU].")
  list(TRANSFORM _args REPLACE ">" "$<ANGLE-R>")
  list(TRANSFORM _args REPLACE "," "$<COMMA>")
  set(${_out} "${_args}" PARENT_SCOPE)
endfunction()

function(score_jit_write_build_tree_flags)
  get_property(_jit_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
  set(_targets score_plugin_jit)
  foreach(_t IN LISTS SCORE_LIBRARIES_LIST SCORE_PLUGINS_LIST)
    if(NOT TARGET "${_t}")
      continue()
    endif()
    get_target_property(_dir "${_t}" SOURCE_DIR)
    foreach(_root "${SCORE_ROOT_SOURCE_DIR}/src/lib" "${SCORE_ROOT_SOURCE_DIR}/src/plugins")
      cmake_path(IS_PREFIX _root "${_dir}" NORMALIZE _core)
      if(_core)
        list(APPEND _targets "${_t}")
        break()
      endif()
    endforeach()
  endforeach()
  list(REMOVE_DUPLICATES _targets)

  set(_incs "$<TARGET_PROPERTY:score_plugin_jit,INCLUDE_DIRECTORIES>")
  set(_defs "$<TARGET_PROPERTY:score_plugin_jit,COMPILE_DEFINITIONS>")
  foreach(_t IN LISTS _targets)
    list(APPEND _incs "$<TARGET_PROPERTY:${_t},INTERFACE_INCLUDE_DIRECTORIES>")
    list(APPEND _defs "$<TARGET_PROPERTY:${_t},INTERFACE_COMPILE_DEFINITIONS>")
  endforeach()

  # A target's export macro is its own: in the compiled code it would mark the
  # declarations of that target as defined there.
  set(_defs "$<FILTER:${_defs},EXCLUDE,_EXPORTS(=.*)?$>")

  # Definitions given as flags, e.g. NDEBUG in CMAKE_CXX_FLAGS_RELEASE. A single
  # configuration generator only has CMAKE_BUILD_TYPE's.
  if(_jit_multi_config)
    set(_configs ${CMAKE_CONFIGURATION_TYPES})
  else()
    set(_configs ${CMAKE_BUILD_TYPE})
  endif()
  _score_jit_flag_definitions(_flags "${CMAKE_CXX_FLAGS}")
  foreach(_c IN LISTS _configs)
    string(TOUPPER "${_c}" _C)
    _score_jit_flag_definitions(_config_flags "${CMAKE_CXX_FLAGS_${_C}}")
    if(_config_flags)
      list(APPEND _flags "$<$<CONFIG:${_c}>:${_config_flags}>")
    endif()
  endforeach()
  list(APPEND _flags
      "$<FILTER:$<TARGET_PROPERTY:score_plugin_jit,COMPILE_OPTIONS>,INCLUDE,^-[DU].>")

  get_target_property(_bin score_plugin_jit BINARY_DIR)
  if(_jit_multi_config)
    set(_out "${_bin}/build_tree/$<CONFIG>/score_plugin_jit_build_tree.hpp")
  else()
    set(_out "${_bin}/score_plugin_jit_build_tree.hpp")
  endif()
  set(_sep ")__\"$<COMMA>\n    R\"__(")
  # file(GENERATE) evaluates once per enabled language and configuration: the
  # C++ evaluation is the one the JIT compiles with, e.g. NOMINMAX is C++-only
  # on Windows.
  file(GENERATE
    OUTPUT "${_out}"
    CONTENT "#pragma once
// Generated by score_jit_write_build_tree_flags in score-plugin-jit/CMakeLists.txt

namespace Jit::build_tree
{
// Empty entries are the ones a generator expression evaluated to nothing
inline constexpr const char* include_dirs[] = {
    R\"__($<JOIN:$<REMOVE_DUPLICATES:${_incs}>,${_sep}>)__\",
};

inline constexpr const char* definitions[] = {
    R\"__($<JOIN:$<REMOVE_DUPLICATES:${_defs}>,${_sep}>)__\",
};

inline constexpr const char* flags[] = {
    R\"__($<JOIN:${_flags},${_sep}>)__\",
};
}
"
    CONDITION "$<COMPILE_LANGUAGE:CXX>"
    TARGET score_plugin_jit)
endfunction()
cmake_language(DEFER DIRECTORY "${SCORE_ROOT_SOURCE_DIR}"
  CALL score_jit_write_build_tree_flags)

# Things to install :
# - lib/clang/${LLVM_PACKAGE_VERSION}
# - libc++
# - Qt headers
# - MinGW headers

#
# add_library(Benchmarker SHARED Benchmarks/Benchmarker.cpp)
# target_link_libraries(Benchmarker PUBLIC ${SCORE_PLUGINS_LIST} -Wl,--stack,16777216)
# set_target_properties(Benchmarker PROPERTIES ENABLE_EXPORTS 1)
# cotire(Benchmarker)
# install(TARGETS Benchmarker RUNTIME DESTINATION .)
# add_executable(bench_main Benchmarks/bench_main.cpp)
# target_link_libraries(bench_main PRIVATE Benchmarker -Wl,--stack,16777216)
#
# cotire(bench_main)
# install(TARGETS bench_main RUNTIME DESTINATION .)
#
