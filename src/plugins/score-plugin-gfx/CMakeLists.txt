project(score_plugin_gfx LANGUAGES C CXX)

if(SCORE_FAST_DEV_BUILD)
  return()
endif()

find_package(${QT_VERSION} OPTIONAL_COMPONENTS ShaderTools Svg)
if(NOT TARGET "${QT_PREFIX}::ShaderTools")
  message("Video plug-in requires Qt Shader Tools (5.14+)")
  return()
endif()

# General initialization
score_common_setup()

find_package(${QT_VERSION} REQUIRED Gui)
if(UNIX AND NOT APPLE AND NOT EMSCRIPTEN)
  find_package(${QT_VERSION} OPTIONAL_COMPONENTS DBus)
endif()

add_subdirectory(3rdparty/nv-dvp-bridge)

if(NOT TARGET avformat AND NOT EMSCRIPTEN)
  find_package(FFmpeg COMPONENTS AVCODEC AVFORMAT AVUTIL AVDEVICE)
endif()

if(WIN32 AND "${CMAKE_SYSTEM_PROCESSOR}" MATCHES "(x86_64|AMD64)")
  set(SCORE_HAS_SPOUT 1)
endif()

if(SCORE_HAS_SPOUT)
  set(SPOUT_SRCS
    Gfx/Spout/SpoutInput.hpp
    Gfx/Spout/SpoutInput.cpp
    Gfx/Spout/SpoutOutput.hpp
    Gfx/Spout/SpoutOutput.cpp
    "${3RDPARTY_FOLDER}/D3D12MemoryAllocator/D3D12MemAlloc.h"
  )

  # Qt already embeds the D3D12 memory allocator
  get_target_property(QtType Qt6::Gui TYPE)
  if(NOT ("${QtType}" STREQUAL "STATIC_LIBRARY"))
    set(SPOUT_SRCS ${SPOUT_SRCS}
        "${3RDPARTY_FOLDER}/D3D12MemoryAllocator/D3D12MemAlloc.cpp"
    )
  endif()
endif()

if(APPLE)
enable_language(OBJC)
enable_language(OBJCXX)
score_register_license(Syphon URL "http://syphon.v002.info/" FILES "${3RDPARTY_FOLDER}/Syphon-Framework/License.txt")
set(SYPHON_SRCS
    Gfx/Syphon/SyphonInput.hpp
    Gfx/Syphon/SyphonInput.mm
    Gfx/Syphon/SyphonOutput.hpp
    Gfx/Syphon/SyphonOutput.mm
)
set(VTB_SRCS
    Gfx/Graph/decoders/HWVideoToolbox_metal.hpp
    Gfx/Graph/decoders/HWVideoToolbox_metal.mm
    Gfx/Graph/interop/TextureShareMetal.mm
)
set_source_files_properties(
    Gfx/Graph/decoders/HWVideoToolbox_metal.mm
    Gfx/Graph/interop/TextureShareMetal.mm
    PROPERTIES
      SKIP_UNITY_BUILD_INCLUSION ON
)
endif()

find_package(freenect2)
if(NOT freenect2_LIBRARIES)
  set(freenect2_FOUND FALSE)
endif()
if(freenect2_FOUND)
  set(KINECT2_SRCS Gfx/Kinect2Device.hpp Gfx/Kinect2Device.cpp)
endif()

if(NOT EMSCRIPTEN)
  set(GPHOTO2_SRCS Gfx/GPhoto2/GPhoto2Device.hpp Gfx/GPhoto2/GPhoto2Device.cpp)
endif()

if(NOT EMSCRIPTEN)
  set(GSTREAMER_SRCS
    Gfx/GStreamer/GStreamerBundle.hpp
    Gfx/GStreamer/GStreamerBundle.cpp
    Gfx/GStreamer/GStreamerLoader.hpp
    Gfx/GStreamer/GStreamerDevice.hpp
    Gfx/GStreamer/GStreamerDevice.cpp
    Gfx/GStreamer/GStreamerOutputDevice.cpp
  )
endif()
set(LIBAV_SRCS
  Gfx/Libav/LibavDevice.hpp
  Gfx/Libav/LibavEncoder.hpp
  Gfx/Libav/LibavEncoderNode.hpp
  Gfx/Libav/LibavSettingsWidget.hpp
  Gfx/Libav/LibavOutputSettings.hpp
  Gfx/Libav/LibavOutputStream.hpp

  Gfx/Libav/LibavDevice.cpp
  Gfx/Libav/LibavEncoder.cpp
  Gfx/Libav/LibavEncoderNode.cpp
  Gfx/Libav/LibavPresets.cpp
  Gfx/Libav/LibavSettingsWidget.cpp
)

if(NOT EMSCRIPTEN)
  set(WINDOW_CAPTURE_SRCS
    Gfx/WindowCapture/WindowCaptureBackend.hpp
    Gfx/WindowCapture/WindowCaptureNode.hpp
    Gfx/WindowCapture/WindowCaptureNode.cpp
    Gfx/WindowCapture/WindowCaptureDevice.hpp
    Gfx/WindowCapture/WindowCaptureDevice.cpp
  )
  if(WIN32)
    include(CheckIncludeFileCXX)
    check_include_file_cxx("winrt/Windows.Graphics.Capture.h" SCORE_GFX_HAS_WINRT_CAPTURE)
    if(SCORE_GFX_HAS_WINRT_CAPTURE)
      list(APPEND WINDOW_CAPTURE_SRCS Gfx/WindowCapture/WindowCapture_win.cpp)
    else()
      list(APPEND WINDOW_CAPTURE_SRCS Gfx/WindowCapture/WindowCapture_null.cpp)
    endif()
  elseif(APPLE)
    list(APPEND WINDOW_CAPTURE_SRCS Gfx/WindowCapture/WindowCapture_mac.mm)
    set_source_files_properties(
      Gfx/WindowCapture/WindowCapture_mac.mm
      PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON
    )
  else()
    list(APPEND WINDOW_CAPTURE_SRCS
      Gfx/WindowCapture/WindowCapture_linux.hpp
      Gfx/WindowCapture/WindowCapture_pipewire.cpp
    )
    set_source_files_properties(
      Gfx/WindowCapture/WindowCapture_pipewire.cpp
      PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON
    )

    if(X11_FOUND AND X11_XShm_FOUND AND X11_Xcomposite_FOUND AND X11_Xrandr_FOUND)
      list(APPEND WINDOW_CAPTURE_SRCS
        Gfx/WindowCapture/WindowCapture_x11.cpp
      )
      set_source_files_properties(
        Gfx/WindowCapture/WindowCapture_x11.cpp
        PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON
      )
      set(SCORE_GFX_HAS_X11_CAPTURE 1)
    endif()
  endif()
endif()

