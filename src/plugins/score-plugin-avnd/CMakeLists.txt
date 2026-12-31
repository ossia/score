cmake_minimum_required(VERSION 3.13 FATAL_ERROR)

project(score_plugin_avnd LANGUAGES CXX)

if(SCORE_FAST_DEV_BUILD)
  return()
endif()

if("${CMAKE_CXX_COMPILER_ID}" MATCHES ".*Clang")
  # Basically what does not work is clang 13 + libstdc++ due to coroutines
  if(NOT APPLE AND NOT WIN32 AND NOT EMSCRIPTEN AND NOT SCORE_DEPLOYMENT_BUILD)
    if(CMAKE_CXX_COMPILER_VERSION VERSION_LESS 14)
      return()
    endif()
  endif()
  unset(SCORE_GCC_MEMORY_EXPLOSION)
elseif("${CMAKE_CXX_COMPILER_ID}" MATCHES "GNU")
  if(CMAKE_CXX_COMPILER_VERSION VERSION_LESS 12)
    return()
  endif()
  set(SCORE_GCC_MEMORY_EXPLOSION 1)
else()
  unset(SCORE_GCC_MEMORY_EXPLOSION)
endif()

# Check for coroutines support

include(CheckCXXSourceCompiles)
if("${CMAKE_CXX_COMPILER_ID}" MATCHES ".*Clang")
  if(CMAKE_CXX_COMPILER_VERSION VERSION_LESS 14)
    set(CMAKE_REQUIRED_FLAGS "-std=c++20 -fcoroutines-ts")
    set(COROUTINES_FLAGS " -fcoroutines-ts")
  else()
    set(CMAKE_REQUIRED_FLAGS "-std=c++20")
  endif()
elseif("${CMAKE_CXX_COMPILER_ID}" MATCHES "GNU")
  set(CMAKE_REQUIRED_FLAGS "-std=c++20 -fcoroutines")
  set(COROUTINES_FLAGS " -fcoroutines")
endif()


if(TARGET clang-cpp)
  add_executable(avnd_source_parser SourceParser/SourceParser.cpp)

  target_link_libraries(avnd_source_parser PRIVATE
    clang
    clang-cpp
    LLVM
    fmt
  )

  if(SCORE_PCH)
    target_precompile_headers(avnd_source_parser PRIVATE

       <clang/ASTMatchers/ASTMatchFinder.h>
       <clang/ASTMatchers/ASTMatchers.h>
       <clang/Frontend/FrontendActions.h>
       <clang/Tooling/CommonOptionsParser.h>
       <clang/Tooling/Tooling.h>
       <llvm/Support/CommandLine.h>

       <cstdio>
       <iostream>
    )
  endif()
endif()

check_cxx_source_compiles("#include <coroutine>\nint main() {}" COROUTINES_WORKING)
if(NOT COROUTINES_WORKING)
  check_cxx_source_compiles("#include <experimental/coroutine>\nint main() {}" EXPERIMENTAL_COROUTINES_WORKING)
  if(NOT EXPERIMENTAL_COROUTINES_WORKING)
    message("score_plugin_avnd: coroutines not supported")
    set(AVND_DISABLE_COROUTINES 1)
  endif()
endif()

set(AVND_FOLDER "${3RDPARTY_FOLDER}/avendish")
unset(CMAKE_REQUIRED_FLAGS)
include_directories("${AVND_FOLDER}/include")

if(CMAKE_CXX_SCAN_FOR_MODULES)
add_library(avnd_halp_module STATIC)
target_sources(avnd_halp_module
  PUBLIC
    FILE_SET CXX_MODULES
    FILES
      "halp.cppm"
)
target_link_libraries(avnd_halp_module PRIVATE
    score_plugin_engine
    score_plugin_media
    libremidi
    $<BUILD_INTERFACE:dspfilters>
    $<BUILD_INTERFACE:gamma>
)
if(TARGET kfr_dft)
  target_link_libraries(avnd_halp_module PRIVATE
    "$<BUILD_INTERFACE:kfr>"
  )
  link_whole_archive(avnd_halp_module PRIVATE kfr_dft)
  link_whole_archive(avnd_halp_module PRIVATE kfr_dsp)
endif()
if(TARGET score_plugin_gfx)
  target_link_libraries(avnd_halp_module PUBLIC score_plugin_gfx)
endif()
target_compile_features(avnd_halp_module PRIVATE cxx_std_23 INTERFACE cxx_std_23)
endif()

