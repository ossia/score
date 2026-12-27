if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.26)
  cmake_policy(VERSION 3.26)
endif()

enable_language(C)
enable_language(CXX)

if(WIN32 AND CMAKE_GENERATOR MATCHES "Ninja")
  set(CMAKE_NINJA_FORCE_RESPONSE_FILE ON)
endif()

# The About dialog's license list only exists in a build of score itself.
if(NOT COMMAND score_register_license)
  function(score_register_license)
  endfunction()
endif()

if(NOT EXISTS "${SCORE_SOURCE_DIR}")
  if(NOT EXISTS "${SCORE_SDK}")
    message(FATAL_ERROR "Please set SCORE_SOURCE_DIR to score's root source folder (/home/foo/score) or SCORE_SDK to the SDK folder")
  endif()
endif()

if(NOT OSSIA_SDK)
  if(WIN32)
    set(OSSIA_SDK "c:/ossia-sdk-x86_64")
  elseif(APPLE)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "arm*")
      set(OSSIA_SDK "/opt/ossia-sdk-aarch64")
    else()
      set(OSSIA_SDK "/opt/ossia-sdk-x86_64")
    endif()
  else()
    set(OSSIA_SDK "/opt/ossia-sdk-${CMAKE_SYSTEM_PROCESSOR}")
  endif()
endif()

if(NOT EXISTS "${OSSIA_SDK}")
  message(FATAL_ERROR "Please fetch the SDK with the score/tools/fetch-sdk.sh script")
endif()

# ScoreVersion.cmake is generated and shipped by the SDK; a developer build against
# a source tree reads the top-level CMakeLists instead.
include(ScoreVersion OPTIONAL)

if(NOT SCORE_VERSION)
  if(EXISTS "${SCORE_SOURCE_DIR}/CMakeLists.txt")
    file(READ "${SCORE_SOURCE_DIR}/CMakeLists.txt" _score_root_cmakelists)
    foreach(_component MAJOR MINOR PATCH)
      if(_score_root_cmakelists MATCHES "set\\(SCORE_VERSION_${_component} ([0-9]+)\\)")
        set(SCORE_VERSION_${_component} "${CMAKE_MATCH_1}")
      endif()
    endforeach()
  endif()

  if(NOT DEFINED SCORE_VERSION_MAJOR
     OR NOT DEFINED SCORE_VERSION_MINOR
     OR NOT DEFINED SCORE_VERSION_PATCH)
    message(FATAL_ERROR
      "Could not determine the score version: neither ScoreVersion.cmake nor "
      "'${SCORE_SOURCE_DIR}/CMakeLists.txt' were readable")
  endif()

  set(SCORE_VERSION "${SCORE_VERSION_MAJOR}.${SCORE_VERSION_MINOR}.${SCORE_VERSION_PATCH}")
endif()

# Addons written against the in-tree build use ${QT_VERSION} in their
# find_package calls; it is set by score's top-level CMakeLists, which an
# external addon never sees. Without it those calls degenerate into a bare
# find_package(REQUIRED ...) and fail. Keep in sync with CMakeLists.txt.
set(QT_VERSION Qt6 6.2)
# Add-ons write ${QT_PREFIX}::Core, which without this expands to "::Core".
list(GET QT_VERSION 0 QT_PREFIX)

set(SCORE_DYNAMIC_PLUGINS 1)

# Official Mac / Win / Linux releases are built against KFR
set(OSSIA_ENABLE_FFT 1)
set(OSSIA_ENABLE_KFR 1)
set(OSSIA_FFT KFR_DOUBLE)
set(OSSIA_FFT_KFR 1)

set(BUILD_SHARED_LIBS ON)
set(CMAKE_SKIP_INSTALL_ALL_DEPENDENCY True)
set(CTEST_OUTPUT_ON_FAILURE ON)
set(CMAKE_INCLUDE_CURRENT_DIR ON)
set(CMAKE_AUTOMOC OFF)
set(CMAKE_AUTOUIC OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_WINDOWS_EXPORT_ALL_SYMBOLS OFF)
set(CMAKE_C_VISIBILITY_PRESET hidden)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN 1)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_UNITY_BUILD_BATCH_SIZE 5000)

set(SCORE_PLUGINS
  LIB_BASE
  LIB_DEVICE
  LIB_INSPECTOR
  LIB_LOCALTREE
  LIB_PROCESS
  LIB_STATE
  PLUGIN_AUDIO
  PLUGIN_AUTOMATION
  PLUGIN_AVND
  PLUGIN_CLIPS
  PLUGIN_CONTROLSURFACE
  PLUGIN_CURVE
  PLUGIN_DATAFLOW
  PLUGIN_DATASET
  PLUGIN_DEVICEEXPLORER
  PLUGIN_ENGINE
  PLUGIN_GFX
  PLUGIN_JIT
  PLUGIN_JS
  PLUGIN_LIBRARY
  PLUGIN_MEDIA
  PLUGIN_MIDI
  PLUGIN_NODAL
  PLUGIN_PROTOCOLS
  PLUGIN_RECORDING
  PLUGIN_REMOTECONTROL
  PLUGIN_SCENARIO
  PLUGIN_TRANSPORT
)

if(EXISTS "${SCORE_SDK}")
  include(ScoreExternalAddon.sdk)
else()
  include(ScoreExternalAddon.developer)
endif()

foreach(_lib ${SCORE_PLUGINS})
  string(TOLOWER "${_lib}" _lib_lc)
  target_link_libraries(score_${_lib_lc} INTERFACE score_lib_base)
endforeach()
target_link_libraries(score_plugin_engine INTERFACE score_lib_device score_lib_inspector score_lib_localtree score_lib_process score_lib_state score_plugin_dataflow score_plugin_library score_plugin_deviceexplorer score_plugin_scenario score_plugin_audio)
target_link_libraries(score_plugin_media INTERFACE score_plugin_engine)
target_link_libraries(score_plugin_gfx INTERFACE score_plugin_engine)
target_link_libraries(score_plugin_nodal INTERFACE score_plugin_engine)
target_link_libraries(score_plugin_clips INTERFACE score_plugin_nodal)
target_link_libraries(score_plugin_avnd INTERFACE score_plugin_gfx score_plugin_engine score_plugin_media)

if(APPLE)
  target_link_libraries(score_lib_base
    INTERFACE
      -Wl,-undefined,dynamic_lookup
  )
elseif(NOT WIN32)
  target_link_libraries(score_lib_base
    INTERFACE
      -Wl,--allow-shlib-undefined
  )
endif()

include(ScoreAddonSetup)
include(ScoreAvndHelper)