# Source files
set(HDRS
    Gfx/CommandFactory.hpp

    Gfx/Filter/Executor.hpp
    Gfx/Filter/Metadata.hpp
    Gfx/Filter/Process.hpp
    Gfx/Filter/Layer.hpp
    Gfx/Filter/Library.hpp
    Gfx/Filter/PreviewWidget.hpp

    Gfx/Widgets/CameraPreviewWidget.hpp
    Gfx/Widgets/RhiPreviewWidget.hpp
    Gfx/Widgets/TexturePreview.hpp
    Gfx/Widgets/OutletPreviewLayer.hpp

    Gfx/GeometryFilter/Executor.hpp
    Gfx/GeometryFilter/Metadata.hpp
    Gfx/GeometryFilter/Process.hpp
    Gfx/GeometryFilter/Layer.hpp
    Gfx/GeometryFilter/Library.hpp

    Gfx/Video/Executor.hpp
    Gfx/Video/Inspector.hpp
    Gfx/Video/Metadata.hpp
    Gfx/Video/Presenter.hpp
    Gfx/Video/Process.hpp
    Gfx/Video/View.hpp
    Gfx/Video/Layer.hpp

    Gfx/VSA/Executor.hpp
    Gfx/VSA/Library.hpp
    Gfx/VSA/Metadata.hpp
    Gfx/VSA/Process.hpp

    Gfx/CSF/Executor.hpp
    Gfx/CSF/Library.hpp
    Gfx/CSF/Metadata.hpp
    Gfx/CSF/Process.hpp
    Gfx/CSF/Layer.hpp

    Gfx/Images/Executor.hpp
    Gfx/Images/Metadata.hpp
    Gfx/Images/Process.hpp
    Gfx/Images/ImageListChooser.hpp

    Gfx/Sink/Executor.hpp
    Gfx/Sink/Metadata.hpp
    Gfx/Sink/Process.hpp
    Gfx/Text/Executor.hpp
    Gfx/Text/Metadata.hpp
    Gfx/Text/Process.hpp
    Gfx/Text/Layer.hpp
    
    Gfx/Graph/BackgroundNode.hpp
    Gfx/Graph/SinkNode.hpp
    Gfx/Graph/CommonUBOs.hpp
    Gfx/Graph/CustomMesh.hpp
    Gfx/Graph/GeometryFilterNode.hpp
    Gfx/Graph/GeometryFilterNodeRenderer.hpp
    Gfx/Graph/RhiComputeBarrier.hpp
    Gfx/Graph/RhiTextureReadback.hpp
    Gfx/Graph/RhiClearBuffer.hpp
    Gfx/Graph/BufferWriteSerial.hpp
    Gfx/Graph/GPUBufferScatter.hpp
    Gfx/Graph/IndirectCountClamp.hpp
    Gfx/Graph/GPUIndexWiden.hpp
    Gfx/Graph/GPUStridedCopy.hpp
    Gfx/Graph/CsfExpressionCache.hpp
    Gfx/Graph/RenderedCSFNode.hpp
    Gfx/Graph/Graph.hpp
    Gfx/Graph/ISFNode.hpp
    Gfx/Graph/ImageNode.hpp
    Gfx/Graph/Mesh.hpp
    Gfx/Graph/MultiWindowNode.hpp
    Gfx/Graph/Node.hpp
    Gfx/Graph/NodeRenderer.hpp
    Gfx/Graph/OutputNode.hpp
    Gfx/Graph/GpuSelection.hpp
    Gfx/Graph/PointerState.hpp
    Gfx/Graph/TouchHistoryNode.hpp
    Gfx/Graph/RenderClock.hpp
    Gfx/Graph/DMACaptureInputNode.hpp
    Gfx/Graph/DirectVideoOutputBackend.hpp
    Gfx/Graph/DirectVideoOutputNode.hpp
    Gfx/Graph/PreviewHubNode.hpp
    Gfx/Graph/PreviewNode.hpp
    Gfx/Graph/PreviewTap.hpp
    Gfx/Graph/TextureKind.hpp
    Gfx/Graph/SceneGPUState.hpp
    Gfx/Graph/GpuResourceRegistry.hpp
    Gfx/Graph/VertexFallbackDefaults.hpp
    Gfx/Graph/VertexFallbackPlan.hpp
    Gfx/Graph/VertexFallbackPool.hpp
    Gfx/Graph/GpuTiming.hpp
    Gfx/Graph/ScenePreprocessorNode.hpp
    Gfx/Graph/SceneEmitters.hpp
    Gfx/Graph/SceneShadowLight.hpp
    Gfx/Graph/SceneTlasRequest.hpp
    Gfx/Graph/CameraMath.hpp
    Gfx/Graph/SceneFilterNode.hpp
    Gfx/Graph/FlattenedSceneFilterNode.hpp
    Gfx/Graph/MergeGeometriesNode.hpp
    Gfx/Graph/Quirks.hpp
    Gfx/Graph/ReadbackStats.hpp
    Gfx/Graph/RenderList.hpp
    Gfx/Graph/RenderState.hpp
    Gfx/Graph/RenderedISFNode.hpp
    Gfx/Graph/RenderedISFSamplerUtils.hpp
    Gfx/Graph/RenderedISFUtils.hpp
    Gfx/Graph/RawPipelineAuxBuffers.hpp
    Gfx/Graph/RawPipelineBindings.hpp
    Gfx/Graph/RawPipelineCameraInlet.hpp
    Gfx/Graph/RawPipelineExecution.hpp
    Gfx/Graph/RawPipelineExpressions.hpp
    Gfx/Graph/RawPipelineInputTextures.hpp
    Gfx/Graph/RawPipelineOutputBlit.hpp
    Gfx/Graph/InputTextureIdentity.hpp
    Gfx/Graph/RawPipelineUniforms.hpp
    Gfx/Graph/RenderedRawRasterPipelineNode.hpp
    Gfx/Graph/RenderedRawRaytracePipelineNode.hpp
    Gfx/Graph/RenderedVSANode.hpp
    Gfx/Graph/Scale.hpp
    Gfx/Graph/ScreenNode.hpp
    Gfx/Graph/ShaderCache.hpp
    Gfx/Graph/SimpleRenderedISFNode.hpp
    Gfx/Graph/TexgenNode.hpp
    Gfx/Graph/TextNode.hpp
    Gfx/Graph/DdsDecoder.hpp
    Gfx/Graph/TextureDecodeQueue.hpp
    Gfx/Graph/TextureLoader.hpp
    Gfx/Graph/Uniforms.hpp
    Gfx/Graph/Utils.hpp
    Gfx/Graph/VideoNode.hpp
    Gfx/Graph/VideoNodeRenderer.hpp
    Gfx/Graph/HWAccelSetup.hpp
    Gfx/Graph/DirectVideoNodeRenderer.hpp
    Gfx/Graph/Window.hpp
    Gfx/Graph/IdleInhibitor.hpp
    
    Gfx/Graph/decoders/DXV.hpp
    Gfx/Graph/interop/DMABufImport.hpp
    Gfx/Graph/interop/DmaBufImportCapture.hpp
    Gfx/Graph/interop/DrmFourcc.hpp
    Gfx/Graph/interop/DrmPrimeWrap.hpp
    Gfx/Graph/interop/EglDmaBufImport.hpp
    Gfx/Graph/interop/EglDmaBufExport.hpp
    Gfx/Graph/encoders/ColorSpaceOut.hpp
    Gfx/Graph/encoders/GPUVideoEncoder.hpp
    Gfx/Graph/encoders/UYVY.hpp
    Gfx/Graph/encoders/NV12.hpp
    Gfx/Graph/encoders/I420.hpp
    Gfx/Graph/encoders/BGRA.hpp
    Gfx/Graph/encoders/V210.hpp
    Gfx/Graph/encoders/YUV422P10.hpp
    Gfx/Graph/encoders/P010.hpp
    Gfx/Graph/encoders/V210Compute.hpp
    Gfx/Graph/encoders/UYVYCompute.hpp
    Gfx/Graph/encoders/BGRACompute.hpp
    Gfx/Graph/encoders/ComputeEncoder.hpp
    Gfx/Graph/encoders/PackedRGB.hpp
    Gfx/Graph/encoders/YUY2.hpp
    Gfx/Graph/encoders/YUVPlanar.hpp
    Gfx/Graph/encoders/WireEncoderFactory.hpp

    Gfx/Graph/interop/CudaFunctions.hpp
    Gfx/Graph/interop/CudaInterop.h
    Gfx/Graph/interop/CudaInterop.cpp
    Gfx/Graph/interop/VkExternalMemoryHelpers.hpp
    Gfx/Graph/interop/VulkanCudaBounce.hpp
    Gfx/Graph/interop/VulkanCudaBounce.cpp
    Gfx/Graph/interop/VkExternalMemoryHelpers.cpp
    Gfx/Graph/interop/D3D12HostImportUpload.hpp
    Gfx/Graph/interop/VkHostImportUpload.hpp
    Gfx/Graph/interop/D3D12HostImportUpload.cpp
    Gfx/Graph/interop/VkHostImportUpload.cpp
    Gfx/Graph/interop/TextureShare.hpp
    Gfx/Graph/interop/TextureShare.cpp
    Gfx/Graph/interop/AVHWFrameToQRhi.hpp
    Gfx/Graph/interop/ImportedGpuBufferRing.hpp
    Gfx/Graph/interop/ImportedGpuBufferRing.cpp
    Gfx/Graph/interop/InteropFence.hpp
    Gfx/Graph/interop/InteropFence.cpp
    Gfx/Graph/interop/ComputeRingDispatcher.hpp
    Gfx/Graph/interop/VideoOutputStrategy.hpp
    Gfx/Graph/interop/VideoCaptureStrategy.hpp
    Gfx/Graph/interop/CaptureStrategyCommon.hpp
    Gfx/Graph/interop/CpuStagedCapture.hpp
    Gfx/Graph/interop/RdmaRingDepth.hpp
    Gfx/Graph/interop/VulkanRhiContext.hpp
    # Shared, vendor-neutral NVIDIA-DVP shim templates (parameterized by a
    # per-vendor DMA-lock policy). Header-only; consumed by capture-card addons.
    Gfx/Graph/interop/DmaLockPolicy.hpp
    Gfx/Graph/interop/DvpCaptureGl.hpp
    Gfx/Graph/interop/DvpCaptureD3D11.hpp
    Gfx/Graph/interop/DvpOutputGl.hpp
    Gfx/Graph/interop/DvpOutputD3D11.hpp
    Gfx/Graph/interop/GLCaptureUpload.hpp
    Gfx/Graph/interop/RdmaVideoOutput.hpp
    Gfx/Graph/interop/RdmaVideoOutput.cpp
    Gfx/Graph/interop/RdmaPlayoutProbe.hpp
    Gfx/Graph/interop/RdmaPlayoutProbe.cpp
    Gfx/Graph/interop/CpuStagedVideoOutput.hpp
    Gfx/Graph/interop/CpuStagedVideoOutput.cpp
    Gfx/Graph/interop/HostFramePool.hpp
    Gfx/Graph/interop/HostFramePool.cpp
    Gfx/Graph/interop/VendorDmaRegistrar.hpp
    Gfx/Graph/interop/PacedFramePump.hpp
    Gfx/Graph/interop/PacedFramePump.cpp
    Gfx/Graph/interop/VideoOutputStrategySelect.hpp
    Gfx/Graph/interop/VideoPixelFormatAV.hpp
    Gfx/Graph/interop/VideoPixelFormatAV.cpp
    Gfx/Graph/interop/GpuCapabilities.hpp
    Gfx/Graph/interop/GpuCapabilities.cpp
    Gfx/Graph/interop/CudaVmmAllocator.hpp
    Gfx/Graph/interop/CudaVmmAllocator.cpp
    Gfx/Graph/interop/StageProfiler.hpp
    Gfx/Graph/interop/RdmaGpuBuffer.hpp
    Gfx/Graph/interop/RdmaGpuBuffer.cpp
    Gfx/Graph/interop/AmdPinnedBuffers.hpp
    Gfx/Graph/interop/AmdPinnedBuffers.cpp
    Gfx/Graph/interop/HostPinnedRing.hpp
    Gfx/Graph/interop/HostPinnedRing.cpp
    Gfx/Graph/interop/VkCudaSemaphore.hpp
    Gfx/Graph/interop/VkCudaSemaphore.cpp
    Gfx/Graph/interop/V4L2PixelFormat.hpp
    Gfx/Graph/interop/DirectShowPixelFormat.hpp
    Gfx/Graph/interop/DrmPixelFormat.hpp
    Gfx/Graph/interop/VideoPixelFormatQRhi.hpp
    Gfx/Graph/interop/GStreamerPixelFormat.hpp
    Gfx/Graph/interop/V4L2PixelFormat.cpp
    Gfx/Graph/interop/DirectShowPixelFormat.cpp
    Gfx/Graph/interop/DrmPixelFormat.cpp
    Gfx/Graph/interop/VideoPixelFormatQRhi.cpp
    Gfx/Graph/interop/GStreamerPixelFormat.cpp

    Gfx/Graph/decoders/GPUVideoDecoder.hpp
    Gfx/Graph/decoders/GPUVideoDecoderFactory.hpp
    Gfx/Graph/decoders/HAP.hpp
    Gfx/Graph/decoders/WireDecoderFactory.hpp
    Gfx/Graph/decoders/HWTransfer.hpp
    Gfx/Graph/decoders/HWVAAPI.hpp
    Gfx/Graph/decoders/HWCUDA.hpp
    Gfx/Graph/decoders/HWD3D11.hpp
    Gfx/Graph/decoders/HWD3D12.hpp
    Gfx/Graph/decoders/HWVideoToolbox.hpp
    Gfx/Graph/decoders/HWVideoToolbox_metal.hpp
    Gfx/Graph/decoders/HWVulkan.hpp
    Gfx/Graph/decoders/HWVulkanShared.hpp
    Gfx/Graph/VulkanVideoDevice.hpp
    Gfx/Graph/rt/RayTracingCaps.hpp
    Gfx/Graph/rt/RetireQueue.hpp
    Gfx/Graph/rt/RtAccelerationStructure.hpp
    Gfx/Graph/rt/RtAsPool.hpp
    Gfx/Graph/rt/RtBlockLayout.hpp
    Gfx/Graph/rt/RtBuffer.hpp
    Gfx/Graph/rt/RtDescriptors.hpp
    Gfx/Graph/rt/RtError.hpp
    Gfx/Graph/rt/RtFunctions.hpp
    Gfx/Graph/rt/RtGpuTimer.hpp
    Gfx/Graph/rt/RtInstanceFill.hpp
    Gfx/Graph/rt/RtSkinDeform.hpp
    Gfx/Graph/rt/RtPipeline.hpp
    Gfx/Graph/rt/RtCompute.hpp
    Gfx/Graph/rt/RtPipelineCache.hpp
    Gfx/Graph/rt/RtQRhi.hpp
    Gfx/Graph/rt/RtRenderList.hpp
    Gfx/Graph/rt/RtGpuProfile.hpp
    Gfx/Graph/rt/RtRetire.hpp
    Gfx/Graph/rt/RtSceneAccel.hpp
    Gfx/Graph/rt/RtShaderCompiler.hpp
    Gfx/Graph/rt/VulkanRayTracingDevice.hpp
    Gfx/Graph/decoders/NV12.hpp
    Gfx/Graph/decoders/NV12ExternalOES.hpp
    Gfx/Graph/decoders/NV16.hpp
    Gfx/Graph/decoders/NV24.hpp
    Gfx/Graph/decoders/P010.hpp
    Gfx/Graph/decoders/P016.hpp
    Gfx/Graph/decoders/P210.hpp
    Gfx/Graph/decoders/PA16.hpp
    Gfx/Graph/decoders/UYVA.hpp
    Gfx/Graph/decoders/P410.hpp
    Gfx/Graph/decoders/RGBA.hpp
    Gfx/Graph/decoders/V210.hpp
    Gfx/Graph/decoders/VUYA.hpp
    Gfx/Graph/decoders/Y210.hpp
    Gfx/Graph/decoders/YUV420.hpp
    Gfx/Graph/decoders/YUV420P10.hpp
    Gfx/Graph/decoders/YUV420P12.hpp
    Gfx/Graph/decoders/YUV422.hpp
    Gfx/Graph/decoders/YUV422P10.hpp
    Gfx/Graph/decoders/YUV422P12.hpp
    Gfx/Graph/decoders/YUV440.hpp
    Gfx/Graph/decoders/YUV444.hpp
    Gfx/Graph/decoders/YUV444P10.hpp
    Gfx/Graph/decoders/YUV444P12.hpp
    Gfx/Graph/decoders/YUVA420.hpp
    Gfx/Graph/decoders/YUVA444.hpp
    Gfx/Graph/decoders/YUYV422.hpp
    Gfx/Graph/decoders/XYZ12.hpp
    Gfx/Graph/decoders/PAL8.hpp
    Gfx/Graph/decoders/PlanarYUV.hpp

    Gfx/Settings/Model.hpp
    Gfx/Settings/Presenter.hpp
    Gfx/Settings/View.hpp
    Gfx/Settings/Factory.hpp
    
    Gfx/AssetTable.hpp
    Gfx/FormatRegistry.hpp
    Gfx/Window/BackgroundDevice.hpp
    Gfx/Window/CollapsibleSection.hpp
    Gfx/Window/DesktopLayout.hpp
    Gfx/Window/MultiWindowDevice.hpp
    Gfx/Window/OffscreenDevice.hpp
    Gfx/Window/PointerAddresses.hpp
    Gfx/Window/OutputMapping.hpp
    Gfx/Window/OutputPreview.hpp
    Gfx/Window/TestCard.hpp
    Gfx/Window/WindowDevice.hpp
    Gfx/Window/WindowSettingsWidget.hpp

    Gfx/GfxApplicationPlugin.hpp
    Gfx/GfxContext.hpp
    Gfx/GfxExecNode.hpp
    Gfx/GfxExecContext.hpp
    Gfx/GfxParameter.hpp
    Gfx/GfxDevice.hpp
    Gfx/GfxInputDevice.hpp
    Gfx/InvertYRenderer.hpp
    Gfx/ISFProcess.hpp
    Gfx/LongInputControl.hpp
    Gfx/ISFExecutor.hpp
    Gfx/ISFExecutorNode.hpp
    Gfx/TexturePort.hpp
    Gfx/TexturePortBackgroundRenderer.hpp
    Gfx/ShaderProgram.hpp
    Gfx/ShaderSamplerSource.hpp
    Gfx/SharedInputSettings.hpp
    Gfx/SharedOutputSettings.hpp

    Gfx/CameraSettings.hpp
    Gfx/CameraDevice.hpp
    Gfx/CameraDeviceEnumerator.hpp
    Gfx/WindowDevice.hpp
    # Gfx/graph/hap/source/hap.h

    score_plugin_gfx.hpp
)