set(HALP_HEADERS
  "${AVND_FOLDER}/include/gpp/meta.hpp"
  "${AVND_FOLDER}/include/gpp/commands.hpp"
  "${AVND_FOLDER}/include/gpp/generators.hpp"
  "${AVND_FOLDER}/include/gpp/ports.hpp"
  "${AVND_FOLDER}/include/gpp/layout.hpp"

  "${AVND_FOLDER}/include/halp/compat/gamma.hpp"

  "${AVND_FOLDER}/include/halp/attributes.hpp"
  "${AVND_FOLDER}/include/halp/audio.hpp"
  "${AVND_FOLDER}/include/halp/callback.hpp"
  "${AVND_FOLDER}/include/halp/controls.hpp"
  "${AVND_FOLDER}/include/halp/controls.basic.hpp"
  "${AVND_FOLDER}/include/halp/controls.sliders.gcc10.hpp"
  "${AVND_FOLDER}/include/halp/controls.sliders.hpp"
  "${AVND_FOLDER}/include/halp/controls.typedefs.hpp"
  "${AVND_FOLDER}/include/halp/controls_fmt.hpp"
  "${AVND_FOLDER}/include/halp/curve.hpp"
  "${AVND_FOLDER}/include/halp/custom_widgets.hpp"
  "${AVND_FOLDER}/include/halp/device.hpp"
  "${AVND_FOLDER}/include/halp/dynamic_port.hpp"
  "${AVND_FOLDER}/include/halp/fft.hpp"
  "${AVND_FOLDER}/include/halp/file_port.hpp"
  "${AVND_FOLDER}/include/halp/geometry.hpp"
  "${AVND_FOLDER}/include/halp/gradient_port.hpp"
  "${AVND_FOLDER}/include/halp/inline.hpp"
  "${AVND_FOLDER}/include/halp/layout.hpp"
  "${AVND_FOLDER}/include/halp/log.hpp"
  "${AVND_FOLDER}/include/halp/mappers.hpp"
  "${AVND_FOLDER}/include/halp/messages.hpp"
  "${AVND_FOLDER}/include/halp/meta.hpp"
  "${AVND_FOLDER}/include/halp/midi.hpp"
  "${AVND_FOLDER}/include/halp/midifile_port.hpp"
  "${AVND_FOLDER}/include/halp/modules.hpp"
  "${AVND_FOLDER}/include/halp/polyfill.hpp"
  "${AVND_FOLDER}/include/halp/reactive_value.hpp"
  "${AVND_FOLDER}/include/halp/sample_accurate_controls.hpp"
  "${AVND_FOLDER}/include/halp/schedule.hpp"
  "${AVND_FOLDER}/include/halp/shared_instance.hpp"
  "${AVND_FOLDER}/include/halp/smooth_controls.hpp"
  "${AVND_FOLDER}/include/halp/smoothers.hpp"
  "${AVND_FOLDER}/include/halp/soundfile_port.hpp"
  "${AVND_FOLDER}/include/halp/static_string.hpp"
  "${AVND_FOLDER}/include/halp/texture.hpp"
  "${AVND_FOLDER}/include/halp/texture_formats.hpp"
  "${AVND_FOLDER}/include/halp/value_types.hpp"
  "${AVND_FOLDER}/include/halp/sound_set.hpp"
  "${AVND_FOLDER}/include/halp/waveform_view.hpp"
)
add_library(
  score_plugin_avnd

  "${AVND_FOLDER}/examples/Advanced/Utilities/ADSR.hpp"
  "${AVND_FOLDER}/examples/Advanced/MidiScaler/MidiEnvelope.hpp"
  "${AVND_FOLDER}/examples/Advanced/MidiScaler/MidiHumanizer.hpp"
  "${AVND_FOLDER}/examples/Advanced/MidiScaler/MidiDelay.hpp"
  "${AVND_FOLDER}/examples/Advanced/MidiScaler/MidiLife.hpp"
  "${AVND_FOLDER}/examples/Advanced/MidiScaler/MidiSustain.hpp"
  "${AVND_FOLDER}/examples/Advanced/MidiScaler/MidiTransform.hpp"
  "${AVND_FOLDER}/examples/Advanced/MidiScaler/MidiValueShaper.hpp"
  "${AVND_FOLDER}/examples/Advanced/MidiScaler/ValueToMidi.hpp"
  "${AVND_FOLDER}/examples/Advanced/MidiScaler/ArrayToMidi.hpp"
  "${AVND_FOLDER}/examples/Advanced/MidiScaler/MidiRandomSequencer.hpp"
  "${AVND_FOLDER}/examples/Advanced/MidiScaler/MidiProgressionPlayer.hpp"
  "${AVND_FOLDER}/examples/Advanced/Audio/AudioFilters.hpp"
  "${AVND_FOLDER}/examples/Advanced/Audio/Bitcrush.hpp"
  "${AVND_FOLDER}/examples/Advanced/Audio/Convolver.hpp"
  "${AVND_FOLDER}/examples/Advanced/Audio/Dynamics.hpp"
  "${AVND_FOLDER}/examples/Advanced/Audio/Echo.hpp"
  "${AVND_FOLDER}/examples/Advanced/Audio/Flanger.hpp"


  Avnd/Controls.hpp
  Avnd/Factories.hpp
  Avnd/Logger.hpp

  AvndDevices/AvndDevice.hpp
  AvndDevices/RunPublisher.hpp
  Crousti/Attributes.hpp
  Crousti/Concepts.hpp
  Crousti/CpuAnalysisNode.hpp
  Crousti/ControlViews.hpp
  Crousti/CpuFilterNode.hpp
  Crousti/Executor.hpp
  Crousti/ExecutorPortSetup.hpp
  Crousti/ExecutorUpdateControlValueInUi.hpp
  Crousti/Geometry.hpp
  Crousti/GfxNode.hpp
  Crousti/GpuComputeNode.hpp
  Crousti/GpuNode.hpp
  Crousti/GpuUtils.cpp
  Crousti/GpuUtils.hpp
  Crousti/HostServices.cpp
  Crousti/HostServices.hpp
  Crousti/Layer.hpp
  Crousti/CurveRow.hpp
  Crousti/LineEditRow.hpp
  Crousti/MessageBus.hpp
  Crousti/Metadata.hpp
  Crousti/Metadatas.hpp
  Crousti/Painter.hpp
  Crousti/ProcessModel.hpp
  Crousti/ProcessModelPortInit.hpp
  Crousti/ScoreLayer.hpp
  Crousti/SoundSet.cpp
  Crousti/SoundSet.hpp
  Crousti/UiEdits.cpp
  Crousti/UiEdits.hpp
  Crousti/Waveform.cpp
  Crousti/Waveform.hpp

# score_plugin_avnd.graph.cpp
  score_plugin_avnd.aether.cpp
  score_plugin_avnd.convolver.cpp
  score_plugin_avnd.filters.cpp
  score_plugin_avnd.tests.cpp
  score_plugin_avnd.tests2.cpp

  score_plugin_avnd.hpp
  score_plugin_avnd.cpp


  "${AVND_FOLDER}/include/avnd/binding/ossia/all.hpp"
  "${AVND_FOLDER}/include/avnd/binding/ossia/builtin_ports.hpp"
  "${AVND_FOLDER}/include/avnd/binding/ossia/callbacks.hpp"
  "${AVND_FOLDER}/include/avnd/binding/ossia/configure.hpp"
  "${AVND_FOLDER}/include/avnd/binding/ossia/data_node.hpp"
  "${AVND_FOLDER}/include/avnd/binding/ossia/dynamic_ports.hpp"
  "${AVND_FOLDER}/include/avnd/binding/ossia/ffts.hpp"
  "${AVND_FOLDER}/include/avnd/binding/ossia/from_value.hpp"
  "${AVND_FOLDER}/include/avnd/binding/ossia/geometry.hpp"
  "${AVND_FOLDER}/include/avnd/binding/ossia/message_process.hpp"
  "${AVND_FOLDER}/include/avnd/binding/ossia/mono_audio_node.hpp"
  "${AVND_FOLDER}/include/avnd/binding/ossia/node.hpp"
  "${AVND_FOLDER}/include/avnd/binding/ossia/ossia_audio_node.hpp"
  "${AVND_FOLDER}/include/avnd/binding/ossia/ossia_to_curve.hpp"
  "${AVND_FOLDER}/include/avnd/binding/ossia/poly_audio_node.hpp"
  "${AVND_FOLDER}/include/avnd/binding/ossia/port_base.hpp"
  "${AVND_FOLDER}/include/avnd/binding/ossia/port_run_postprocess.hpp"
  "${AVND_FOLDER}/include/avnd/binding/ossia/port_run_preprocess.hpp"
  "${AVND_FOLDER}/include/avnd/binding/ossia/port_setup.hpp"
  "${AVND_FOLDER}/include/avnd/binding/ossia/qt.hpp"
  "${AVND_FOLDER}/include/avnd/binding/ossia/soundfiles.hpp"
  "${AVND_FOLDER}/include/avnd/binding/ossia/time_controls.hpp"
  "${AVND_FOLDER}/include/avnd/binding/ossia/to_value.hpp"
  "${AVND_FOLDER}/include/avnd/binding/ossia/uuid.hpp"
  "${AVND_FOLDER}/include/avnd/binding/ossia/value.hpp"
  "${AVND_FOLDER}/include/avnd/binding/ossia/window_functions.hpp"
  "${AVND_FOLDER}/include/avnd/common/export.hpp"
  "${AVND_FOLDER}/include/avnd/common/span_polyfill.hpp"
  "${AVND_FOLDER}/include/avnd/common/dummy.hpp"
  "${AVND_FOLDER}/include/avnd/common/index_sequence.hpp"
  "${AVND_FOLDER}/include/avnd/common/concepts_polyfill.hpp"
  "${AVND_FOLDER}/include/avnd/common/errors.hpp"
  "${AVND_FOLDER}/include/avnd/common/function_reflection.hpp"
  "${AVND_FOLDER}/include/avnd/common/limited_string.hpp"
  "${AVND_FOLDER}/include/avnd/common/limited_string_view.hpp"
  "${AVND_FOLDER}/include/avnd/common/member_reflection.hpp"
  "${AVND_FOLDER}/include/avnd/common/widechar.hpp"
  "${AVND_FOLDER}/include/avnd/common/enums.hpp"
  "${AVND_FOLDER}/include/avnd/common/enum_reflection.hpp"
  "${AVND_FOLDER}/include/avnd/common/struct_reflection.hpp"
  "${AVND_FOLDER}/include/avnd/common/aggregates.hpp"
  "${AVND_FOLDER}/include/avnd/common/array.hpp"
  "${AVND_FOLDER}/include/avnd/common/coroutines.hpp"
  "${AVND_FOLDER}/include/avnd/common/index.hpp"
  "${AVND_FOLDER}/include/avnd/common/optionals.hpp"
  "${AVND_FOLDER}/include/avnd/common/for_nth.hpp"
  "${AVND_FOLDER}/include/avnd/concepts/all.hpp"
  "${AVND_FOLDER}/include/avnd/concepts/curve.hpp"
  "${AVND_FOLDER}/include/avnd/concepts/fft.hpp"
  "${AVND_FOLDER}/include/avnd/concepts/gfx.hpp"
  "${AVND_FOLDER}/include/avnd/concepts/logger.hpp"
  "${AVND_FOLDER}/include/avnd/concepts/message_bus.hpp"
  "${AVND_FOLDER}/include/avnd/concepts/painter.hpp"
  "${AVND_FOLDER}/include/avnd/concepts/port.hpp"
  "${AVND_FOLDER}/include/avnd/concepts/synth.hpp"
  "${AVND_FOLDER}/include/avnd/concepts/ui.hpp"
  "${AVND_FOLDER}/include/avnd/concepts/modules.hpp"
  "${AVND_FOLDER}/include/avnd/concepts/audio_processor.hpp"
  "${AVND_FOLDER}/include/avnd/concepts/callback.hpp"
  "${AVND_FOLDER}/include/avnd/concepts/channels.hpp"
  "${AVND_FOLDER}/include/avnd/concepts/midi.hpp"
  "${AVND_FOLDER}/include/avnd/concepts/midi_port.hpp"
  "${AVND_FOLDER}/include/avnd/concepts/object.hpp"
  "${AVND_FOLDER}/include/avnd/concepts/generic.hpp"
  "${AVND_FOLDER}/include/avnd/concepts/processor.hpp"
  "${AVND_FOLDER}/include/avnd/concepts/audio_port.hpp"
  "${AVND_FOLDER}/include/avnd/concepts/layout.hpp"
  "${AVND_FOLDER}/include/avnd/concepts/message.hpp"
  "${AVND_FOLDER}/include/avnd/concepts/midifile.hpp"
  "${AVND_FOLDER}/include/avnd/concepts/parameter.hpp"
  "${AVND_FOLDER}/include/avnd/concepts/soundfile.hpp"
  "${AVND_FOLDER}/include/avnd/concepts/file_port.hpp"
  "${AVND_FOLDER}/include/avnd/concepts/worker.hpp"
  "${AVND_FOLDER}/include/avnd/wrappers/avnd.hpp"
  "${AVND_FOLDER}/include/avnd/wrappers/soundfile_storage.hpp"
  "${AVND_FOLDER}/include/avnd/wrappers/process/base.hpp"
  "${AVND_FOLDER}/include/avnd/wrappers/process/per_channel_arg.hpp"
  "${AVND_FOLDER}/include/avnd/wrappers/process/per_channel_port.hpp"
  "${AVND_FOLDER}/include/avnd/wrappers/process/per_sample_arg.hpp"
  "${AVND_FOLDER}/include/avnd/wrappers/process/poly_arg.hpp"
  "${AVND_FOLDER}/include/avnd/wrappers/process/poly_port.hpp"
  "${AVND_FOLDER}/include/avnd/wrappers/process/per_sample_port.hpp"
  "${AVND_FOLDER}/include/avnd/wrappers/process_adapter.hpp"
  "${AVND_FOLDER}/include/avnd/wrappers/controls_double.hpp"
  "${AVND_FOLDER}/include/avnd/wrappers/ranges.hpp"
  "${AVND_FOLDER}/include/avnd/wrappers/controls.hpp"
  "${AVND_FOLDER}/include/avnd/wrappers/bus_host_process_adapter.hpp"
  "${AVND_FOLDER}/include/avnd/wrappers/configure.hpp"
  "${AVND_FOLDER}/include/avnd/wrappers/control_display.hpp"
  "${AVND_FOLDER}/include/avnd/wrappers/controls_fp.hpp"
  "${AVND_FOLDER}/include/avnd/wrappers/controls_storage.hpp"
  "${AVND_FOLDER}/include/avnd/wrappers/effect_container.hpp"
  "${AVND_FOLDER}/include/avnd/wrappers/prepare.hpp"
  "${AVND_FOLDER}/include/avnd/wrappers/widgets.hpp"
  "${AVND_FOLDER}/include/avnd/wrappers/audio_channel_manager.hpp"
  "${AVND_FOLDER}/include/avnd/wrappers/callbacks_adapter.hpp"
  "${AVND_FOLDER}/include/avnd/wrappers/metadatas.hpp"
  "${AVND_FOLDER}/include/avnd/wrappers/process_execution.hpp"
  "${AVND_FOLDER}/include/avnd/introspection/layout.hpp"
  "${AVND_FOLDER}/include/avnd/introspection/channels.hpp"
  "${AVND_FOLDER}/include/avnd/introspection/gfx.hpp"
  "${AVND_FOLDER}/include/avnd/introspection/input.hpp"
  "${AVND_FOLDER}/include/avnd/introspection/midi.hpp"
  "${AVND_FOLDER}/include/avnd/introspection/modules.hpp"
  "${AVND_FOLDER}/include/avnd/introspection/output.hpp"
  "${AVND_FOLDER}/include/avnd/introspection/port.hpp"
  "${AVND_FOLDER}/include/avnd/introspection/widgets.hpp"
  "${AVND_FOLDER}/include/avnd/introspection/messages.hpp"
  "${AVND_FOLDER}/include/avnd/prefix.hpp"
  ${HALP_HEADERS}
)

