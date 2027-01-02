include(Sanitize)
include(UseGold)
include(LinkerWarnings)
include(DebugMode)
include(ScoreStaticQt)
include(GenerateStaticExport)

# The targets whose headers make up the plug-in API: those the JIT compiles
# add-ons against (src_include_dirs in score-plugin-jit/JitCpp/JitPlatform.hpp),
# and those that their headers include.
set(SCORE_PLUGIN_API_TARGETS
  score_lib_base
  score_lib_state
  score_lib_device
  score_lib_process
  score_lib_inspector
  score_lib_localtree
  score_plugin_audio
  score_plugin_automation
  score_plugin_avnd
  score_plugin_clips
  score_plugin_curve
  score_plugin_dataflow
  score_plugin_dataset
  score_plugin_deviceexplorer
  score_plugin_engine
  score_plugin_gfx
  score_plugin_jit
  score_plugin_js
  score_plugin_library
  score_plugin_mapping
  score_plugin_media
  score_plugin_midi
  score_plugin_nodal
  score_plugin_protocols
  score_plugin_recording
  score_plugin_remotecontrol
  score_plugin_scenario
  score_plugin_transport
)

function(score_pch TheTarget)
  disable_qt_plugins("${TheTarget}")

  if(NOT SCORE_PCH)
    return()
  endif()
  if(NOT TARGET score_lib_pch)
    return()
  endif()
  if("${TheTarget}" STREQUAL "score_lib_base")
      return()
  endif()
  if("${TheTarget}" STREQUAL "score_lib_pch")
      return()
  endif()
  if(APPLE)
    # error: Objective-C automated reference counting was disabled in PCH file but is currently enabled
    if("${TheTarget}" STREQUAL "score_plugin_vst3")
      return()
    endif()

    # error: cannot find interface declaration for 'SYPHON_UNIQUE_CLASS_NAME'
    if("${TheTarget}" STREQUAL "score_plugin_gfx")
      return()
    endif()
  endif()
  if("${TheTarget}" STREQUAL "score_plugin_jit") # due to a bug with llvm 10 in c++20
    return()
  endif()
  if("${TheTarget}" STREQUAL "score_plugin_avnd") # it has its own pch
    return()
  endif()

  get_target_property(hasCustomPCH "${TheTarget}" SCORE_CUSTOM_PCH)
  if(NOT hasCustomPCH)
    # Executables compile as PIE but the PCH is built -fPIC; clang refuses the
    # mismatch ("is pie differs in precompiled file"). Same workaround as
    # src/app/CMakeLists.txt: compile the executable -fPIC too.
    get_target_property(targetType "${TheTarget}" TYPE)
    if(targetType STREQUAL "EXECUTABLE" AND UNIX AND NOT APPLE)
      target_compile_options("${TheTarget}" PRIVATE -fPIC)
    endif()
    target_precompile_headers("${TheTarget}" REUSE_FROM score_lib_pch)
    target_compile_definitions("${TheTarget}" PRIVATE SCORE_LIB_PCH_EXPORTS)
  endif()
endfunction()

### Call at the beginning of a plug-in cmakelists ###
macro(score_common_setup)
  enable_testing()
  set(CMAKE_INCLUDE_CURRENT_DIR ON)
  set(CMAKE_POSITION_INDEPENDENT_CODE ON)
  set(CMAKE_AUTOUIC OFF)
  set(CMAKE_AUTOMOC OFF)
endmacro()

### Initialization of most common stuff ###
function(score_set_compile_options theTarget)
  # CXX_VERSION_FLAG: see ScoreConfiguration.cmake
  target_compile_features(${theTarget} PRIVATE ${CXX_VERSION_FLAG})

  target_compile_definitions(${theTarget} PUBLIC
      $<$<CONFIG:Debug>:SCORE_DEBUG>

      QT_NO_LINKED_LIST
      QT_NO_JAVA_STYLE_ITERATORS
      QT_NO_USING_NAMESPACE
      QT_NO_NARROWING_CONVERSIONS_IN_CONNECT
      QT_USE_QSTRINGBUILDER
# various options

      $<$<BOOL:${SCORE_IEEE}>:SCORE_IEEE_SKIN>
      $<$<BOOL:${SCORE_WEBSOCKETS}>:SCORE_WEBSOCKETS>
      $<$<BOOL:${SCORE_OPENGL}>:SCORE_OPENGL>
      $<$<BOOL:${SCORE_DEPLOYMENT_BUILD}>:SCORE_DEPLOYMENT_BUILD>
      $<$<BOOL:${SCORE_STATIC_PLUGINS}>:SCORE_STATIC_PLUGINS>
      )
  get_target_property(theType ${theTarget} TYPE)

  if(${theType} MATCHES STATIC_LIBRARY)
    target_compile_definitions(${theTarget} PRIVATE
      $<$<BOOL:${SCORE_STATIC_PLUGINS}>:QT_STATICPLUGIN>
    )
  endif()
