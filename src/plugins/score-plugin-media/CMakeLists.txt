project(score_plugin_media LANGUAGES CXX)

include(ExternalProject)
score_common_setup()

# Packages
find_package(${QT_VERSION} REQUIRED COMPONENTS Core Widgets)
# POSTPROC is not requested: libpostproc was removed in ffmpeg 8, so naming it
# as a component only makes find_package report FFmpeg missing. FindFFmpeg still
# looks it up opportunistically for an older distro ffmpeg, and every use of it
# below is guarded by if(TARGET postproc).
find_package(FFmpeg COMPONENTS AVCODEC AVFORMAT AVDEVICE AVUTIL SWRESAMPLE SWSCALE)

if(UNIX AND NOT APPLE)
  find_package(ZLIB QUIET)
endif()

# Files & main target
set(HDRS ${HDRS}
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/AudioArray.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Libav.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Tempo.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/AudioFileChooserWidget.hpp"

    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Commands/ChangeAudioFile.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Commands/MediaCommandFactory.hpp"

    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Inspector/AudioInspector.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Inspector/Factory.hpp"

    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Sound/SoundFactory.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Sound/SoundThumbnail.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Sound/SoundMetadata.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Sound/SoundModel.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Sound/SoundPresenter.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Sound/SoundView.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Sound/WaveformComputer.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Sound/WaveformRenderer.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Sound/QImagePool.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Sound/Drop/SoundDrop.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Sound/SoundComponent.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Sound/SoundLibraryHandler.hpp"

    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Effect/Settings/Model.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Effect/Settings/Presenter.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Effect/Settings/View.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Effect/Settings/Factory.hpp"

    "${CMAKE_CURRENT_SOURCE_DIR}/Media/AudioPluginCache.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/PluginScanner.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Effect/Settings/PluginTab.hpp"

    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Step/Commands.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Step/Metadata.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Step/Executor.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Step/Factory.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Step/Inspector.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Step/Model.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Step/Presenter.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Step/StepNode.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Step/View.hpp"

    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Merger/Commands.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Merger/Metadata.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Merger/Executor.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Merger/Factory.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Merger/Inspector.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Merger/Model.hpp"

    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Metro/MetroNode.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Metro/MetroMetadata.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Metro/MetroExecutor.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Metro/MetroFactory.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Metro/MetroModel.hpp"

    "${CMAKE_CURRENT_SOURCE_DIR}/Media/AudioDecoder.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/WavMetadata.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/AiffMetadata.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/AudioLoopMetadata.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/AudioProbe.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/AudioProbeCache.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/PathHints.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/WavImportPolicy.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/AudioTrimmer.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/MediaFileHandle.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/LibavMediaInfo.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/RMSData.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/SndfileDecoder.hpp"

    "${CMAKE_CURRENT_SOURCE_DIR}/Mixer/MixerPanel.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Mixer/MixerStrips.hpp"

    "${CMAKE_CURRENT_SOURCE_DIR}/Video/VideoInterface.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Video/VideoPixelFormat.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Sound/SoundThumbnail.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Video/VideoPixelFormat.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Video/VideoDecoder.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Video/CameraInput.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Video/CameraPermission.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Video/WebCameraInput.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Video/LibavStreamInput.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Video/GStreamerCompatibility.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Video/DecoderThreading.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Video/FrameAccess.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Video/PlaybackTime.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Video/GpuFormats.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Video/Thumbnailer.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Video/FrameQueue.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Video/LibavInterrupt.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Video/Rescale.hpp"

    "${CMAKE_CURRENT_SOURCE_DIR}/score_plugin_media.hpp"
)