target_include_directories(score_plugin_avnd
  PUBLIC
    "${AVND_FOLDER}/include"
  PRIVATE
    "$<BUILD_INTERFACE:${AVND_FOLDER}/examples>"
)
target_include_directories(score_plugin_avnd SYSTEM
  PRIVATE
    "$<BUILD_INTERFACE:${3RDPARTY_FOLDER}/csv2/include>"
)
target_link_libraries(score_plugin_avnd
  PUBLIC
    score_plugin_engine
    score_plugin_media
    libremidi
    $<BUILD_INTERFACE:dspfilters>
    $<BUILD_INTERFACE:gamma>
    $<$<BOOL:${CMAKE_CXX_SCAN_FOR_MODULES}>:$<BUILD_INTERFACE:avnd_halp_module>>

  PRIVATE
    $<BUILD_INTERFACE:rubberband>
)
if(TARGET kfr_dft)
  target_link_libraries(score_plugin_avnd PRIVATE
    "$<BUILD_INTERFACE:kfr>"
  )
  link_whole_archive(score_plugin_avnd PRIVATE kfr_dft)
  link_whole_archive(score_plugin_avnd PRIVATE kfr_dsp)
endif()
if(TARGET score_plugin_gfx)
  target_link_libraries(score_plugin_avnd PUBLIC score_plugin_gfx)
endif()

if(NOT AVND_DISABLE_COROUTINES)
  if(COROUTINES_FLAG)
    target_compile_options(
      score_plugin_avnd
      PUBLIC
        ${COROUTINES_FLAG}
    )
  endif()
else()
  target_compile_definitions(score_plugin_avnd PUBLIC AVND_DISABLE_COROUTINES)
endif()

# https://github.com/llvm/llvm-project/issues/136635
if(DEFINED ENV{GITHUB_REF})
  if(NOT MSVC)
    target_compile_options(
      score_plugin_avnd
      PUBLIC
        -g0
    )
  endif()
endif()

setup_score_plugin(score_plugin_avnd)

# Each object is a heavy template instantiation: one unity file for all of
# them needs more memory than the CI's arm64 runners have.
set_target_properties(score_plugin_avnd PROPERTIES UNITY_BUILD_BATCH_SIZE 24)

score_register_license(Avendish URL "https://github.com/celtera/avendish" FILES "${AVND_FOLDER}/LICENSE")
score_register_license(csv2 URL "https://github.com/p-ranav/csv2" FILES "${3RDPARTY_FOLDER}/csv2/LICENSE")
score_register_license(mio URL "https://github.com/mandreyel/mio" FILES "${3RDPARTY_FOLDER}/csv2/LICENSE.mio")
score_register_license(Alphanum NOTICES "${CMAKE_CURRENT_SOURCE_DIR}/AvndProcesses/Alphanum.hpp")

if((SCORE_PCH OR SCORE_AVND_PCH) AND NOT TARGET avnd_source_parser)
set(SCORE_AVND_PCH_HEADERS
  "${CMAKE_CURRENT_SOURCE_DIR}/Avnd/Factories.hpp"

  "${CMAKE_CURRENT_SOURCE_DIR}/Crousti/Attributes.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Crousti/Concepts.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Crousti/Executor.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Crousti/GfxNode.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Crousti/GpuNode.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Crousti/GpuComputeNode.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Crousti/GpuUtils.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Crousti/Layer.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Crousti/Metadatas.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Crousti/Metadata.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Crousti/Painter.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Crousti/ProcessModel.hpp"
  "${AVND_FOLDER}/include/avnd/prefix.hpp"
  ${HALP_HEADERS}
)

if(SCORE_PCH)
  target_precompile_headers(score_plugin_avnd PRIVATE ${SCORE_AVND_PCH_HEADERS})
endif()

# The plug-in's own PCH bakes in SCORE_PLUGIN_AVND_EXPORTS, which the export
# header tests: gcc refuses that PCH in any other target. avnd_score_plugin
# targets reuse this holder's PCH instead, built without the macro.
file(CONFIGURE
  OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/score_plugin_avnd_pch_dummy.cpp"
  CONTENT "")
add_library(score_plugin_avnd_pch STATIC
  "${CMAKE_CURRENT_BINARY_DIR}/score_plugin_avnd_pch_dummy.cpp")
target_link_libraries(score_plugin_avnd_pch PUBLIC score_plugin_avnd)
# The headers are C++: the C and Objective-C sources of those targets get none.
list(TRANSFORM SCORE_AVND_PCH_HEADERS
  REPLACE "^(.+)$" "$<$<COMPILE_LANGUAGE:CXX>:\\1>"
  OUTPUT_VARIABLE _avnd_pch_cxx_headers)
target_precompile_headers(score_plugin_avnd_pch PUBLIC ${_avnd_pch_cxx_headers})
set_target_properties(score_plugin_avnd_pch PROPERTIES FOLDER "Plugins")
endif()