endfunction()

function(setup_score_common_features TheTarget)
  score_set_compile_options(${TheTarget})
  score_pch(${TheTarget})

  if(SCORE_STATIC_PLUGINS)
    target_compile_definitions(${TheTarget}
                               PUBLIC SCORE_STATIC_PLUGINS)
  endif()

  target_include_directories(${TheTarget} INTERFACE "${CMAKE_CURRENT_BINARY_DIR}")

  if(EMSCRIPTEN)
    get_target_property(_score_target_type ${TheTarget} TYPE)
    if(_score_target_type STREQUAL "EXECUTABLE")
      # Qt6Core calls into embind; without this every _emval_* symbol is
      # undefined at link.
      target_link_options(${TheTarget} PRIVATE "--bind")
    endif()
  endif()
endfunction()


### Initialization of common stuff ###
function(setup_score_common_exe_features TheTarget)
  setup_score_common_features(${TheTarget})

  # Every program of ours gets UTF-8 as its ANSI code page, not only the app:
  # the plugin puppets still reach some plugin files through narrow paths (lilv,
  # std::filesystem), and the tests have to see strings the way the app does.
  if(WIN32)
    target_enable_utf8(${TheTarget})
  endif()

  # On Windows, the main thread and the threads created with the default stack
  # size get the executable's stack reserve: 16 MB, as libossia's threads have
  # elsewhere, instead of the 1 MB default.
  if(MINGW OR MSYS)
    target_link_options(${TheTarget} PRIVATE -Wl,--stack,16777216)
  elseif(MSVC)
    target_link_options(${TheTarget} PRIVATE /STACK:16777216)
  endif()
endfunction()

# A batch program runs start to finish without ever handing control back to the
# browser event loop, which the application does and emscripten's defaults assume.
# It therefore has to pre-spawn its worker pool, since pthread_create can only be
# serviced from the event loop, and to terminate the runtime when main() returns.
set(SCORE_WASM_TEST_PTHREAD_POOL_SIZE 16 CACHE STRING
    "Workers pre-spawned for WebAssembly test executables")

function(score_wasm_batch_program TheTarget)
  if(EMSCRIPTEN)
    target_sources(${TheTarget} PRIVATE
      "${SCORE_ROOT_SOURCE_DIR}/tests/fixtures/score_test/WasmBatchExit.c")
    target_link_options(${TheTarget} PRIVATE
      "-sEXIT_RUNTIME=1"
      "-sPTHREAD_POOL_SIZE=${SCORE_WASM_TEST_PTHREAD_POOL_SIZE}")
  endif()
endfunction()

function(setup_score_common_test_features TheTarget)
  # See the note in score_add_test: the shared score_lib_pch cannot be reused
  # from a test executable.
  set_target_properties(${TheTarget} PROPERTIES SCORE_CUSTOM_PCH 1)
  setup_score_common_features(${TheTarget})
  score_wasm_batch_program(${TheTarget})
  ossia_set_visibility(${TheTarget})
endfunction()