set(SRCS    
    Gfx/Window/OutputMapping.cpp # Must go before the others in unity build
  
    ${SPOUT_SRCS}
    ${SYPHON_SRCS}
    ${VTB_SRCS}
    ${KINECT2_SRCS}
    ${GPHOTO2_SRCS}
    ${GSTREAMER_SRCS}
    ${LIBAV_SRCS}
    ${WINDOW_CAPTURE_SRCS}

    Gfx/Filter/Executor.cpp
    Gfx/Filter/Library.cpp
    Gfx/Filter/Process.cpp
    Gfx/Filter/PreviewWidget.cpp

    Gfx/Widgets/CameraPreviewWidget.cpp
    Gfx/Widgets/RhiPreviewWidget.cpp
    Gfx/Widgets/TexturePreview.cpp
    Gfx/Widgets/OutletPreviewLayer.cpp

    Gfx/GeometryFilter/Executor.cpp
    Gfx/GeometryFilter/Process.cpp
    Gfx/GeometryFilter/Library.cpp

    Gfx/Video/Executor.cpp
    Gfx/Video/Inspector.cpp
    Gfx/Video/Presenter.cpp
    Gfx/Video/Process.cpp
    Gfx/Video/Schematic.cpp
    Gfx/Video/View.cpp

    Gfx/VSA/Executor.cpp
    Gfx/VSA/Library.cpp
    Gfx/VSA/Process.cpp

    Gfx/CSF/Executor.cpp
    Gfx/CSF/Library.cpp
    Gfx/CSF/Process.cpp
    Gfx/CSF/Layer.cpp

    Gfx/Images/Executor.cpp
    Gfx/Images/Process.cpp
    Gfx/Images/ImageListChooser.cpp

    Gfx/Sink/Executor.cpp
    Gfx/Sink/Process.cpp
    Gfx/Text/Executor.cpp
    Gfx/Text/Process.cpp

    Gfx/Graph/decoders/DXV.cpp
    Gfx/Graph/decoders/GPUVideoDecoder.cpp
    Gfx/Graph/decoders/NV12ExternalOES.cpp
    Gfx/Graph/decoders/BayerExternalOES.cpp
    Gfx/Graph/decoders/GPUVideoDecoderFactory.cpp
    Gfx/Graph/decoders/HAP.cpp
    Gfx/Graph/BackgroundNode.cpp
    Gfx/Graph/SinkNode.cpp
    Gfx/Graph/CustomMesh.cpp
    Gfx/Graph/GeometryFilterNode.cpp
    Gfx/Graph/GeometryFilterNodeRenderer.cpp
    Gfx/Graph/RhiComputeBarrier.cpp
    Gfx/Graph/RhiTextureReadback.cpp
    Gfx/Graph/RhiClearBuffer.cpp
    Gfx/Graph/GPUBufferScatter.cpp
    Gfx/Graph/IndirectCountClamp.cpp
    Gfx/Graph/GPUIndexWiden.cpp
    Gfx/Graph/GPUStridedCopy.cpp
    Gfx/Graph/RenderedCSFNode.cpp
    Gfx/Graph/Graph.cpp
    Gfx/Graph/ISFNode.cpp
    Gfx/Graph/ImageNode.cpp
    Gfx/Graph/Mesh.cpp
    Gfx/Graph/MultiWindowNode.cpp
    Gfx/Graph/Node.cpp
    Gfx/Graph/NodeRenderer.cpp
    Gfx/Graph/OutputNode.cpp
    Gfx/Graph/GpuSelection.cpp
    Gfx/Graph/RenderClock.cpp
    Gfx/Graph/DMACaptureInputNode.cpp
    Gfx/Graph/DirectVideoOutputBackend.cpp
    Gfx/Graph/DirectVideoOutputNode.cpp
    Gfx/Graph/PreviewHubNode.cpp
    Gfx/Graph/PreviewNode.cpp
    Gfx/Graph/SceneGPUState.cpp
    Gfx/Graph/GpuResourceRegistry.cpp
    Gfx/Graph/VertexFallbackDefaults.cpp
    Gfx/Graph/VertexFallbackPool.cpp
    Gfx/Graph/GpuTiming.cpp
    Gfx/Graph/ScenePreprocessorNode.cpp
    Gfx/Graph/SceneEmitters.cpp
    Gfx/Graph/SceneTlasRequest.cpp
    Gfx/Graph/CameraMath.cpp
    Gfx/Graph/SceneFilterNode.cpp
    Gfx/Graph/FlattenedSceneFilterNode.cpp
    Gfx/Graph/MergeGeometriesNode.cpp
    Gfx/Graph/Quirks.cpp
    Gfx/Graph/ReadbackStats.cpp
    Gfx/Graph/RenderList.cpp
    Gfx/Graph/TextureKind.cpp
    Gfx/Graph/RenderedISFNode.cpp
    Gfx/Graph/RawPipelineAuxBuffers.cpp
    Gfx/Graph/RawPipelineBindings.cpp
    Gfx/Graph/RawPipelineCameraInlet.cpp
    Gfx/Graph/RawPipelineExpressions.cpp
    Gfx/Graph/RawPipelineInputTextures.cpp
    Gfx/Graph/RawPipelineOutputBlit.cpp
    Gfx/Graph/RenderedRawRasterPipelineNode.cpp
    Gfx/Graph/RenderedRawRaytracePipelineNode.cpp
    Gfx/Graph/rt/RtAccelerationStructure.cpp
    Gfx/Graph/rt/RtAsPool.cpp
    Gfx/Graph/rt/RtBlockLayout.cpp
    Gfx/Graph/rt/RtDescriptors.cpp
    Gfx/Graph/rt/RtInstanceFill.cpp
    Gfx/Graph/rt/RtSkinDeform.cpp
    Gfx/Graph/rt/RtPipeline.cpp
    Gfx/Graph/rt/RtCompute.cpp
    Gfx/Graph/rt/RtPipelineCache.cpp
    Gfx/Graph/rt/RtQRhi.cpp
    Gfx/Graph/rt/RtSceneAccel.cpp
    Gfx/Graph/rt/RtShaderCompiler.cpp
    Gfx/Graph/RenderedVSANode.cpp
    Gfx/Graph/GeometryTopology.hpp
    Gfx/Graph/PipelineStateHelpers.hpp
    Gfx/Graph/GeometryTopology.cpp
    Gfx/Graph/PipelineStateHelpers.cpp
    Gfx/Graph/IsfBindingsBuilder.hpp
    Gfx/Graph/IsfBindingsBuilder.cpp
    Gfx/Graph/ScreenNode.cpp
    Gfx/Graph/ShaderCache.cpp
    Gfx/Graph/SimpleRenderedISFNode.cpp
    Gfx/Graph/TextNode.cpp
    Gfx/Graph/DdsDecoder.cpp
    Gfx/Graph/TextureDecodeQueue.cpp
    Gfx/Graph/TextureLoader.cpp
    Gfx/Graph/Utils.cpp
    Gfx/Graph/VideoNode.cpp
    Gfx/Graph/VideoNodeRenderer.cpp
    Gfx/Graph/HWAccelSetup.cpp
    Gfx/Graph/DirectVideoNodeRenderer.cpp
    Gfx/Graph/Window.cpp
    Gfx/Graph/IdleInhibitor.cpp

    Gfx/AssetTable.cpp
    Gfx/FormatRegistry.cpp
    Gfx/GfxApplicationPlugin.cpp
    Gfx/GfxExecNode.cpp
    Gfx/GfxExecutionAction.cpp
    Gfx/GfxContext.cpp
    Gfx/GfxDevice.cpp
    Gfx/ISFExecutor.cpp
    Gfx/TexturePort.cpp
    Gfx/TexturePortBackgroundRenderer.cpp
    Gfx/ShaderProgram.cpp
    Gfx/SharedInputSettings.cpp
    Gfx/SharedOutputSettings.cpp

    Gfx/InvertYRenderer.cpp
    Gfx/CameraDevice.cpp
    Gfx/WindowDevice.cpp
    Gfx/GfxInputDevice.cpp

    Gfx/Settings/Model.cpp
    Gfx/Settings/Presenter.cpp
    Gfx/Settings/View.cpp
    
    Gfx/Window/BackgroundDevice.cpp
    Gfx/Window/DesktopLayout.cpp
    Gfx/Window/MultiWindowDevice.cpp
    Gfx/Window/OutputPreview.cpp
    Gfx/Window/TestCard.cpp
    Gfx/Window/WindowDevice.cpp
    Gfx/Window/WindowSettingsWidget.cpp

    score_plugin_gfx.cpp

    3rdparty/libisf/src/sajson.h
    3rdparty/libisf/src/isf.hpp
    3rdparty/libisf/src/isf_glsl_prelude.hpp
    3rdparty/libisf/src/isf.cpp

    "${3RDPARTY_FOLDER}/glsl-parser/glsl_ast.c"
    "${3RDPARTY_FOLDER}/glsl-parser/glsl.parser.c"
    "${3RDPARTY_FOLDER}/glsl-parser/glsl.lexer.c"

    "${3RDPARTY_FOLDER}/dxv/dxv.c"
)
set_source_files_properties(
    "${3RDPARTY_FOLDER}/glsl-parser/glsl_ast.c"
    "${3RDPARTY_FOLDER}/glsl-parser/glsl.parser.c"
    "${3RDPARTY_FOLDER}/glsl-parser/glsl.lexer.c"
    "${3RDPARTY_FOLDER}/dxv/dxv.c"
    "${3RDPARTY_FOLDER}/OffsetAllocator/offsetAllocator.cpp"
    PROPERTIES
      SKIP_PRECOMPILE_HEADERS ON
      SKIP_UNITY_BUILD_INCLUSION ON
)