set(AVND_ADDITIONAL_CLASSES)
set(AVND_CUSTOM_FACTORIES)
function(avnd_make_score)

  cmake_parse_arguments(AVND "DEVICE;OPTIMIZED" "TARGET;MAIN_CLASS;NAMESPACE" "SOURCES" ${ARGN})

  if(AVND_NAMESPACE)
    set(AVND_QUALIFIED "${AVND_NAMESPACE}::${AVND_MAIN_CLASS}")
  else()
    set(AVND_QUALIFIED "${AVND_MAIN_CLASS}")
  endif()

  list(GET AVND_SOURCES 0 AVND_MAIN_FILE)

  if(TARGET avnd_source_parser)
    set(AVND_REFLECTION_HELPERS_PRE "${CMAKE_BINARY_DIR}/${AVND_TARGET}_avnd.refl.pre.hpp")
    set(AVND_REFLECTION_HELPERS "${CMAKE_BINARY_DIR}/${AVND_TARGET}_avnd.refl.hpp")
    add_custom_command(
      OUTPUT "${AVND_REFLECTION_HELPERS}"
      COMMAND avnd_source_parser "${AVND_QUALIFIED}" "${AVND_MAIN_FILE}" "${AVND_REFLECTION_HELPERS}"
      DEPENDS avnd_source_parser
    )
  endif()

  if(AVND_DEVICE)
    set(source_proto "${CMAKE_CURRENT_SOURCE_DIR}/device-prototype.cpp.in")
  else()
    set(source_proto "${CMAKE_CURRENT_SOURCE_DIR}/prototype.cpp.in")
  endif()
  configure_file(
    "${source_proto}"
    "${CMAKE_BINARY_DIR}/${AVND_TARGET}_avnd.cpp"
    @ONLY
    NEWLINE_STYLE LF
  )

  target_sources(score_plugin_avnd PRIVATE
    ${AVND_SOURCES}
    "${CMAKE_BINARY_DIR}/${AVND_TARGET}_avnd.cpp"
  )

  set(AVND_STRUCT_TYPE struct)
  if(MSVC)
    # MSVC ABI requires parsing to detect struct vs class
    file(READ "${AVND_MAIN_FILE}" AVND_MAIN_HEADER_SOURCE)
    string(REGEX MATCH "class[ \t\r\n]+${AVND_MAIN_CLASS}[{ \t\r\n]+" AVND_TYPE_IS_CLASS_ABI "${AVND_MAIN_HEADER_SOURCE}")
    if(AVND_TYPE_IS_CLASS_ABI)
      set(AVND_STRUCT_TYPE class)
    endif()
  endif()

  if(AVND_OPTIMIZED)
    # An optimized object takes several GB to compile on its own: in a unity
    # file with other objects it needs more memory than the CI runners have.
    set_source_files_properties(
        ${AVND_SOURCES}
        "${CMAKE_BINARY_DIR}/${AVND_TARGET}_avnd.cpp"
      PROPERTIES
        SKIP_UNITY_BUILD_INCLUSION ON
    )
    if(NOT MSVC AND NOT SCORE_DEPLOYMENT_BUILD)
      set_source_files_properties(
          ${AVND_SOURCES}
          "${CMAKE_BINARY_DIR}/${AVND_TARGET}_avnd.cpp"
        PROPERTIES
          COMPILE_OPTIONS "${SCORE_AVND_OPT_FLAGS}"
          SKIP_PRECOMPILE_HEADERS ON
      )
    endif()
  endif()

  if(TARGET avnd_source_parser)
    target_sources(score_plugin_avnd PRIVATE
      "${AVND_REFLECTION_HELPERS}"
    )
    target_compile_definitions(score_plugin_avnd PUBLIC AVND_USE_TUPLET_TUPLE=1)
  endif()

  if(AVND_NAMESPACE)
    set(txt "namespace ${AVND_NAMESPACE} { ${AVND_STRUCT_TYPE} ${AVND_MAIN_CLASS}; } \n")
    set(txtf "::oscr::custom_factories<${AVND_NAMESPACE}::${AVND_MAIN_CLASS}>(fx, ctx, key); \n")
  else()
    set(txt "struct ${AVND_MAIN_CLASS}; \n")
    set(txtf "::oscr::custom_factories<${AVND_MAIN_CLASS}>(fx, ctx, key); \n")
  endif()

  set(AVND_ADDITIONAL_CLASSES "${AVND_ADDITIONAL_CLASSES}\n${txt}\n" PARENT_SCOPE)
  set(AVND_CUSTOM_FACTORIES "${AVND_CUSTOM_FACTORIES}\n${txtf}\n" PARENT_SCOPE)
endfunction()

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/AI/PromptComposer.hpp"
  TARGET prompt_composer
  MAIN_CLASS PromptComposer
  NAMESPACE ai
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/AI/PromptInterpolator.hpp"
  TARGET prompt_interpolator
  MAIN_CLASS PromptInterpolator
  NAMESPACE ai
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Utilities/ADSR.hpp"
  TARGET adsr
  MAIN_CLASS ADSR
  NAMESPACE ao
)
avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Utilities/ADSR.hpp"
  TARGET adsr_v2
  MAIN_CLASS ADSR_v2
  NAMESPACE ao
)
avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Audio/Bitcrush.hpp"
  TARGET bitcrush
  MAIN_CLASS Bitcrush
  NAMESPACE ao
)

# Dynamic Waveshaper uses the exact SST catalog shipped by Surge XT, not its
# eight-shape legacy Distortion effect. Keep the dependencies private to the
# adapter: SIMD headers/macros must not leak into every score/UI translation unit.
set(avnd_sst_waveshapers_SOURCE_DIR "${3RDPARTY_FOLDER}/sst-waveshapers")
set(avnd_sst_basic_blocks_SOURCE_DIR "${3RDPARTY_FOLDER}/sst-basic-blocks")
set(avnd_sst_filters_SOURCE_DIR "${3RDPARTY_FOLDER}/sst-filters")
set(avnd_simde_SOURCE_DIR "${3RDPARTY_FOLDER}/simde")
score_register_license(sst_waveshapers
  URL "https://github.com/surge-synthesizer/sst-waveshapers"
  FILES "${avnd_sst_waveshapers_SOURCE_DIR}/LICENSE.md")
score_register_license(sst_basic_blocks
  URL "https://github.com/surge-synthesizer/sst-basic-blocks"
  FILES "${avnd_sst_basic_blocks_SOURCE_DIR}/LICENSE.md")
score_register_license(SIMDe
  URL "https://github.com/simd-everywhere/simde"
  FILES "${avnd_simde_SOURCE_DIR}/COPYING")

add_library(avnd_dynamic_waveshaper_dependencies INTERFACE)
target_include_directories(avnd_dynamic_waveshaper_dependencies SYSTEM INTERFACE
  "${avnd_sst_waveshapers_SOURCE_DIR}/include"
  "${avnd_sst_basic_blocks_SOURCE_DIR}/include"
  "${avnd_simde_SOURCE_DIR}")
target_compile_definitions(avnd_dynamic_waveshaper_dependencies INTERFACE
  SURGE_XT_1X_WST=1 _USE_MATH_DEFINES=1)
if(WIN32)
  target_compile_definitions(avnd_dynamic_waveshaper_dependencies INTERFACE NOMINMAX)
endif()

add_library(avnd_dynamic_waveshaper STATIC
  "${AVND_FOLDER}/examples/Advanced/Audio/DynamicWaveshaper/SurgeShaper.cpp")
target_compile_features(avnd_dynamic_waveshaper PUBLIC cxx_std_20)
target_link_libraries(avnd_dynamic_waveshaper PRIVATE avnd_dynamic_waveshaper_dependencies)
set_target_properties(avnd_dynamic_waveshaper PROPERTIES
  POSITION_INDEPENDENT_CODE ON UNITY_BUILD OFF)
if(NOT MSVC)
  target_compile_options(avnd_dynamic_waveshaper PRIVATE -O3 -fno-fast-math)
endif()
target_link_libraries(score_plugin_avnd PRIVATE avnd_dynamic_waveshaper)
avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Audio/DynamicWaveshaper.hpp"
  TARGET dynamic_waveshaper
  MAIN_CLASS DynamicWaveshaper
  NAMESPACE ao
  OPTIMIZED)

# Character Filter keeps the SST filters++ implementation private to its DSP adapter.
score_register_license(sst_filters
  URL "https://github.com/surge-synthesizer/sst-filters"
  FILES "${avnd_sst_filters_SOURCE_DIR}/LICENSE.md")

add_library(avnd_character_filter STATIC
  "${AVND_FOLDER}/examples/Advanced/Audio/CharacterFilter/Dsp.cpp")
target_compile_features(avnd_character_filter PUBLIC cxx_std_20)
target_include_directories(avnd_character_filter SYSTEM PRIVATE
  "${avnd_sst_filters_SOURCE_DIR}/include"
  "${avnd_sst_basic_blocks_SOURCE_DIR}/include"
  "${avnd_simde_SOURCE_DIR}")
# Both adapters use the same header configuration (also avoiding an ODR mismatch).
# The 131072-sample comb ring holds a full 20 Hz period through 768 kHz host
# rates in Character Filter (2x oversampling), and through 384 kHz in Parametriq (4x).
target_compile_definitions(avnd_character_filter PRIVATE
  _USE_MATH_DEFINES=1 SST_FILTERS_COMB_EXTENSION_FACTOR=64)