function(setup_score_common_lib_features TheTarget)
  setup_score_common_features(${TheTarget})

  string(TOUPPER ${TheTarget} Target_upper)
  set_target_properties(${TheTarget} PROPERTIES
    DEFINE_SYMBOL "${Target_upper}_EXPORTS"
    )

  if(SCORE_STATIC_PLUGINS)
    target_compile_definitions(${TheTarget} PRIVATE "${Target_upper}_EXPORTS")
  endif()

  # <TARGET>_TEST_EXPORT marks what only the test suite reaches from outside the
  # target, after Q_AUTOTEST_EXPORT. It is <TARGET>_EXPORT when the tests are
  # built or the plug-ins are shared libraries, and empty otherwise.
  # <TARGET>_TEST_EXPORTS mirrors <TARGET>_EXPORTS so that verdigris' E_SIGNAL
  # accepts the test macro too.
  if(NOT SCORE_STATIC_PLUGINS OR (SCORE_TESTING AND NOT WIN32))
    set(_test_export_value "${Target_upper}_EXPORT")
  else()
    set(_test_export_value "")
  endif()
  set(_test_export_content "
#ifndef ${Target_upper}_TEST_EXPORT
#  define ${Target_upper}_TEST_EXPORT ${_test_export_value}
#endif

#ifndef ${Target_upper}_TEST_EXPORTS
#  define ${Target_upper}_TEST_EXPORTS ${Target_upper}_EXPORTS
#endif
")

  # A static build exports its symbols from the executable, for the C++ that the
  # JIT compiles and for the add-ons loaded as shared libraries. Without tests,
  # only the targets in SCORE_PLUGIN_API_TARGETS need to do so.
  set(_always_export OFF)
  if(OSSIA_STATIC_EXPORT)
    if((SCORE_TESTING AND NOT WIN32) OR "${TheTarget}" IN_LIST SCORE_PLUGIN_API_TARGETS)
      set(_always_export ON)
    endif()
    target_compile_definitions(${TheTarget} PRIVATE "${Target_upper}_EXPORTS=1")
  endif()

  if(_always_export)
    generate_export_header(${TheTarget} ALWAYS_EXPORT
      CUSTOM_CONTENT_FROM_VARIABLE _test_export_content)
  else()
    generate_export_header(${TheTarget}
      CUSTOM_CONTENT_FROM_VARIABLE _test_export_content)
  endif()

  ossia_set_visibility(${TheTarget})

  get_target_property(_srcDir ${TheTarget} SOURCE_DIR)
  get_target_property(_binDir ${TheTarget} BINARY_DIR)

  if(SCORE_INSTALL_HEADERS)
    install(DIRECTORY "${_srcDir}/"
            DESTINATION include/score
            COMPONENT Devel
            FILES_MATCHING
            PATTERN "*.hpp"
            PATTERN ".git" EXCLUDE
            PATTERN "tests" EXCLUDE
            PATTERN "Tests" EXCLUDE
            PATTERN "SDK" EXCLUDE
    )
    install(FILES
          ${_binDir}/${TheTarget}_export.h
          ${_binDir}/${TheTarget}_commands.hpp
          ${_binDir}/${TheTarget}_commands_files.hpp
          DESTINATION include/score
          COMPONENT Devel
          OPTIONAL)
  endif()
  string(TOUPPER "${TheTarget}" UPPERCASE_PLUGIN_NAME)
  target_include_directories(${TheTarget} INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}")
  target_compile_definitions(${TheTarget} INTERFACE "${UPPERCASE_PLUGIN_NAME}")
endfunction()


### Call with a library target ###
function(setup_score_library PluginName)
  setup_score_common_lib_features("${PluginName}")

  set(SCORE_LIBRARIES_LIST ${SCORE_LIBRARIES_LIST} "${PluginName}" CACHE INTERNAL "List of libraries")
  set_target_properties(${PluginName} PROPERTIES
      LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins/"
      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins/")

  if(NOT SCORE_STATIC_PLUGINS)
    if(SCORE_BUILD_FOR_PACKAGE_MANAGER)
      install(TARGETS "${PluginName}"
        LIBRARY DESTINATION lib
        ARCHIVE DESTINATION lib)
    else()
      install(TARGETS "${PluginName}"
        LIBRARY DESTINATION .
        ARCHIVE DESTINATION static_lib
        RUNTIME DESTINATION bin
        )
    endif()
  endif()
endfunction()

### Record an optional feature as present in this build ###
# Through the cache, because the call sites are in src/plugins/*/CMakeLists.txt and
# a directory-scoped variable there never reaches the top-level ScoreFeatureCheck.
function(score_declare_feature)
  set(SCORE_FEATURES_LIST ${SCORE_FEATURES_LIST} ${ARGN} CACHE INTERNAL "List of features")
endfunction()

### Call with a plug-in target ###
function(setup_score_plugin PluginName)
  setup_score_common_lib_features("${PluginName}")

  set(SCORE_PLUGINS_LIST ${SCORE_PLUGINS_LIST} "${PluginName}" CACHE INTERNAL "List of plugins")

  set_target_properties(${PluginName} PROPERTIES
      LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins/"
      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins/")
  if(NOT SCORE_STATIC_PLUGINS)
    if(SCORE_BUILD_FOR_PACKAGE_MANAGER)
      install(TARGETS "${PluginName}"
        LIBRARY DESTINATION lib/score
        ARCHIVE DESTINATION lib/score)
    else()
      install(TARGETS "${PluginName}"
        LIBRARY DESTINATION plugins
        ARCHIVE DESTINATION static_plugins
        RUNTIME DESTINATION bin/plugins)
    endif()
  endif()
endfunction()

function(score_optimize_in_debug_mode Target)
  if(NOT MSVC)
    if(NOT CMAKE_CROSSCOMPILING)
      if(CMAKE_BUILD_TYPE MATCHES ".*Debug.*")
        get_target_property(_has_custom_pch ${Target} SCORE_CUSTOM_PCH)
        if(NOT ${_has_custom_pch})
          set_target_properties(${Target} PROPERTIES SCORE_CUSTOM_PCH 1)
          target_compile_options(${Target} PRIVATE -Ofast ${SCORE_NATIVE_ARCH_FLAG})
        endif()
      endif()
    endif()
  endif()
endfunction()