# Creation of the library
add_library(${PROJECT_NAME} ${SRCS} ${HDRS}
  "${3RDPARTY_FOLDER}/OffsetAllocator/offsetAllocator.cpp"
  "${3RDPARTY_FOLDER}/OffsetAllocator/offsetAllocator.hpp"
)

# Code generation
score_generate_command_list_file(${PROJECT_NAME} "${HDRS}")

score_register_license(libisf URL "https://github.com/jcelerier/libisf" FILES "${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/libisf/LICENSE")
score_register_license(sajson URL "https://github.com/chadaustin/sajson" NOTICES "${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/libisf/src/sajson.h")
score_register_license(glsl-parser URL "https://github.com/graphitemaster/glsl-parser" FILES "${3RDPARTY_FOLDER}/glsl-parser/LICENSE")
score_register_license(dxv NOTICES "${3RDPARTY_FOLDER}/dxv/dxv.c")
score_register_license(bcdec URL "https://github.com/iOrange/bcdec" FILES "${3RDPARTY_FOLDER}/bcdec/LICENSE")
score_register_license(OffsetAllocator URL "https://github.com/sebbbi/OffsetAllocator" FILES "${3RDPARTY_FOLDER}/OffsetAllocator/LICENSE")
score_register_license("NVIDIA DVP shim" NOTICES "${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/nv-dvp-bridge/dvpapi_shim.h")
set(_r "${CMAKE_CURRENT_SOURCE_DIR}/Gfx/Graph/decoders/licenses")
score_register_license("Tone mapping operators" FILES
  "${_r}/Tonemap-PBR-Neutral-Apache-2.0.txt" "${_r}/Tonemap-ACES-BakingLab-MIT.txt" "${_r}/Tonemap-AgX-MIT.txt")