if(WIN32)
  target_compile_definitions(avnd_character_filter PRIVATE NOMINMAX)
endif()
set_target_properties(avnd_character_filter PROPERTIES
  POSITION_INDEPENDENT_CODE ON UNITY_BUILD OFF)
if(NOT MSVC)
  target_compile_options(avnd_character_filter PRIVATE -O3 -fno-fast-math)
endif()
target_link_libraries(score_plugin_avnd PRIVATE avnd_character_filter)
avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Audio/CharacterFilter.hpp"
  TARGET character_filter
  MAIN_CLASS CharacterFilter
  NAMESPACE ao
  OPTIMIZED)

set(AVND_PARAMETRIQ "${AVND_FOLDER}/examples/Advanced/Parametriq")
# Upstream f3dec12 with the performance-v2 revision and a local addition:
# the comment at the top of Ivantsov/filters.h says which.
score_register_license(ivantsov_filters
  URL "https://github.com/yIvantsov/ivantsov-filters"
  FILES "${AVND_PARAMETRIQ}/Ivantsov/LICENSE"
  NOTICES "${AVND_PARAMETRIQ}/Ivantsov/filters.h")
add_library(avnd_parametric_eq STATIC
  "${AVND_PARAMETRIQ}/Model.cpp"
  "${AVND_PARAMETRIQ}/Dsp.cpp"
  "${AVND_PARAMETRIQ}/Response.cpp")
target_compile_features(avnd_parametric_eq PUBLIC cxx_std_20)
target_include_directories(avnd_parametric_eq SYSTEM PRIVATE
  "${avnd_sst_filters_SOURCE_DIR}/include"
  "${avnd_sst_basic_blocks_SOURCE_DIR}/include"
  "${avnd_simde_SOURCE_DIR}")
target_compile_definitions(avnd_parametric_eq PRIVATE
  _USE_MATH_DEFINES=1 SST_FILTERS_COMB_EXTENSION_FACTOR=64)
if(WIN32)
  target_compile_definitions(avnd_parametric_eq PRIVATE NOMINMAX)
endif()
set_target_properties(avnd_parametric_eq PROPERTIES
  POSITION_INDEPENDENT_CODE ON UNITY_BUILD OFF)
if(NOT MSVC)
  target_compile_options(avnd_parametric_eq PRIVATE -O3 -fno-fast-math)
endif()
target_link_libraries(avnd_parametric_eq PRIVATE dspfilters Threads::Threads)
target_link_libraries(score_plugin_avnd PRIVATE avnd_parametric_eq)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Parametriq/ParametricEq.hpp"
  TARGET parametric_eq
  MAIN_CLASS ParametricEq
  NAMESPACE examples
  OPTIMIZED)
avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Utilities/ControlToCV.hpp"
  TARGET control_to_cv
  MAIN_CLASS ControlToCV
  NAMESPACE ao
)
avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Utilities/CVToControl.hpp"
  TARGET cv_to_control
  MAIN_CLASS CVToControl
  NAMESPACE ao
)
avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Display/ColorDisplay.hpp"
  TARGET color_display
  MAIN_CLASS ColorDisplay
  NAMESPACE dspl
)
avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Audio/Dynamics.hpp"
  TARGET compressor
  MAIN_CLASS Compressor
  NAMESPACE ao
)
avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Audio/Dynamics.hpp"
  TARGET compressor_v2
  MAIN_CLASS Compressor_v2
  NAMESPACE ao
)
avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Audio/Dynamics.hpp"
  TARGET limiter
  MAIN_CLASS Limiter
  NAMESPACE ao
)
avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Audio/Dynamics.hpp"
  TARGET limiter_v2
  MAIN_CLASS Limiter_v2
  NAMESPACE ao
)
avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Audio/Echo.hpp"
  TARGET echo
  MAIN_CLASS Echo
  NAMESPACE ao
)
foreach(effect IN ITEMS
    Reverser Modulator Retrigger Gater Shuffler
    TapeStop BeatJuggler TimeShaper BeatStretch HalfTime Scratch
    Scatter PitchRepeat TapeRewind VinylBrake BufferFreeze)
  string(TOLOWER "${effect}" effect_name)
  avnd_make_score(
    SOURCES "${AVND_FOLDER}/examples/Advanced/Audio/${effect}.hpp"
    TARGET ${effect_name}
    MAIN_CLASS ${effect}
    NAMESPACE ao
  )
endforeach()
avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Audio/Flanger.hpp"
  TARGET flanger
  MAIN_CLASS Flanger
  NAMESPACE ao
)
avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Audio/Flanger.hpp"
  TARGET flanger_v2
  MAIN_CLASS Flanger_v2
  NAMESPACE ao
)
avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Audio/Gain.hpp"
  TARGET gain
  MAIN_CLASS Gain
  NAMESPACE ao
)
avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Audio/StereoMixer.hpp"
  TARGET stereo_mixer
  MAIN_CLASS StereoMixer
  NAMESPACE ao
)


avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/MidiScaler/MidiReader.hpp"
  TARGET midireader
  MAIN_CLASS MidiFileReader
  NAMESPACE mtk
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/MidiScaler/MidiFilter.hpp"
  TARGET midifilter
  MAIN_CLASS MidiFilter
  NAMESPACE mtk
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/MidiScaler/MidiScroller.hpp"
  TARGET midiscroller
  MAIN_CLASS MidiScroller
  NAMESPACE mtk
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/MidiScaler/MidiScaler.hpp"
  TARGET midiscaler
  MAIN_CLASS MidiScaler
  NAMESPACE mtk
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/MidiScaler/MidiEnvelope.hpp"
  TARGET midienvelope
  MAIN_CLASS MidiEnvelope
  NAMESPACE mtk
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/MidiScaler/MidiHumanizer.hpp"
  TARGET midihumanizer
  MAIN_CLASS MidiHumanizer
  NAMESPACE mtk
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/MidiScaler/MidiDelay.hpp"
  TARGET mididelay
  MAIN_CLASS MidiDelay
  NAMESPACE mtk
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/MidiScaler/MidiLife.hpp"
  TARGET midilife
  MAIN_CLASS MidiLife
  NAMESPACE mtk
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/MidiScaler/MidiSustain.hpp"
  TARGET midisustain
  MAIN_CLASS MidiSustain
  NAMESPACE mtk
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/MidiScaler/MidiDispatcher.hpp"
  TARGET mididispatcher
  MAIN_CLASS MidiDispatcher
  NAMESPACE mtk
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/MidiScaler/MidiMpe.hpp"
  TARGET midimpe
  MAIN_CLASS MidiMpe
  NAMESPACE mtk
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/MidiScaler/MidiTransform.hpp"
  TARGET miditransform
  MAIN_CLASS MidiTransform
  NAMESPACE mtk
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/MidiScaler/MidiValueShaper.hpp"
  TARGET midi_value_shaper
  MAIN_CLASS MidiValueShaper
  NAMESPACE mtk
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/MidiScaler/ValueToMidi.hpp"
  TARGET value_to_midi
  MAIN_CLASS ValueToMidi
  NAMESPACE mtk
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/MidiScaler/ArrayToMidi.hpp"
  TARGET array_to_midi
  MAIN_CLASS ArrayToMidi
  NAMESPACE mtk
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/MidiScaler/MidiRandomSequencer.hpp"
  TARGET midi_random_sequencer
  MAIN_CLASS MidiRandomSequencer
  NAMESPACE mtk
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/MidiScaler/MidiProgressionPlayer.hpp"
  TARGET midi_progression_player
  MAIN_CLASS MidiProgressionPlayer
  NAMESPACE mtk
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Midi/MidiGlide.hpp"
  TARGET midi_glide
  MAIN_CLASS MidiGlide
  NAMESPACE mo
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Ports/Essentia/stats/Entropy.hpp"
  TARGET essentia_entropy
  MAIN_CLASS Entropy
  NAMESPACE essentia_ports
)

avnd_make_score(
  SOURCES
    "${AVND_FOLDER}/examples/Ports/BarrVerb/BarrVerb.hpp"
    "${AVND_FOLDER}/examples/Ports/BarrVerb/rom.h"
  TARGET barrverb
  MAIN_CLASS BarrVerb
  NAMESPACE ao
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Patternal/Patternal.hpp"
  TARGET patternal
  MAIN_CLASS Processor
  NAMESPACE patternal
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Patternal/Melodial.hpp"
  TARGET melodial
  MAIN_CLASS Processor
  NAMESPACE melodial
)

avnd_make_score(
  SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/AvndProcesses/AddressTools.hpp"
  TARGET pattern_unfolder
  MAIN_CLASS PatternUnfolder
  NAMESPACE avnd_tools
)

avnd_make_score(
  SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/AvndProcesses/Combiner.hpp"
  TARGET pattern_combiner
  MAIN_CLASS PatternCombiner
  NAMESPACE avnd_tools
)