set(SRCS
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/DRWav.cpp"

    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Commands/ChangeAudioFile.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Commands/MediaCommandFactory.cpp"

    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Inspector/AudioInspector.cpp"

    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Sound/SoundModel.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Sound/SoundSchematic.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Sound/SoundPresenter.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Sound/SoundView.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Sound/WaveformComputer.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Sound/WaveformRenderer.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Sound/Drop/SoundDrop.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Sound/SoundComponent.cpp"

    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Effect/Settings/Model.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Effect/Settings/Presenter.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Effect/Settings/View.cpp"

    "${CMAKE_CURRENT_SOURCE_DIR}/Media/PluginScanner.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Effect/Settings/PluginTab.cpp"

    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Step/Executor.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Step/Model.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Step/Factory.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Step/View.cpp"

    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Merger/Executor.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Merger/Model.cpp"

    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Metro/MetroExecutor.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Metro/MetroModel.cpp"

    "${CMAKE_CURRENT_SOURCE_DIR}/Media/AudioFileChooserWidget.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/MediaFileHandle.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/MediaFileHandle.libav.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/MediaFileHandle.libavstream.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/MediaFileHandle.mmap.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/MediaFileHandle.sndfile.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/MediaFileHandle.waveform.cpp"

    "${CMAKE_CURRENT_SOURCE_DIR}/Media/LibavMediaInfo.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/RMSData.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/SndfileDecoder.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/Tempo.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/AudioDecoder.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/WavMetadata.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/AiffMetadata.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/AudioLoopMetadata.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/AudioProbe.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/AudioProbeCache.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/PathHints.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/WavImportPolicy.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/AudioTrimmer.cpp"

    "${CMAKE_CURRENT_SOURCE_DIR}/Mixer/MixerPanel.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Mixer/MixerStrips.cpp"

    "${CMAKE_CURRENT_SOURCE_DIR}/Video/VideoDecoder.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Video/CameraInput.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Video/CameraPermission.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Video/WebCameraInput.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Video/LibavStreamInput.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Video/Thumbnailer.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Video/FrameQueue.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Video/Rescale.cpp"

    "${CMAKE_CURRENT_SOURCE_DIR}/score_plugin_media.cpp"
)

add_library(${PROJECT_NAME}
  ${SRCS} ${HDRS}
)

set_source_files_properties(
    "${CMAKE_CURRENT_SOURCE_DIR}/Media/DRWav.cpp"
    PROPERTIES
        SKIP_PRECOMPILE_HEADERS ON
        SKIP_UNITY_BUILD_INCLUSION ON
)

score_generate_command_list_file(${PROJECT_NAME} "${HDRS}")
target_link_libraries(${PROJECT_NAME} PUBLIC
                     ${QT_PREFIX}::Core ${QT_PREFIX}::Widgets
                     score_lib_base score_plugin_engine score_plugin_library score_plugin_audio score_plugin_dataflow
)
# PluginScanner: without WebSockets the scan machinery degrades to
# "scanning unavailable" (see SCORE_PLUGIN_MEDIA_NO_WEBSOCKETS).
if(TARGET ${QT_PREFIX}::WebSockets)
  target_link_libraries(${PROJECT_NAME} PRIVATE ${QT_PREFIX}::WebSockets)
endif()

### FFMPEG ###
if(EMSCRIPTEN)
  target_include_directories(${PROJECT_NAME} PUBLIC ${OSSIA_SDK}/ffmpeg/include)
  target_link_libraries(${PROJECT_NAME} PUBLIC
    -Wl,--start-group
    ${OSSIA_SDK}/ffmpeg/lib/libavcodec.a
    ${OSSIA_SDK}/ffmpeg/lib/libavdevice.a
    ${OSSIA_SDK}/ffmpeg/lib/libavfilter.a
    ${OSSIA_SDK}/ffmpeg/lib/libavformat.a
    ${OSSIA_SDK}/ffmpeg/lib/libavutil.a
    ${OSSIA_SDK}/ffmpeg/lib/libswscale.a
    ${OSSIA_SDK}/ffmpeg/lib/libswresample.a
    -Wl,--end-group
  )