target_include_directories(${PROJECT_NAME}
  PUBLIC
    3rdparty/libisf/src
    "${3RDPARTY_FOLDER}/OffsetAllocator"
  PRIVATE
    "${3RDPARTY_FOLDER}/bcdec"
    "${3RDPARTY_FOLDER}/dxv"
)

# Link
target_link_libraries(${PROJECT_NAME} PUBLIC
  score_lib_base  score_lib_localtree score_lib_process score_plugin_dataflow score_plugin_engine
   ${QT_PREFIX}::ShaderTools ${QT_PREFIX}::ShaderToolsPrivate  ${QT_PREFIX}::GuiPrivate ${QT_PREFIX}::Quick
   "$<BUILD_INTERFACE:r8brain>"
)

# nv-dvp-bridge: HostPinnedRing's DVP backend uses the bridge C API
# directly; needs the include path and the static lib.
target_link_libraries(${PROJECT_NAME} PRIVATE score_nv_dvp_bridge)
set_source_files_properties(Gfx/Graph/IdleInhibitor.cpp Gfx/Graph/DdsDecoder.cpp
  PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
if(APPLE AND NOT IOS)
  target_link_libraries(${PROJECT_NAME} PRIVATE "-framework IOKit")
endif()
if(TARGET ${QT_PREFIX}::DBus AND UNIX AND NOT APPLE)
  target_link_libraries(${PROJECT_NAME} PRIVATE ${QT_PREFIX}::DBus)
  target_compile_definitions(${PROJECT_NAME} PRIVATE SCORE_GFX_HAS_DBUS)
endif()
if(TARGET ${QT_PREFIX}::Svg)
  target_link_libraries(${PROJECT_NAME} PUBLIC "${QT_PREFIX}::Svg")
endif()

# for HAP
if(TARGET Snappy::snappy)
  target_link_libraries(${PROJECT_NAME} PUBLIC Snappy::snappy)
  score_declare_feature(hap)
elseif(TARGET snappy)
  target_link_libraries(${PROJECT_NAME} PUBLIC snappy)
  score_declare_feature(hap)
endif()

if(EMSCRIPTEN)
  target_link_libraries(${PROJECT_NAME} PUBLIC score_plugin_media)
else()
  target_link_libraries(${PROJECT_NAME}
    PRIVATE
      avcodec avformat swresample avutil avdevice score_plugin_media
  )
endif()

if(TARGET shmdata)
  target_sources(${PROJECT_NAME}
    PRIVATE
      Gfx/Shmdata/ShmdataInputDevice.hpp
      Gfx/Shmdata/ShmdataInputDevice.cpp
      Gfx/Shmdata/ShmdataOutputDevice.hpp
      Gfx/Shmdata/ShmdataOutputDevice.cpp
  )
  target_link_libraries(${PROJECT_NAME}
    PRIVATE
      shmdata
  )
  target_compile_definitions(${PROJECT_NAME}
    PRIVATE
      SCORE_HAS_SHMDATA
  )
  score_declare_feature(shmdata)
endif()

if(TARGET sh4lt)
  target_sources(${PROJECT_NAME}
    PRIVATE
      Gfx/Sh4lt/Sh4ltInputDevice.hpp
      Gfx/Sh4lt/Sh4ltInputDevice.cpp
      Gfx/Sh4lt/Sh4ltOutputDevice.hpp
      Gfx/Sh4lt/Sh4ltOutputDevice.cpp
  )
  target_link_libraries(${PROJECT_NAME}
    PRIVATE
      sh4lt
  )
  target_compile_definitions(${PROJECT_NAME}
    PRIVATE
      SCORE_HAS_SH4LT
  )
  score_declare_feature(sh4lt)
endif()

# Vulkan ray tracing. score does not look for Vulkan itself: the headers come
# through Qt6::Gui (WrapVulkanHeaders -> FindVulkan), so the directory is
# FindVulkan's Vulkan_INCLUDE_DIR. To build against newer headers than the
# system ones, configure with -DVulkan_INCLUDE_DIR=<sdk>/include, or with
# VULKAN_SDK in the environment of the first configure of a build directory.
# Every target that sees Qt6::Gui then compiles against the same headers.
#
# SCORE_HAS_VULKAN_RAYTRACING is defined only when Qt has Vulkan and those
# headers are Vulkan 1.4 ones (1.4.304, the first 1.4 release, or newer) that
# declare the KHR ray tracing extensions the code requires. Qt 6.6 is the first
# whose private headers give the native objects of a QRhi. PUBLIC: the device
# creation code is inline in VulkanVideoDevice.hpp, which tests include too.
set(SCORE_VULKAN_RAYTRACING_MIN_HEADER 304)
set(SCORE_HAS_VULKAN_RAYTRACING 0)
if("${Qt6_VERSION}" VERSION_LESS 6.6)
  message(STATUS "score: Qt ${Qt6_VERSION}: ray tracing disabled, needs Qt 6.6 or newer")
elseif(QT_FEATURE_vulkan AND Vulkan_INCLUDE_DIR
   AND EXISTS "${Vulkan_INCLUDE_DIR}/vulkan/vulkan_core.h")
  file(STRINGS "${Vulkan_INCLUDE_DIR}/vulkan/vulkan_core.h" _score_vk_lines
       REGEX "^#define VK_(HEADER_VERSION|HEADER_VERSION_COMPLETE|KHR_[A-Z0-9_]+_EXTENSION_NAME) ")
  set(_score_vk_header 0)
  set(_score_vk_major 0)
  set(_score_vk_minor 0)
  set(_score_vk_missing "")
  foreach(_l IN LISTS _score_vk_lines)
    if(_l MATCHES "^#define VK_HEADER_VERSION ([0-9]+)")
      set(_score_vk_header "${CMAKE_MATCH_1}")
    elseif(_l MATCHES "^#define VK_HEADER_VERSION_COMPLETE VK_MAKE_API_VERSION\\(0, ([0-9]+), ([0-9]+),")
      set(_score_vk_major "${CMAKE_MATCH_1}")
      set(_score_vk_minor "${CMAKE_MATCH_2}")
    endif()
  endforeach()
  foreach(_e ACCELERATION_STRUCTURE RAY_TRACING_PIPELINE RAY_QUERY
             DEFERRED_HOST_OPERATIONS PIPELINE_LIBRARY
             RAY_TRACING_MAINTENANCE_1 RAY_TRACING_POSITION_FETCH)
    if(NOT "${_score_vk_lines}" MATCHES "#define VK_KHR_${_e}_EXTENSION_NAME ")
      list(APPEND _score_vk_missing "VK_KHR_${_e}")
    endif()
  endforeach()

  set(_score_vk_version "${_score_vk_major}.${_score_vk_minor}.${_score_vk_header}")
  if(_score_vk_version VERSION_GREATER_EQUAL "1.4.${SCORE_VULKAN_RAYTRACING_MIN_HEADER}"
     AND NOT _score_vk_missing)
    set(SCORE_HAS_VULKAN_RAYTRACING 1)
    message(STATUS "score: Vulkan headers ${_score_vk_version} (${Vulkan_INCLUDE_DIR}): ray tracing enabled")
  else()
    message(STATUS "score: Vulkan headers ${_score_vk_version} (${Vulkan_INCLUDE_DIR}): ray tracing disabled, needs 1.4.${SCORE_VULKAN_RAYTRACING_MIN_HEADER} or newer (-DVulkan_INCLUDE_DIR=<sdk>/include) ${_score_vk_missing}")
  endif()
else()
  message(STATUS "score: no Vulkan headers through Qt: ray tracing disabled")
endif()
if(SCORE_HAS_VULKAN_RAYTRACING)
  target_compile_definitions(${PROJECT_NAME} PUBLIC SCORE_HAS_VULKAN_RAYTRACING)
  score_declare_feature(vulkan_raytracing)

  # The ray tracing stages are compiled at run time by a glslang executable
  # (Gfx/Graph/rt/RtShaderCompiler.hpp): nobody has one installed, so the
  # packages built with the ossia SDK carry the SDK's, under a name of ours as
  # it may end up in /usr/bin. Built with the libraries of a distribution, score
  # finds the distribution's on the PATH (a package dependency, see
  # ScoreDeploymentLinux.cmake, the Flatpak manifest and ci/nix.build.nix).
  if(OSSIA_SDK)
    find_program(SCORE_SDK_GLSLANG
      NAMES glslang glslangValidator
      PATHS "${OSSIA_SDK}/sysroot/bin" "${OSSIA_SDK}/llvm/bin" "${OSSIA_SDK}/bin"
      NO_DEFAULT_PATH)
    if(SCORE_SDK_GLSLANG)
      # `glslang` may be a link to a versioned file
      get_filename_component(_score_glslang "${SCORE_SDK_GLSLANG}" REALPATH)
      install(
        PROGRAMS "${_score_glslang}"
        DESTINATION "${SCORE_BIN_INSTALL_DIR}"
        RENAME "ossia-score-glslang${CMAKE_EXECUTABLE_SUFFIX}"
        COMPONENT OssiaScore)
    elseif(SCORE_DEPLOYMENT_BUILD)
      message(WARNING
        "No glslang executable in ${OSSIA_SDK}: it will not be shipped, and ray "
        "tracing shaders will only compile where the user has one.")
    endif()
  endif()
endif()

if(APPLE)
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
    find_library(Metal_FK Metal)
    find_library(IOSurface_FK IOSurface)

    target_compile_options(${PROJECT_NAME}
      PRIVATE
        $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>
        $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc-exceptions>
        $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-weak>
    )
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
        ${Metal_FK}
        ${IOSurface_FK}
        )

    # If we build against homebrew's ffmpeg we do not need those
    if(OSSIA_SDK)
      find_package(BZip2 REQUIRED)
      find_package(ZLIB REQUIRED)
      target_link_libraries(${PROJECT_NAME} PRIVATE
        BZip2::BZip2
        ZLIB::ZLIB
      )
    endif()