avnd_make_score(
  SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/AvndProcesses/Interpolator.hpp"
  TARGET interpolator
  MAIN_CLASS Interpolator
  NAMESPACE avnd_tools
)

avnd_make_score(
  SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/AvndProcesses/AudioRecorder.hpp"
  TARGET audio_recorder
  MAIN_CLASS AudioRecorder

  NAMESPACE avnd_tools
)

avnd_make_score(
  SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/AvndProcesses/DeviceRecorder.hpp"
  TARGET device_recorder
  MAIN_CLASS DeviceRecorder
  NAMESPACE avnd_tools
)

avnd_make_score(
  SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/AvndProcesses/Queue.hpp"
  TARGET queue
  MAIN_CLASS Queue
  NAMESPACE avnd_tools
)
avnd_make_score(
  SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/AvndProcesses/Sweeper.hpp"
  TARGET pattern_sweeper
  MAIN_CLASS PatternSweeper
  NAMESPACE avnd_tools
)

avnd_make_score(
  SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/AvndProcesses/PointTracker.hpp"
  TARGET point_tracker_2d
  MAIN_CLASS PointTracker2D
  NAMESPACE avnd_tools
)

avnd_make_score(
  SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/AvndProcesses/PointTracker.hpp"
  TARGET point_tracker_3d
  MAIN_CLASS PointTracker3D
  NAMESPACE avnd_tools
)

if(NOT SCORE_GCC_MEMORY_EXPLOSION)
avnd_make_score(
  SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/AvndProcesses/Table.hpp"
  TARGET table
  MAIN_CLASS Table
  NAMESPACE avnd_tools
)
avnd_make_score(
  SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/AvndProcesses/Table1D.hpp"
  TARGET avnd_table_1d
  MAIN_CLASS Table1D
  NAMESPACE avnd_tools
)
avnd_make_score(
  SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/AvndProcesses/Table2D.hpp"
  TARGET avnd_table_2d
  MAIN_CLASS Table2D
  NAMESPACE avnd_tools
)
endif()

avnd_make_score(
  SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/AvndProcesses/Spammer.hpp"
  TARGET pattern_spammer
  MAIN_CLASS Spammer
  NAMESPACE avnd_tools
)

avnd_make_score(
    SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/AvndProcesses/MIDISync.hpp"
    TARGET avnd_midi_sync
    MAIN_CLASS MIDISyncOut
    NAMESPACE mtk
)

avnd_make_score(
  SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/AvndProcesses/BeatTracker.hpp"
  TARGET beat_tracker
  MAIN_CLASS BeatTracker
  NAMESPACE avnd_tools
)

avnd_make_score(
  SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/AvndProcesses/EntityToMidi.hpp"
  TARGET entity_to_midi
  MAIN_CLASS EntityToMidi
  NAMESPACE avnd_tools
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Helpers/GradientScrubber.hpp"
  TARGET gradient_scrub
  MAIN_CLASS GradientScrub
  NAMESPACE examples::helpers
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Utilities/Counter.hpp"
  TARGET counter
  MAIN_CLASS Counter
  NAMESPACE examples
)
avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Utilities/Trigger.hpp"
  TARGET trigger
  MAIN_CLASS Trigger
  NAMESPACE examples
)
avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Utilities/Combine.hpp"
  TARGET combine
  MAIN_CLASS Combine
  NAMESPACE ao
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Utilities/ValueMixer.hpp"
  TARGET value_mixer
  MAIN_CLASS ValueMixer
  NAMESPACE ao
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Utilities/MultiChoice.hpp"
  TARGET multi_choice
  MAIN_CLASS MultiChoice
  NAMESPACE ao
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Utilities/VoiceSpread.hpp"
  TARGET voicespread
  MAIN_CLASS VoiceSpread
  NAMESPACE ao
)
avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Utilities/VoiceDistribute.hpp"
  TARGET voicedistribute
  MAIN_CLASS VoiceDistribute
  NAMESPACE ao
)
avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Utilities/Spread.hpp"
  TARGET spread
  MAIN_CLASS Spread
  NAMESPACE ao
)
avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Utilities/ValueFilter.hpp"
  TARGET value_filter
  MAIN_CLASS ValueFilter
  NAMESPACE ao
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Raw/Interpolator.hpp"
  TARGET exponential_smoothing
  MAIN_CLASS ExponentialSmoothing
  NAMESPACE examples
)

avnd_make_score(
  SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/AvndProcesses/Easetanbul.hpp"
  TARGET easetanbul
  MAIN_CLASS Easetanbul
  NAMESPACE ao
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Utilities/MapTool.hpp"
  TARGET map_tool
  MAIN_CLASS MapTool
  NAMESPACE ao
)


avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Utilities/ArrayTool.hpp"
  TARGET array_tool
  MAIN_CLASS ArrayTool
  NAMESPACE ao
)
avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Utilities/ArrayCombiner.hpp"
  TARGET array_combiner
  MAIN_CLASS ArrayCombiner
  NAMESPACE ao
)
avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Utilities/ArrayBest.hpp"
  TARGET array_best
  MAIN_CLASS ArrayBest
  NAMESPACE ao
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Utilities/ArrayFlattener.hpp"
  TARGET array_flattener
  MAIN_CLASS ArrayFlattener
  NAMESPACE ao
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Utilities/ArrayRecombiner.hpp"
  TARGET array_recombiner
  MAIN_CLASS ArrayRecombiner
  NAMESPACE ao
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Utilities/StringTool.hpp"
  TARGET string_tool
  MAIN_CLASS StringTool
  NAMESPACE ao
)
avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Utilities/StringTool.hpp"
  TARGET string_split
  MAIN_CLASS StringSplit
  NAMESPACE ao
)
avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Utilities/StringTool.hpp"
  TARGET string_join
  MAIN_CLASS StringJoin
  NAMESPACE ao
)
avnd_make_score(
  SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/AvndProcesses/StringBytes.hpp"
  TARGET avnd_string_to_bytes
  MAIN_CLASS StringToBytes
  NAMESPACE avnd_tools
)
avnd_make_score(
  SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/AvndProcesses/StringBytes.hpp"
  TARGET avnd_bytes_to_string
  MAIN_CLASS BytesToString
  NAMESPACE avnd_tools
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Utilities/FileIO.hpp"
  TARGET file_read
  MAIN_CLASS FileRead
  NAMESPACE examples
)
avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Utilities/FileIO.hpp"
  TARGET file_read_line
  MAIN_CLASS FileReadLine
  NAMESPACE examples
)
avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Utilities/FileIO.hpp"
  TARGET file_write
  MAIN_CLASS FileWrite
  NAMESPACE examples
)

avnd_make_score(
  SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/AvndProcesses/ValueSerialization.hpp"
  TARGET deserialize
  MAIN_CLASS Deserialize
  NAMESPACE avnd_tools
)
avnd_make_score(
  SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/AvndProcesses/ValueSerialization.hpp"
  TARGET serialize
  MAIN_CLASS Serialize
  NAMESPACE avnd_tools
)
avnd_make_score(
  SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/AvndProcesses/Rendezvous.hpp"
  TARGET rendezvous
  MAIN_CLASS Rendezvous
  NAMESPACE avnd_tools
)
avnd_make_score(
  SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/AvndProcesses/MessageRate.hpp"
  TARGET message_rate
  MAIN_CLASS MessageRate
  NAMESPACE avnd_tools
)
avnd_make_score(
  SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/AvndProcesses/Switch.hpp"
  TARGET value_switch
  MAIN_CLASS Switch
  NAMESPACE ao
)
avnd_make_score(
  SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/AvndProcesses/Regex.hpp"
  TARGET regex
  MAIN_CLASS Regex
  NAMESPACE ao
)


avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Utilities/Tweener.hpp"
  TARGET tweener
  MAIN_CLASS Tweener
  NAMESPACE ao
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Utilities/Accumulator.hpp"
  TARGET accumulator
  MAIN_CLASS Accumulator
  NAMESPACE ao
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Utilities/Calibrator.hpp"
  TARGET calibrator
  MAIN_CLASS Calibrator
  NAMESPACE ao
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Utilities/RangeFilter.hpp"
  TARGET range_filter
  MAIN_CLASS RangeFilter
  NAMESPACE ao
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Audio/AudioSum.hpp"
  TARGET audio_sum
  MAIN_CLASS AudioSum
  NAMESPACE ao
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Audio/MonoMix.hpp"
  TARGET mono_mix_8
  MAIN_CLASS MonoMix
  NAMESPACE ao
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Audio/QuadPan.hpp"
  TARGET quad_pan
  MAIN_CLASS QuadPan
  NAMESPACE ao
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Audio/Silence.hpp"
  TARGET silence
  MAIN_CLASS Silence
  NAMESPACE ao
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Synth/Wavecycle.hpp"
  TARGET wavecycle
  MAIN_CLASS Wavecycle
  NAMESPACE ao
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Image/LightnessSampler.hpp"
  TARGET lightness_sampler
  MAIN_CLASS LightnessSampler
  NAMESPACE vo
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Image/LightnessComputer.hpp"
  TARGET lightness_computer
  MAIN_CLASS LightnessComputer
  NAMESPACE vo
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Gpu/SolidColor.hpp"
  TARGET gpu_solid_color
  MAIN_CLASS GpuSolidColorExample
  NAMESPACE examples
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Gpu/Compute.hpp"
  TARGET gpu_compute
  MAIN_CLASS GpuComputeExample
  NAMESPACE examples
)

