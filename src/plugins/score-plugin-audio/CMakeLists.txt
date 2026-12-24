project(score_plugin_audio LANGUAGES CXX)

score_common_setup()

# Files & main target
set(HDRS
    "${CMAKE_CURRENT_SOURCE_DIR}/Audio/Settings/Model.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Audio/Settings/PortLists.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Audio/Settings/PortNames.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Audio/Settings/Presenter.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Audio/Settings/View.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Audio/Settings/Factory.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Audio/AudioInterface.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Audio/JackInterface.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Audio/ALSAInterface.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Audio/ALSAMiniAudioInterface.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Audio/ALSAPortAudioInterface.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Audio/ASIOInterface.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Audio/ASIOPortAudioInterface.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Audio/CoreAudioInterface.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Audio/CoreAudioPortAudioInterface.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Audio/DummyInterface.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Audio/GenericMiniAudioInterface.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Audio/GenericPortAudioInterface.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Audio/MMEPortAudioInterface.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Audio/PipeWireInterface.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Audio/PortAudioInterface.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Audio/SDLInterface.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Audio/WASMMiniAudioInterface.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Audio/WASAPIPortAudioInterface.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Audio/WASAPIMiniAudioInterface.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Audio/WDMKSPortAudioInterface.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Audio/AudioApplicationPlugin.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Audio/AudioPreviewExecutor.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Audio/AudioTick.hpp"

    "${CMAKE_CURRENT_SOURCE_DIR}/score_plugin_audio.hpp"
    )
set(SRCS

"${CMAKE_CURRENT_SOURCE_DIR}/Audio/Settings/Model.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Audio/Settings/PortLists.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Audio/Settings/Presenter.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Audio/Settings/View.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Audio/AudioInterface.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Audio/ALSAInterface.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Audio/ALSAPortAudioInterface.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Audio/GenericPortAudioInterface.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Audio/JackInterface.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Audio/PipeWireInterface.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Audio/AudioApplicationPlugin.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Audio/AudioPreviewExecutor.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Audio/AudioTick.cpp"

"${CMAKE_CURRENT_SOURCE_DIR}/score_plugin_audio.cpp"
)


add_library(${PROJECT_NAME} ${SRCS} ${HDRS})

if(OSSIA_PROTOCOL_AUDIO)
    target_sources(${PROJECT_NAME} PRIVATE
      "${CMAKE_CURRENT_SOURCE_DIR}/Audio/AudioBus.hpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/Audio/AudioBus.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/Audio/AudioDevice.hpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/Audio/AudioDevice.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/Audio/BusDialog.hpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/Audio/BusDialog.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/Audio/PortGain.hpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/Audio/PortGain.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/Audio/RoutingMatrix.hpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/Audio/RoutingMatrix.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/Audio/AudioRouting.hpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/Audio/AudioRouting.cpp"
    )
    score_generate_command_list_file(${PROJECT_NAME}
      "${CMAKE_CURRENT_SOURCE_DIR}/Audio/PortGain.hpp;${CMAKE_CURRENT_SOURCE_DIR}/Audio/AudioRouting.hpp")
else()
    score_generate_command_list_file(${PROJECT_NAME} "")
endif()

target_link_libraries(${PROJECT_NAME}
        PRIVATE
          ${QT_PREFIX}::Core ${QT_PREFIX}::Widgets
          score_lib_base score_lib_device score_lib_state score_plugin_scenario score_plugin_deviceexplorer
          ossia
)

if(UNIX AND NOT APPLE AND NOT EMSCRIPTEN AND NOT WIN32)
  include(deps/zita-alsa-pcmi)
  if(TARGET zita-alsa-pcmi)
    score_register_license(zita-alsa-pcmi URL "https://kokkinizita.linuxaudio.org/linuxaudio" FILES "${OSSIA_3RDPARTY_FOLDER}/zita-alsa-pcmi/COPYING")
    target_link_libraries(${PROJECT_NAME} PRIVATE "$<BUILD_INTERFACE:zita-alsa-pcmi>" "$<BUILD_INTERFACE:kfr>")
    score_declare_feature(alsa_pcm)
  endif()
endif()

if(OSSIA_ENABLE_PORTAUDIO)
  target_link_libraries(${PROJECT_NAME} PRIVATE $<BUILD_INTERFACE:PortAudio::PortAudio>)
  score_declare_feature(portaudio)
endif()

if(OSSIA_ENABLE_JACK)
  target_link_libraries(${PROJECT_NAME} PRIVATE $<BUILD_INTERFACE:jack::jack>)
  score_declare_feature(jack)
endif()

if(OSSIA_ENABLE_PIPEWIRE)
  # include-only; libpipewire is dlopened by libremidi at runtime
  if(TARGET pipewire::pipewire)
    get_target_property(_pw_includes pipewire::pipewire INTERFACE_INCLUDE_DIRECTORIES)
    if(_pw_includes)
      target_include_directories(${PROJECT_NAME} SYSTEM PRIVATE ${_pw_includes})
    endif()
  endif()
  score_declare_feature(pipewire)
endif()

if(OSSIA_ENABLE_ASIO AND TARGET asio::sdk)
  target_link_libraries(${PROJECT_NAME} PRIVATE $<BUILD_INTERFACE:asio::sdk>)
  list(APPEND SCORE_FEATURES_LIST asio)
endif()

if(OSSIA_ENABLE_SDL)
  target_link_libraries(${PROJECT_NAME} PRIVATE $<BUILD_INTERFACE:ossia::sdl2>)
  score_declare_feature(sdl)
endif()

if(LINUX OR BSD OR APPLE OR EMSCRIPTEN OR WIN32)
  target_include_directories(${PROJECT_NAME} SYSTEM PRIVATE "${OSSIA_3RDPARTY_FOLDER}/miniaudio")
  score_register_license(miniaudio URL "https://miniaud.io" FILES "${OSSIA_3RDPARTY_FOLDER}/miniaudio/LICENSE")
  if(APPLE)
    target_link_libraries(${PROJECT_NAME} PRIVATE "-framework AudioUnit")
  endif()
  if(EMSCRIPTEN)
    target_compile_definitions(${PROJECT_NAME} PRIVATE MA_ENABLE_AUDIO_WORKLETS MA_ENABLE_WEBAUDIO)
    target_link_options(${PROJECT_NAME} PUBLIC -sAUDIO_WORKLET=1 -sWASM_WORKERS=1)
    set(SCORE_AUDIO_WORKLET_PREJS "${CMAKE_CURRENT_SOURCE_DIR}/audio-worklet-performance.js")
    target_link_options(${PROJECT_NAME} PUBLIC "SHELL:--pre-js ${SCORE_AUDIO_WORKLET_PREJS}")
    set_property(TARGET ${PROJECT_NAME} APPEND PROPERTY LINK_DEPENDS "${SCORE_AUDIO_WORKLET_PREJS}")
  endif()
endif()
setup_score_plugin(${PROJECT_NAME})