endif()

if(SCORE_HAS_SPOUT)
  add_subdirectory("${3RDPARTY_FOLDER}/Spout" "${CMAKE_CURRENT_BINARY_DIR}/Spout")
  target_include_directories(${PROJECT_NAME} PRIVATE "${3RDPARTY_FOLDER}/D3D12MemoryAllocator")
  target_link_libraries(${PROJECT_NAME} PRIVATE Spout d3d11)
  target_compile_definitions(${PROJECT_NAME} PRIVATE HAS_SPOUT)
  score_declare_feature(spout)
  score_register_license(Spout URL "https://spout.zeal.co/" FILES "${3RDPARTY_FOLDER}/Spout/LICENSE")
  score_register_license(D3D12MemoryAllocator URL "https://github.com/GPUOpen-LibrariesAndSDKs/D3D12MemoryAllocator"
    NOTICES "${3RDPARTY_FOLDER}/D3D12MemoryAllocator/D3D12MemAlloc.h")
endif()

if(WIN32)
  # Qt's static qrhid3d12_p.h #includes D3D12MemAlloc.h, but the static Qt install
  # does not ship that 3rdparty header. Provide our vendored copy on the include
  # path for every Windows build (previously this only happened via SCORE_HAS_SPOUT,
  # so arm64 -- where Spout is off -- failed with 'D3D12MemAlloc.h not found').
  # The allocator symbols come from static Qt, so we don't compile the .cpp here.
  target_include_directories(${PROJECT_NAME} PRIVATE "${3RDPARTY_FOLDER}/D3D12MemoryAllocator")

  target_sources(${PROJECT_NAME} PRIVATE Gfx/CameraDevice.win32.cpp)

  set_source_files_properties(
      Gfx/CameraDevice.win32.cpp
      PROPERTIES
        SKIP_UNITY_BUILD_INCLUSION ON
  )
  # strmiids: the DirectShow camera enumeration (IID_IBaseFilter...).
  target_link_libraries(${PROJECT_NAME} PRIVATE dxguid winmm d3d12 d3d11 dxgi dwmapi strmiids)
  if(SCORE_GFX_HAS_WINRT_CAPTURE)
    target_link_libraries(${PROJECT_NAME} PRIVATE windowsapp)
  endif()