if(NOT EMSCRIPTEN)
avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Raw/ProcessLauncher.hpp"
  TARGET avnd_process
  MAIN_CLASS ProcessLauncher
  NAMESPACE examples
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Raw/Shell.hpp"
  TARGET avnd_shell
  MAIN_CLASS Shell
  NAMESPACE examples
)
endif()

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Helpers/ValueDelay.hpp"
  TARGET avnd_value_delay
  MAIN_CLASS ValueDelay
  NAMESPACE examples::helpers
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Helpers/Poles.hpp"
  TARGET avnd_poles
  MAIN_CLASS Poles
  NAMESPACE examples::helpers
)

avnd_make_score(
  SOURCES
    "${AVND_FOLDER}/examples/Advanced/AudioParticles/AudioParticles.hpp"
    "${AVND_FOLDER}/examples/Advanced/AudioParticles/AudioParticles.cpp"
  TARGET avnd_audio_particles
  MAIN_CLASS AudioParticles
  NAMESPACE ao
)
avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Helpers/AudioChannelSelector.hpp"
  TARGET avnd_channel_selector
  MAIN_CLASS AudioChannelSelector
  NAMESPACE examples::helpers
)
avnd_make_score(
  SOURCES
    "${AVND_FOLDER}/examples/Advanced/GeoZones/GeoZones.hpp"
    "${AVND_FOLDER}/examples/Advanced/GeoZones/GeoZones.cpp"
  TARGET geozones
  MAIN_CLASS GeoZones
  NAMESPACE co
)

avnd_make_score(
    SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/AvndProcesses/Teleplot.hpp"
  TARGET teleplot
  MAIN_CLASS Teleplot
  NAMESPACE avnd_tools
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Helpers/SpriteReader.hpp"
  TARGET sprite_reader
  MAIN_CLASS SpriteReader
  NAMESPACE examples::helpers
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/UI/LEDView.hpp"
  TARGET led_view
  MAIN_CLASS LEDView
  NAMESPACE uo
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/UI/PulseView.hpp"
  TARGET pulse_view
  MAIN_CLASS PulseView
  NAMESPACE uo
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/UI/2DView.hpp"
  TARGET point2d_view
  MAIN_CLASS Point2DView
  NAMESPACE uo
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Raw/TimingSplitter.hpp"
  TARGET timing_splitter
  MAIN_CLASS TimingSplitter
  NAMESPACE examples
)
avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Spatialization/DBAP.hpp"
  TARGET avnd_dbap_2d
  MAIN_CLASS DBAP_2d
  NAMESPACE ao
)
avnd_make_score(
    SOURCES "${AVND_FOLDER}/examples/Advanced/Spatialization/DBAP.hpp"
    TARGET avnd_dbap_3d
    MAIN_CLASS DBAP_3d
    NAMESPACE ao
)


avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Utilities/RepetitionFilter.hpp"
  TARGET repetition_filter
  MAIN_CLASS RepetitionFilter
  NAMESPACE ao
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Utilities/Repeat.hpp"
  TARGET repeat
  MAIN_CLASS Repeat
  NAMESPACE ao
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Utilities/Mux.hpp"
  TARGET mux
  MAIN_CLASS Mux
  NAMESPACE ao
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Utilities/Demux.hpp"
  TARGET demux
  MAIN_CLASS Demux
  NAMESPACE ao
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Utilities/FlipFlop.hpp"
  TARGET flipflop
  MAIN_CLASS FlipFlop
  NAMESPACE ao
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Utilities/Spigot.hpp"
  TARGET spigot
  MAIN_CLASS Spigot
  NAMESPACE ao
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Utilities/Enumerator.hpp"
  TARGET enumerator
  MAIN_CLASS Enumerator
  NAMESPACE ao
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Midi/MidiSyncInput.hpp"
  TARGET midi_sync_input
  MAIN_CLASS MIDISyncIn
  NAMESPACE mo
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Utilities/TimecodeSynchronizer.hpp"
  TARGET timecode_synchronizer
  MAIN_CLASS TimecodeSynchronizer
  NAMESPACE ao
)

avnd_make_score(
  SOURCES "${AVND_FOLDER}/examples/Advanced/Audio/Splitter.hpp"
  TARGET audio_splitter
  MAIN_CLASS AudioSplitter
  NAMESPACE ao
)

avnd_make_score(
  SOURCES
    "${AVND_FOLDER}/examples/Advanced/UI/Widgets.hpp"
  TARGET ui_impulse
  MAIN_CLASS Impulse
  NAMESPACE uo
)
avnd_make_score(
  SOURCES
    "${AVND_FOLDER}/examples/Advanced/UI/Widgets.hpp"
  TARGET ui_bang
  MAIN_CLASS Bang
  NAMESPACE uo
)
avnd_make_score(
  SOURCES
    "${AVND_FOLDER}/examples/Advanced/UI/Widgets.hpp"
  TARGET ui_heldbutton
  MAIN_CLASS HeldButton
  NAMESPACE uo
)
avnd_make_score(
  SOURCES
    "${AVND_FOLDER}/examples/Advanced/UI/Widgets.hpp"
  TARGET ui_float
  MAIN_CLASS Float
  NAMESPACE uo
)
avnd_make_score(
  SOURCES
    "${AVND_FOLDER}/examples/Advanced/UI/Widgets.hpp"
  TARGET ui_int
  MAIN_CLASS Integer
  NAMESPACE uo
)
avnd_make_score(
  SOURCES
    "${AVND_FOLDER}/examples/Advanced/UI/Widgets.hpp"
  TARGET ui_string
  MAIN_CLASS String
  NAMESPACE uo
)

avnd_make_score(
  SOURCES
    "${AVND_FOLDER}/examples/Advanced/UI/Widgets.hpp"
  TARGET ui_knob
  MAIN_CLASS Knob
  NAMESPACE uo
)
avnd_make_score(
  SOURCES
    "${AVND_FOLDER}/examples/Advanced/UI/Widgets.hpp"
  TARGET avnd_vec2i
  MAIN_CLASS Vec2i
  NAMESPACE uo
)
avnd_make_score(
  SOURCES
    "${AVND_FOLDER}/examples/Advanced/UI/Widgets.hpp"
  TARGET avnd_vec3i
  MAIN_CLASS Vec3i
  NAMESPACE uo
)
avnd_make_score(
  SOURCES
    "${AVND_FOLDER}/examples/Advanced/UI/Widgets.hpp"
  TARGET avnd_vec4i
  MAIN_CLASS Vec4i
  NAMESPACE uo
)
avnd_make_score(
  SOURCES
    "${AVND_FOLDER}/examples/Advanced/UI/Widgets.hpp"
  TARGET avnd_vec2f
  MAIN_CLASS Vec2f
  NAMESPACE uo
)
avnd_make_score(
  SOURCES
    "${AVND_FOLDER}/examples/Advanced/UI/Widgets.hpp"
  TARGET avnd_vec3f
  MAIN_CLASS Vec3f
  NAMESPACE uo
)
avnd_make_score(
  SOURCES
    "${AVND_FOLDER}/examples/Advanced/UI/Widgets.hpp"
  TARGET avnd_vec4f
  MAIN_CLASS Vec4f
  NAMESPACE uo
)
avnd_make_score(
  SOURCES
    "${AVND_FOLDER}/examples/Advanced/UI/Multislider.hpp"
  TARGET ui_multislider
  MAIN_CLASS Multislider
  NAMESPACE uo
)



# avnd_score_plugin_add(
#     BASE_TARGET score_plugin_avnd
#     SOURCES
#       AvndDevices/HTTPServer.hpp
#     TARGET http_server_device
#     MAIN_CLASS HTTPServer
#     NAMESPACE ad
#     DEVICE
# )
# find_package(OpenSSL)
# target_link_libraries(score_plugin_avnd PRIVATE OpenSSL::SSL OpenSSL::Crypto)