elseif(TARGET avcodec)
  target_link_libraries(${PROJECT_NAME}
    PUBLIC
      avcodec avformat avdevice swresample swscale avutil
  ) 
  if(TARGET postproc)
    target_link_libraries(${PROJECT_NAME}
      PUBLIC postproc
    )
  endif()

  if(APPLE)
      target_sources(${PROJECT_NAME} PRIVATE
          "${CMAKE_CURRENT_SOURCE_DIR}/Video/CameraPermission.mm"
      )

      find_library(QuartzCore_FK QuartzCore)
      find_library(AppKit_FK AppKit)
      find_library(OpenGL_FK OpenGL)
      find_library(Foundation_FK Foundation)
      find_library(AVFoundation_FK AVFoundation)
      find_library(CoreVideo_FK CoreVideo)
      find_library(CoreMedia_FK CoreMedia)
      find_library(VideoDecodeAcceleration_FK VideoDecodeAcceleration)
      find_library(CoreFoundation_FK CoreFoundation)
      find_library(AudioToolbox_FK AudioToolbox)
      find_library(VideoToolbox_FK VideoToolbox)

      target_link_libraries(${PROJECT_NAME} PRIVATE
          ${QuartzCore_FK}
          ${AppKit_FK}
          ${OpenGL_FK}
          ${Foundation_FK}
          ${AVFoundation_FK}
          ${CoreVideo_FK}
          ${CoreMedia_FK}
          ${VideoDecodeAcceleration_FK}
          ${CoreFoundation_FK}
          ${AudioToolbox_FK}
          ${VideoToolbox_FK}
      )

  endif()

  if(WIN32)
    target_link_libraries(${PROJECT_NAME} PRIVATE evr mf mfplat strmiids quartz vfw32)
    if(MSVC)
      target_link_libraries(${PROJECT_NAME} PRIVATE mfplay mfreadwrite mfuuid)
    endif()
  endif()

  # If we build against homebrew's ffmpeg we do not need those.
  # Everything the SDK's static libav* need themselves -- the codec and protocol
  # archives, zlib/bzip2/lzma, the Windows import libraries -- hangs off the
  # imported avutil target in cmake/modules/FindFFmpeg.cmake, which is the only
  # place a static link orders them *after* libavcodec.a and libavformat.a.
  if(OSSIA_SDK)
    if(UNIX AND NOT APPLE AND NOT WIN32)
      # libavdevice enumerates v4l2 devices through libudev. Shared, so its
      # position on the line does not matter.
      find_library(UDEV_LIBRARY udev REQUIRED)
      if(UDEV_LIBRARY)
          target_link_libraries(${PROJECT_NAME} PRIVATE
            ${UDEV_LIBRARY}
          )
      endif()
    endif()
  endif()
  target_link_libraries(${PROJECT_NAME} PRIVATE ${CMAKE_DL_LIBS})
endif()


# Rubberband and sample rate conversion
if(TARGET rubberband)
target_link_libraries(${PROJECT_NAME}
  PRIVATE
    rubberband
  )
endif()

# For ossia releases, libavcodec is built against snappy, v4l2
# and thus expects the library to be there
if(OSSIA_SDK)
  if(TARGET Snappy::snappy)
    target_link_libraries(${PROJECT_NAME} PUBLIC Snappy::snappy)
  elseif(TARGET snappy)
    target_link_libraries(${PROJECT_NAME} PUBLIC snappy)
  endif()

  if(LINUX)
    # v4lconvert alongside v4l2: on aarch64 the SDK's ffmpeg is built
    # --enable-libv4l2 and, because it resolves libv4l2.pc with --static,
    # libavdevice's EXTRALIBS carry the whole private chain
    # "-lv4l2 -lpthread -lv4lconvert -lrt -lm -ljpeg". v4l2 and v4lconvert are
    # the distro's (they are what libv4l is); jpeg comes from the SDK, above.
    # find_library rather than a bare name so an x86_64 machine without
    # libv4lconvert.so keeps building -- that leg is --disable-libv4l2 anyway.
    find_library(SCORE_V4LCONVERT_LIBRARY v4lconvert)
    mark_as_advanced(SCORE_V4LCONVERT_LIBRARY)
    if(SCORE_V4LCONVERT_LIBRARY)
      target_link_libraries(${PROJECT_NAME} PUBLIC v4l2 "${SCORE_V4LCONVERT_LIBRARY}")
    else()
      target_link_libraries(${PROJECT_NAME} PUBLIC v4l2)
    endif()
  endif()
endif()

if(TARGET SampleRate::samplerate)
  target_link_libraries(${PROJECT_NAME}
    PRIVATE
      SampleRate::samplerate
    )
elseif(TARGET samplerate)
  target_link_libraries(${PROJECT_NAME}
    PRIVATE
      samplerate
    )
endif()

if(TARGET SndFile::sndfile)
  target_link_libraries(${PROJECT_NAME} PRIVATE SndFile::sndfile)
elseif(TARGET sndfile)
  target_link_libraries(${PROJECT_NAME} PRIVATE sndfile)
endif()

setup_score_plugin(${PROJECT_NAME})