elseif(APPLE)
  target_sources(${PROJECT_NAME} PRIVATE
    Gfx/CameraDevice.avf.mm
    Gfx/Graph/RhiBufferCopyMetal.mm
    Gfx/Graph/RhiClearBufferMetal.mm
  )

  set_source_files_properties(
    Gfx/CameraDevice.avf.mm
    Gfx/Graph/RhiBufferCopyMetal.mm
    Gfx/Graph/RhiClearBufferMetal.mm
    PROPERTIES
      SKIP_UNITY_BUILD_INCLUSION 1
  )

  add_subdirectory("${3RDPARTY_FOLDER}/Syphon-Framework" "${CMAKE_CURRENT_BINARY_DIR}/Syphon")
  target_link_libraries(${PROJECT_NAME} PRIVATE Syphon)
  target_compile_definitions(${PROJECT_NAME} PRIVATE HAS_SYPHON)
  score_declare_feature(syphon)
elseif(EMSCRIPTEN)
  target_sources(${PROJECT_NAME} PRIVATE Gfx/CameraDevice.wasm.cpp)
elseif(BSD)
  target_sources(${PROJECT_NAME} PRIVATE Gfx/CameraDevice.libav.cpp)
else()
  target_sources(${PROJECT_NAME} PRIVATE Gfx/CameraDevice.v4l2.cpp)

  if(OSSIA_SDK)
    if("${CMAKE_SYSTEM_PROCESSOR}" MATCHES aarch64)
      find_package(BZip2)
      target_link_libraries(${PROJECT_NAME} PRIVATE v4l2 BZip2::BZip2)
    endif()
  endif()
  score_declare_feature(v4l2)
endif()

if(NOT EMSCRIPTEN)
  target_compile_definitions(${PROJECT_NAME} PRIVATE HAS_WINDOW_CAPTURE)
  score_declare_feature(window_capture)
  if(APPLE)
    target_link_options(${PROJECT_NAME} PUBLIC -weak_framework ScreenCaptureKit)
  endif()
  if(SCORE_GFX_HAS_X11_CAPTURE)
    target_compile_definitions(${PROJECT_NAME} PRIVATE HAS_X11_WINDOW_CAPTURE)
    score_declare_feature(window_capture_x11)
  endif()
endif()

if(NOT EMSCRIPTEN AND NOT APPLE AND NOT WIN32 AND TARGET pipewire::pipewire)
  target_sources(${PROJECT_NAME} PRIVATE
    Gfx/Pipewire/PipewireFormats.hpp
    Gfx/Pipewire/PipewireInputDevice.hpp
    Gfx/Pipewire/PipewireInputDevice.cpp
    Gfx/Pipewire/PipewireOutputDevice.hpp
    Gfx/Pipewire/PipewireOutputDevice.cpp
  )
  set_source_files_properties(
    Gfx/Pipewire/PipewireInputDevice.cpp
    Gfx/Pipewire/PipewireOutputDevice.cpp
    PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON
  )
  # Include-only: pull pipewire's INTERFACE_INCLUDE_DIRECTORIES without
  # linking libpipewire-0.3 (DT_NEEDED would defeat dlopen). The shared
  # layer in libremidi resolves every pw_* symbol at runtime.
  get_target_property(_pw_includes pipewire::pipewire INTERFACE_INCLUDE_DIRECTORIES)
  if(_pw_includes)
    target_include_directories(${PROJECT_NAME} PRIVATE ${_pw_includes})
  endif()
  target_compile_definitions(${PROJECT_NAME} PRIVATE SCORE_HAS_PIPEWIRE_VIDEO_IO)
  score_declare_feature(pipewire_video)
endif()

if(freenect2_FOUND)
  target_compile_definitions(${PROJECT_NAME} PRIVATE HAS_FREENECT2)
  target_include_directories(${PROJECT_NAME} PRIVATE ${freenect2_INCLUDE_DIR})
  target_link_libraries(${PROJECT_NAME} PRIVATE ${freenect2_LIBRARIES})
endif()

if(NOT EMSCRIPTEN)
  target_compile_definitions(${PROJECT_NAME} PRIVATE HAS_GPHOTO2 HAS_GSTREAMER)
  score_declare_feature(gphoto2 gstreamer)
endif()
# Target-specific options
setup_score_plugin(${PROJECT_NAME})

# --- Direct DRM/KMS output (Linux only; libdrm + gbm) -------------------------
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(SCORE_LIBDRM QUIET libdrm)
    pkg_check_modules(SCORE_GBM QUIET gbm)
  endif()
  if(SCORE_LIBDRM_FOUND)
    target_sources(score_plugin_gfx PRIVATE
      "${CMAKE_CURRENT_SOURCE_DIR}/Gfx/Graph/interop/DrmKmsDevice.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/Gfx/Graph/interop/DrmKmsDevice.hpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/Gfx/Graph/KmsOutputNode.cpp"
      "${CMAKE_CURRENT_SOURCE_DIR}/Gfx/Graph/KmsOutputNode.hpp")
    # Headers only: libdrm is dlopen'd at runtime (DrmFunctions.hpp), so a
    # machine without it still builds and simply reports the rung unavailable.
    target_include_directories(score_plugin_gfx PUBLIC ${SCORE_LIBDRM_INCLUDE_DIRS})
    target_compile_definitions(score_plugin_gfx PRIVATE SCORE_HAS_DRM_KMS=1)

    add_executable(DrmOutputTest tests/DrmOutputTest.cpp)
    target_link_libraries(DrmOutputTest PRIVATE score_plugin_gfx)
    target_include_directories(DrmOutputTest PRIVATE ${SCORE_LIBDRM_INCLUDE_DIRS})

    add_executable(KmsOutputTest tests/KmsOutputTest.cpp)
    target_link_libraries(KmsOutputTest PRIVATE
      score_plugin_gfx ${QT_PREFIX}::Gui ${QT_PREFIX}::Widgets)
    target_include_directories(KmsOutputTest PRIVATE ${SCORE_LIBDRM_INCLUDE_DIRS})
    message(STATUS "score-plugin-gfx: direct DRM/KMS output enabled")
  else()
    message(STATUS "score-plugin-gfx: DRM/KMS output disabled (libdrm headers missing)")
  endif()
endif()

if(SCORE_ISF_TESTER)
add_executable(ISFTester tests/ISFTester.cpp)
target_link_libraries(ISFTester PRIVATE score_plugin_gfx)
endif()