file(CONFIGURE OUTPUT
     "${CMAKE_BINARY_DIR}/include.avnd.cpp"
     CONTENT "${AVND_ADDITIONAL_CLASSES}\nstatic void all_custom_factories(auto& fx, auto& ctx, auto& key) { ${AVND_CUSTOM_FACTORIES} }\n"
     NEWLINE_STYLE LF)


### Tests ###
if(TARGET Catch2::Catch2WithMain)
function(addAvndTest TESTNAME TESTSRCS)
    add_executable(Avnd_${TESTNAME} ${TESTSRCS})
    setup_score_common_test_features(Avnd_${TESTNAME})

    target_include_directories(Avnd_${TESTNAME}
      PUBLIC
        "${AVND_FOLDER}/include"
    )
    target_link_libraries(Avnd_${TESTNAME} PRIVATE ossia Catch2::Catch2WithMain score_plugin_avnd)
    add_test(NAME Avnd_${TESTNAME}_target COMMAND Avnd_${TESTNAME})
endFunction()

# Commands
addAvndTest(ossia_value_Test
             "${CMAKE_CURRENT_SOURCE_DIR}/Tests/from_ossia_value_Test.cpp")
addAvndTest(ossia_voices_Test
             "${AVND_FOLDER}/tests/test_ossia_voices.cpp")
addAvndTest(ossia_audio_Test
             "${AVND_FOLDER}/tests/test_ossia_audio.cpp")
addAvndTest(point_tracker_Test
             "${CMAKE_CURRENT_SOURCE_DIR}/Tests/PointTracker_Test.cpp")
target_include_directories(Avnd_point_tracker_Test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
addAvndTest(entity_to_midi_Test
             "${CMAKE_CURRENT_SOURCE_DIR}/Tests/EntityToMidi_Test.cpp")
target_include_directories(Avnd_entity_to_midi_Test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
addAvndTest(port_unit_Test
             "${CMAKE_CURRENT_SOURCE_DIR}/Tests/port_unit_Test.cpp")
addAvndTest(control_domain_Test
             "${CMAKE_CURRENT_SOURCE_DIR}/Tests/control_domain_Test.cpp")
addAvndTest(enum_port_Test
             "${CMAKE_CURRENT_SOURCE_DIR}/Tests/enum_port_Test.cpp")
addAvndTest(utilities_Test
             "${CMAKE_CURRENT_SOURCE_DIR}/Tests/Utilities_Test.cpp")
target_include_directories(Avnd_utilities_Test PRIVATE "${AVND_FOLDER}" "${CMAKE_CURRENT_SOURCE_DIR}")
addAvndTest(shell_Test
             "${CMAKE_CURRENT_SOURCE_DIR}/Tests/Shell_Test.cpp")
target_include_directories(Avnd_shell_Test PRIVATE "${AVND_FOLDER}")
target_link_libraries(Avnd_shell_Test PRIVATE ${QT_PREFIX}::Core)
addAvndTest(port_is_event_Test
             "${CMAKE_CURRENT_SOURCE_DIR}/Tests/port_is_event_Test.cpp")
target_include_directories(Avnd_port_is_event_Test PRIVATE "${AVND_FOLDER}")
addAvndTest(value_serialization_Test
             "${CMAKE_CURRENT_SOURCE_DIR}/Tests/ValueSerialization_Test.cpp")
target_include_directories(Avnd_value_serialization_Test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(Avnd_value_serialization_Test PRIVATE ${QT_PREFIX}::Core)
addAvndTest(string_tool_Test
             "${CMAKE_CURRENT_SOURCE_DIR}/Tests/StringTool_Test.cpp")
target_include_directories(Avnd_string_tool_Test PRIVATE
  "${AVND_FOLDER}/examples" "${CMAKE_CURRENT_SOURCE_DIR}")
addAvndTest(file_io_Test
             "${CMAKE_CURRENT_SOURCE_DIR}/Tests/FileIO_Test.cpp")
target_include_directories(Avnd_file_io_Test PRIVATE "${AVND_FOLDER}/examples")
target_link_libraries(Avnd_file_io_Test PRIVATE Threads::Threads)
addAvndTest(rendezvous_Test
             "${CMAKE_CURRENT_SOURCE_DIR}/Tests/Rendezvous_Test.cpp")
target_include_directories(Avnd_rendezvous_Test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
addAvndTest(message_rate_Test
             "${CMAKE_CURRENT_SOURCE_DIR}/Tests/MessageRate_Test.cpp")
target_include_directories(Avnd_message_rate_Test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
addAvndTest(rate_limiter_Test
             "${CMAKE_CURRENT_SOURCE_DIR}/Tests/RateLimiter_Test.cpp")
target_include_directories(Avnd_rate_limiter_Test PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/../score-plugin-fx")
addAvndTest(switch_Test
             "${CMAKE_CURRENT_SOURCE_DIR}/Tests/Switch_Test.cpp")
target_include_directories(Avnd_switch_Test PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}" "${AVND_FOLDER}/examples")
addAvndTest(regex_Test
             "${CMAKE_CURRENT_SOURCE_DIR}/Tests/Regex_Test.cpp")
target_include_directories(Avnd_regex_Test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
addAvndTest(adsr_Test
             "${CMAKE_CURRENT_SOURCE_DIR}/Tests/ADSR_Test.cpp")
target_include_directories(Avnd_adsr_Test PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}" "${AVND_FOLDER}/examples")

add_executable(Avnd_dynamic_waveshaper_Test
  "${AVND_FOLDER}/tests/objects/dynamic_waveshaper.cpp")
setup_score_common_test_features(Avnd_dynamic_waveshaper_Test)
target_include_directories(Avnd_dynamic_waveshaper_Test PRIVATE
  "${AVND_FOLDER}" "${OSSIA_3RDPARTY_FOLDER}/magic_enum/include")
target_link_libraries(Avnd_dynamic_waveshaper_Test PRIVATE
  avnd_dynamic_waveshaper Boost::boost Catch2::Catch2WithMain)
add_test(NAME Avnd_dynamic_waveshaper_Test_target COMMAND Avnd_dynamic_waveshaper_Test)

add_executable(Avnd_polyphony_channels_Test
  "${AVND_FOLDER}/tests/objects/polyphony_channels.cpp")
setup_score_common_test_features(Avnd_polyphony_channels_Test)
target_include_directories(Avnd_polyphony_channels_Test PRIVATE
  "${AVND_FOLDER}/include" "${OSSIA_3RDPARTY_FOLDER}/magic_enum/include")
target_link_libraries(Avnd_polyphony_channels_Test PRIVATE Boost::boost Catch2::Catch2WithMain)
add_test(NAME Avnd_polyphony_channels_Test_target COMMAND Avnd_polyphony_channels_Test)

add_executable(Avnd_character_filter_Test
  "${AVND_FOLDER}/tests/objects/character_filter.cpp")
setup_score_common_test_features(Avnd_character_filter_Test)
target_include_directories(Avnd_character_filter_Test PRIVATE
  "${AVND_FOLDER}" "${OSSIA_3RDPARTY_FOLDER}/magic_enum/include")
target_link_libraries(Avnd_character_filter_Test PRIVATE
  avnd_character_filter Catch2::Catch2WithMain)
add_test(NAME Avnd_character_filter_Test_target COMMAND Avnd_character_filter_Test)

add_executable(Avnd_parametric_eq_Test
  "${AVND_FOLDER}/tests/objects/parametric_eq.cpp")
setup_score_common_test_features(Avnd_parametric_eq_Test)
target_include_directories(Avnd_parametric_eq_Test PRIVATE
  "${AVND_FOLDER}" "${AVND_FOLDER}/include"
  "${OSSIA_3RDPARTY_FOLDER}/magic_enum/include")
target_link_libraries(Avnd_parametric_eq_Test PRIVATE
  avnd_parametric_eq Boost::boost Catch2::Catch2WithMain)
add_test(NAME Avnd_parametric_eq_Test_target COMMAND Avnd_parametric_eq_Test)
endif()

set(CMAKE_AUTOMOC OFF)

if(SCORE_INSTALL_HEADERS)
  install(
    FILES
      prototype.cpp.in
      plugin_prototype.hpp.in
      plugin_prototype.cpp.in
    DESTINATION lib/cmake/score
    COMPONENT Devel
    OPTIONAL
  )
endif()


# UBSan at -O1 is pathological on these TUs (>420 s / 5.7 GB on the worst one);
# dropping the optimisation level under UBSan takes it to ~14 s with full
# sanitizer coverage. A sanitizer build is not a performance build; this costs
# nothing that matters there.
if(CMAKE_CXX_FLAGS MATCHES "sanitize=[a-z,]*undefined")
  target_compile_options(score_plugin_avnd PRIVATE -O0)
  message(STATUS "score_plugin_avnd: -O0 (UBSan + -O1 is superlinear here)")
endif()