# Capture-correction tests. Both are gated: score_add_test does not exist at all
# in a deployment build (an unguarded call is a configure error, not a skipped
# test), and there is no reason for WASM or Flatpak to build a GPU test they
# cannot run.
if(SCORE_TESTING)
  # The real GLSL against the CPU reference. Standalone rather than Catch2
  # because it needs a QGuiApplication and a GPU; skips cleanly without one.
  add_executable(CaptureAdjustShaderTest tests/CaptureAdjustShaderTest.cpp)
  target_link_libraries(CaptureAdjustShaderTest PRIVATE
    score_plugin_gfx ${QT_PREFIX}::Gui)
  enable_minimal_qt_plugins(CaptureAdjustShaderTest 1)

  # Aborts without a display, hence the wrapper; prints "no RHI available,
  # skipping" and exits 0 when that display has no OpenGL. Labelled "gui;gpu"
  # like EncoderTester / ReadbackTester below.
  score_test_display_wrapper(_display_wrapper)
  add_test(NAME CaptureAdjustShaderTest COMMAND ${_display_wrapper} $<TARGET_FILE:CaptureAdjustShaderTest>)
  set_tests_properties(CaptureAdjustShaderTest PROPERTIES
    WORKING_DIRECTORY "${SCORE_ROOT_BINARY_DIR}"
    ENVIRONMENT "SCORE_AUDIO_BACKEND=dummy;ASAN_OPTIONS=detect_leaks=0:halt_on_error=0"
    LABELS "gui;gpu")

  # score_tc, the coordinate seam every decoder samples through. Its identity
  # case is what stands in for a golden render of all 85 sampling sites: a
  # progressive frame must come out of the seam unmoved.
  add_executable(DeinterlaceShaderTest tests/DeinterlaceShaderTest.cpp)
  target_link_libraries(DeinterlaceShaderTest PRIVATE
    score_plugin_gfx score_plugin_media ${QT_PREFIX}::Gui)
  enable_minimal_qt_plugins(DeinterlaceShaderTest 1)

  score_test_display_wrapper(_display_wrapper)
  add_test(NAME DeinterlaceShaderTest COMMAND ${_display_wrapper} $<TARGET_FILE:DeinterlaceShaderTest>)
  set_tests_properties(DeinterlaceShaderTest PROPERTIES
    WORKING_DIRECTORY "${SCORE_ROOT_BINARY_DIR}"
    ENVIRONMENT "SCORE_AUDIO_BACKEND=dummy;ASAN_OPTIONS=detect_leaks=0:halt_on_error=0"
    LABELS "gui;gpu")

  # The maths, the struct layout and the cross-thread slot: no GPU, no camera,
  # no display.
  score_add_test(CaptureAdjustTest
    SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/tests/CaptureAdjustTest.cpp"
    PLUGINS score_plugin_gfx)
endif()

if(SCORE_VIDEO_TESTER)
add_executable(VideoTester tests/VideoTester.cpp)
target_link_libraries(VideoTester PRIVATE score_plugin_gfx)

# Headless-friendly variant used by tests/integration/video-decoder-sweep.sh
add_executable(VideoDecoderTester tests/VideoDecoderTester.cpp)
target_include_directories(VideoDecoderTester PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/tests/fixtures")
target_link_libraries(VideoDecoderTester PRIVATE score_plugin_gfx)
endif()

# App-free unit tests: no display, no GPU, runnable everywhere. Deliberately
# outside the encoder-tester option: turning that off must not take the unit
# tests with it.
if(SCORE_TESTING)
  add_subdirectory(tests)
endif()

# Offscreen self-test for the GPU video encoders (no AJA/libav/gst needed).
# In static-plugin builds score_init_static_plugins() references every
# configured plugin, so the top-level CMakeLists completes the link with
# SCORE_PLUGINS_LIST once all plugins have been declared.
#
# EncoderTester needs a GPU and an RHI, so it can never run in the wasm job,
# and it is a bare add_executable that never goes through
# setup_score_common_features() -- which is where emscripten's --bind is added.
# Linking it under a static-plugin wasm build therefore fails on the _emval_*
# symbols Qt6Core/WebSockets/Gui pull in through embind.
option(SCORE_ENCODER_TESTER "Build the GPU encoder offscreen self-test" ON)
if(SCORE_ENCODER_TESTER AND NOT EMSCRIPTEN)
add_executable(EncoderTester tests/EncoderTester.cpp)
target_include_directories(EncoderTester PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/tests/fixtures")
target_link_libraries(EncoderTester PRIVATE
  score_plugin_gfx score_plugin_media ${QT_PREFIX}::Gui)
enable_minimal_qt_plugins(EncoderTester 1)

# Register the self-test as a ctest when the test suite is enabled. It needs
# a GL-capable display (llvmpipe is fine): label it "gui" like the other
# display-dependent tests so it can be excluded with `ctest -LE gui`.
if(SCORE_TESTING)
  score_test_display_wrapper(_display_wrapper)
  add_test(NAME EncoderTester COMMAND ${_display_wrapper} $<TARGET_FILE:EncoderTester>)
  set_tests_properties(EncoderTester PROPERTIES
    WORKING_DIRECTORY "${SCORE_ROOT_BINARY_DIR}"
    ENVIRONMENT "SCORE_AUDIO_BACKEND=dummy;ASAN_OPTIONS=detect_leaks=0:halt_on_error=0"
    LABELS "gui;gpu")
endif()
endif()

# Offscreen self-test + micro-benchmark for the host-memory texture readback.
option(SCORE_READBACK_TESTER "Build the host-memory readback self-test" ON)
# Static builds work too: the top-level CMakeLists completes the link with the
# full plugin list via score_link_plugins_for_static, as it does for
# EncoderTester, so no static gate here.
#
# NOT EMSCRIPTEN for exactly the reason spelled out above EncoderTester: this
# is a bare add_executable that never passes through
# setup_score_common_features(), which is the only place emscripten's --bind is
# added, so the link fails on the _emval_* symbols Qt6Gui pulls in via embind
# (qlocalfileapi.cpp.o). It needs a GPU and an RHI, so it could never run in
# the wasm job anyway.
if(SCORE_READBACK_TESTER AND NOT EMSCRIPTEN)
add_executable(ReadbackTester tests/ReadbackTester.cpp)
target_include_directories(ReadbackTester PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/tests/fixtures")
target_link_libraries(ReadbackTester PRIVATE
  score_plugin_gfx score_plugin_media ${QT_PREFIX}::Gui)
enable_minimal_qt_plugins(ReadbackTester 1)

if(SCORE_TESTING)
  score_test_display_wrapper(_display_wrapper)
  add_test(NAME ReadbackTester COMMAND ${_display_wrapper} $<TARGET_FILE:ReadbackTester>)
  set_tests_properties(ReadbackTester PROPERTIES
    WORKING_DIRECTORY "${SCORE_ROOT_BINARY_DIR}"
    ENVIRONMENT "SCORE_AUDIO_BACKEND=dummy;ASAN_OPTIONS=detect_leaks=0:halt_on_error=0"
    LABELS "gui;gpu")
endif()
endif()

# PipeWire video round-trip harness: drives the real Gfx/Pipewire producer +
# consumer against the live daemon across all pixel formats and transports.
option(SCORE_PIPEWIRE_TESTER "Build the PipeWire video round-trip harness" ON)
# Every gate here is real: embind symbols under wasm, no pipewire off
# Linux, and the harness's raw reference producer links libpipewire directly
# (score itself only dlopens it), so the link library must exist. The harness
# uses QApplication directly and does not initialize score's plugin registry,
# avoiding a multi-gigabyte all-plugin static link.
find_library(PIPEWIRE_LIBRARY NAMES pipewire-0.3)
if(SCORE_PIPEWIRE_TESTER
   AND NOT EMSCRIPTEN AND NOT APPLE AND NOT WIN32
   AND TARGET pipewire::pipewire
   AND PIPEWIRE_LIBRARY)
add_executable(PipewireRoundtrip tests/PipewireRoundtrip.cpp)
target_include_directories(PipewireRoundtrip PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/tests/fixtures")
target_link_libraries(PipewireRoundtrip PRIVATE
  score_plugin_gfx score_plugin_media ${QT_PREFIX}::Gui ${QT_PREFIX}::Widgets
  pipewire::pipewire ${PIPEWIRE_LIBRARY} swscale)
if(SCORE_STATIC_QT AND TARGET Qt6::QOffscreenIntegrationPlugin)
  target_link_libraries(PipewireRoundtrip PRIVATE Qt6::QOffscreenIntegrationPlugin)
endif()

# Holds one output up until killed, for pointing an outside consumer at it by
# hand: OBS, a patchbay, a browser. The round-trip harness brings its own
# consumer and exits, so it cannot be used for that.
add_executable(PipewirePublish tests/PipewirePublish.cpp)
target_link_libraries(PipewirePublish PRIVATE
  score_plugin_gfx score_plugin_media ${QT_PREFIX}::Gui ${QT_PREFIX}::Widgets
  pipewire::pipewire ${PIPEWIRE_LIBRARY})
set_target_properties(PipewirePublish PROPERTIES FOLDER "Tests")
endif()

