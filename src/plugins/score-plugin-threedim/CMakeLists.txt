cmake_minimum_required(VERSION 3.24 FATAL_ERROR)
project(score_plugin_threedim LANGUAGES CXX)

if(NOT TARGET score_lib_base)
  include(ScoreExternalAddon)
endif()

if(NOT TARGET score_plugin_avnd)
  return()
endif()
if(NOT TARGET score_plugin_gfx)
  return()
endif()

find_package(${QT_VERSION} REQUIRED COMPONENTS Xml)

include("${3RDPARTY_FOLDER}/ssynth.cmake")
include("${3RDPARTY_FOLDER}/miniply.cmake")
include("${3RDPARTY_FOLDER}/mikktspace.cmake")
include("${3RDPARTY_FOLDER}/vcglib.cmake")
include("${3RDPARTY_FOLDER}/opengametools.cmake")

# fastgltf — vendored glTF 2.0 parser. Its configure step file(LOCK)s and then
# downloads the simdjson single-header unless a simdjson::simdjson target
# already exists. Pre-seeding deps/ is not enough: the pinned fastgltf wants
# 4.6.2 and re-downloads anything older, and the lock is taken before the
# version is even checked, so a filesystem without POSIX locks fails there too.
# Providing the target from the vendored copy skips that block entirely.
# fastgltf's export set cannot reference a target outside it, which is what
# FASTGLTF_ENABLE_INSTALL is documented for.
if(NOT TARGET simdjson::simdjson)
  add_library(score_simdjson STATIC "${3RDPARTY_FOLDER}/simdjson/simdjson.cpp")
  target_include_directories(score_simdjson PUBLIC "${3RDPARTY_FOLDER}/simdjson")
  set_target_properties(score_simdjson PROPERTIES POSITION_INDEPENDENT_CODE ON)
  add_library(simdjson::simdjson ALIAS score_simdjson)
endif()
if(NOT TARGET fastgltf)
  set(FASTGLTF_COMPILE_AS_CPP20 ON CACHE BOOL "" FORCE)
  set(FASTGLTF_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
  # Its memory pool is std::pmr, which Apple's libc++ only exports from macOS 14
  # on: an older deployment target links, then dies in dyld at launch.
  if(APPLE AND CMAKE_OSX_DEPLOYMENT_TARGET AND CMAKE_OSX_DEPLOYMENT_TARGET VERSION_LESS 14)
    set(FASTGLTF_DISABLE_CUSTOM_MEMORY_POOL ON CACHE BOOL "" FORCE)
  endif()
  add_subdirectory("${3RDPARTY_FOLDER}/fastgltf" "${CMAKE_CURRENT_BINARY_DIR}/fastgltf" EXCLUDE_FROM_ALL)
endif()

# spz — Niantic / Adobe reference SPZ decoder for compressed 3DGS files.
# v1-3 only (v4/ZSTD stubbed; see 3rdparty/spz/CMakeLists.txt). Pulls
# in zlib via ZLIB::ZLIB.
if(NOT TARGET spz)
  set(SPZ_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
  set(SPZ_BUILD_PYTHON_BINDINGS OFF CACHE BOOL "" FORCE)
  set(SPZ_BUILD_EXTENSIONS OFF CACHE BOOL "" FORCE)

  # spz falls back to FetchContent for zlib and zstd when find_package misses,
  # and a fetched dependency's own CMakeLists is then part of our configure --
  # including its add_test() calls. zlib 1.3.2 defaults ZLIB_BUILD_TESTING to
  # ON, which registers seventeen zlib_* entries in score's ctest; they are
  # EXCLUDE_FROM_ALL, so their executables never build and they report Not Run
  # in every full-suite run.
  set(ZLIB_BUILD_TESTING OFF CACHE BOOL "" FORCE)
  set(ZLIB_INSTALL OFF CACHE BOOL "" FORCE)
  # Not ZLIB_BUILD_SHARED OFF, however tempting: spz's CMakeLists sets
  # zlib_linkage_target to the SHARED target name `zlib` on its FetchContent
  # path, and zlib 1.3.2 only defines that target when ZLIB_BUILD_SHARED is on.
  # Turning it off deletes the target, so the bare name survives to the link
  # line and mold reports "library not found: zlib" when relinking
  # score_plugin_threedim.
  # Belt and braces for any other dependency spz may fetch: the CTest module
  # gates enable_testing()/add_test() on BUILD_TESTING for projects that use it.
  set(old_BUILD_TESTING ${BUILD_TESTING})
  set(BUILD_TESTING OFF)
  # spz has no export macros: in a dynamic-plugin build (BUILD_SHARED_LIBS) its
  # DLL would export nothing on Windows. It is only used by this plug-in.
  set(old_BUILD_SHARED_LIBS ${BUILD_SHARED_LIBS})
  set(BUILD_SHARED_LIBS OFF)

  add_subdirectory("${3RDPARTY_FOLDER}/spz" "${CMAKE_CURRENT_BINARY_DIR}/spz" EXCLUDE_FROM_ALL)

  set(BUILD_SHARED_LIBS ${old_BUILD_SHARED_LIBS})
  set(BUILD_TESTING ${old_BUILD_TESTING})

  if(MSVC)
    # The prebuilt sysroot's zconf.h includes <unistd.h> unconditionally;
    # provide a stub so spz's zlib usage compiles with MSVC / clang-cl.
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/spz-msvc-compat/unistd.h"
         "#include <io.h>\n#include <process.h>\n")
    target_include_directories(spz PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/spz-msvc-compat")

    # The same sysroot's libz was compiled with MinGW stack probes: its crc32
    # calls ___chkstk_ms, which the MSVC runtime names __chkstk (on x86_64 both
    # probe the pages below rsp - rax and leave rsp alone). Nothing defines it
    # when this plug-in is a DLL of its own.
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "AMD64|x86_64")
      target_link_options(spz INTERFACE "LINKER:/alternatename:___chkstk_ms=__chkstk")
    endif()
  endif()
endif()

# threedim addon
add_library(
  score_plugin_threedim
  Threedim/ModelDisplay/ModelDisplayNode.hpp
  Threedim/ModelDisplay/ModelDisplayNode.cpp
  Threedim/ModelDisplay/ModelSceneDrawer.hpp

  Threedim/RenderPipeline/RenderPipelineNode.hpp
  Threedim/RenderPipeline/RenderPipelineNode.cpp

  Threedim/ArrayToTexture.hpp
  Threedim/ArrayToTexture.cpp
  Threedim/CubemapComposer.hpp
  Threedim/CubemapComposer.cpp
  Threedim/CubemapLoader.hpp
  Threedim/CubemapLoader.cpp
  Threedim/ArrayToGeometry.hpp
  Threedim/ArrayToGeometry.cpp
  Threedim/BufferLoader.hpp
  Threedim/BufferLoader.cpp
  Threedim/BufferToGeometry.hpp
  Threedim/BufferToGeometry.cpp
  Threedim/BufferToGeometry2.hpp
  Threedim/BufferToGeometry2.cpp
  Threedim/GeometryInfo.hpp
  Threedim/GeometryInfo.cpp
  Threedim/GeometryPacker.hpp
  Threedim/GeometryPacker.cpp
  Threedim/GeometryToBuffer.hpp
  Threedim/GeometryToBuffer.cpp
  Threedim/GeometryToBufferStrategies.hpp
  Threedim/GeometryToBufferStrategies.cpp
  Threedim/Noise.hpp
  Threedim/Noise.cpp
  Threedim/GeometryLoader.hpp
  Threedim/GeometryLoader.cpp
  Threedim/RecentParseCache.hpp
  Threedim/SharedParses.hpp
  Threedim/AssetLoader.hpp
  Threedim/AssetLoader.cpp
  Threedim/AssetSequence.hpp
  Threedim/AssetSequenceFiles.hpp
  Threedim/AssetSequencePolicy.hpp
  Threedim/AssetSequence.cpp
  Threedim/Vdb/Blosc.hpp
  Threedim/Vdb/Blosc.cpp
  Threedim/Vdb/VdbReader.hpp
  Threedim/Vdb/VdbReader.cpp
  Threedim/Vdb/NanoVdb.hpp
  Threedim/Vdb/NanoVdb.cpp
  Threedim/Vdb/SceneFromVolume.hpp
  Threedim/Vdb/SceneFromVolume.cpp
  Threedim/GltfLiveLink.hpp
  Threedim/GltfLiveLink.cpp
  Threedim/LiveLink/Protocol.hpp
  Threedim/LiveLink/Server.hpp
  Threedim/LiveLink/Server.cpp
  Threedim/LiveLink/Components.hpp
  Threedim/LiveLink/NativeScene.hpp
  Threedim/LiveLink/NativeScene.cpp
  Threedim/FbxParser.hpp
  Threedim/FbxParser.cpp
  Threedim/MeshBuffers.hpp
  Threedim/AssetFolder.hpp
  Threedim/AssetImages.hpp
  Threedim/ObjScene.hpp
  Threedim/MaterialConventions.hpp
  Threedim/MaterialTree.hpp
  Threedim/ObjScene.cpp
  Threedim/GltfParser.hpp
  Threedim/GltfParser.cpp
  Threedim/MorphTargets.hpp
  Threedim/MorphTargets.cpp
  Threedim/VcgImporters.hpp
  Threedim/VcgImporters.cpp
  Threedim/Camera.hpp
  Threedim/Camera.cpp
  Threedim/CameraArray.hpp
  Threedim/CameraArray.cpp
  Threedim/CameraSwitch.hpp
  Threedim/Light.hpp
  Threedim/Light.cpp
  Threedim/Transform3D.hpp
  Threedim/Transform3D.cpp
  Threedim/TransformHelper.hpp

  Threedim/ScenePreprocessor/Executor.hpp
  Threedim/ScenePreprocessor/Executor.cpp
  Threedim/ScenePreprocessor/Metadata.hpp
  Threedim/ScenePreprocessor/Process.hpp
  Threedim/ScenePreprocessor/Process.cpp

  Threedim/SceneFilter/Executor.hpp
  Threedim/SceneFilter/Executor.cpp
  Threedim/SceneFilter/Metadata.hpp
  Threedim/SceneFilter/Process.hpp
  Threedim/SceneFilter/Process.cpp

  Threedim/FlattenedSceneFilter/Executor.hpp
  Threedim/FlattenedSceneFilter/Executor.cpp
  Threedim/FlattenedSceneFilter/Metadata.hpp
  Threedim/FlattenedSceneFilter/Process.hpp
  Threedim/FlattenedSceneFilter/Process.cpp

  Threedim/MergeGeometries/Executor.hpp
  Threedim/MergeGeometries/Executor.cpp
  Threedim/MergeGeometries/Metadata.hpp
  Threedim/MergeGeometries/Process.hpp
  Threedim/MergeGeometries/Process.cpp

  Threedim/SceneGlob.hpp
  Threedim/SceneGraphFilter.hpp
  Threedim/SceneGraphFilter.cpp
  Threedim/SceneSwitch.hpp
  Threedim/SceneSelector.hpp
  Threedim/SceneSelector.cpp
  Threedim/SceneGroup.hpp
  Threedim/SceneGroup.cpp
  Threedim/SceneDuplicator.hpp
  Threedim/SceneDuplicator.cpp
  Threedim/SceneFromMeshes.hpp
  Threedim/SceneFromMeshes.cpp
  Threedim/SceneInspector.hpp
  Threedim/SceneInspector.cpp
  Threedim/CreateCollection.hpp
  Threedim/CreateCollection.cpp
  Threedim/SceneResourceRoute.hpp
  Threedim/SceneResourceRoute.cpp
  Threedim/InjectBuffer.hpp
  Threedim/InjectBuffer.cpp
  Threedim/InjectTexture.hpp
  Threedim/InjectTexture.cpp
  Threedim/TagAs.hpp
  Threedim/TagAs.cpp
  Threedim/PBRMesh.hpp
  Threedim/PBRMesh.cpp
  Threedim/MaterialOverride.hpp
  Threedim/MaterialOverride.cpp
  Threedim/ConfigurePrimitive.hpp
  Threedim/ConfigurePrimitive.cpp
  Threedim/Instancer.hpp
  Threedim/Instancer.cpp
  Threedim/ShadowCascadeSetup.hpp
  Threedim/ShadowCascadeSetup.cpp
  Threedim/EnvironmentLoader.hpp
  Threedim/EnvironmentLoader.cpp
  Threedim/AnimationPlayer.hpp
  Threedim/AnimationPlayer.cpp
  Threedim/HumanoidPose.hpp
  Threedim/HumanoidPresets.hpp
  Threedim/HumanoidRetarget.hpp
  Threedim/HumanoidSourceAdapters.hpp
  Threedim/HumanoidSourceMaps.hpp
  Threedim/InverseKinematics.hpp
  Threedim/TextToMesh.hpp
  Threedim/TextToMesh.cpp
  Threedim/TextToTexture.hpp
  Threedim/ExtractBuffer2.hpp
  Threedim/ExtractBuffer2.cpp
  Threedim/ExtractSceneBuffer.hpp
  Threedim/ExtractSceneBuffer.cpp
  Threedim/ExtractTexture.hpp
  Threedim/ExtractTexture.cpp
  Threedim/BufferInfo.hpp
  Threedim/TextureInfo.hpp
  Threedim/ImageLoader.hpp
  Threedim/ImageLoader.cpp
  Threedim/TangentUtils.hpp
  Threedim/GltfMeshopt.hpp
  Threedim/BufferToGeometryCommon.hpp
  Threedim/Debug.hpp
  Threedim/MeshHelpers.hpp
  Threedim/PCLToGeometry.hpp
  Threedim/PCLToGeometry.cpp
  Threedim/Ply.hpp
  Threedim/Ply.cpp
  Threedim/PrimitiveCloud/PlyParser.hpp
  Threedim/PrimitiveCloud/PlyParser.cpp
  Threedim/PrimitiveCloud/SplatBinary.hpp
  Threedim/PrimitiveCloud/SplatBinary.cpp
  Threedim/PrimitiveCloud/SpzCodec.hpp
  Threedim/PrimitiveCloud/SpzCodec.cpp
  Threedim/PrimitiveCloud/SceneFromCloud.hpp
  Threedim/PrimitiveCloud/SceneFromCloud.cpp
  Threedim/PrimitiveCloud/FormatOverride.hpp
  Threedim/PrimitiveCloud/FormatOverride.cpp
  Threedim/Primitive.hpp
  Threedim/Primitive.cpp
  Threedim/StructureSynth.hpp
  Threedim/StructureSynth.cpp
  Threedim/TextureToBuffer.hpp
  Threedim/TinyObj.hpp
  Threedim/TinyObj.cpp
  Threedim/Vox.hpp
  Threedim/Vox.cpp
  Threedim/VoxelLoader.hpp
  Threedim/VoxelLoader.cpp
  Threedim/GeometryViewer/Executor.hpp
Threedim/GeometryViewer/Executor.cpp
Threedim/GeometryViewer/Commands.hpp
Threedim/GeometryViewer/Commands.cpp
Threedim/GeometryViewer/Layer.hpp
Threedim/GeometryViewer/Node.hpp
Threedim/GeometryViewer/Node.cpp
Threedim/GeometryViewer/Metadata.hpp
Threedim/GeometryViewer/Process.hpp
Threedim/GeometryViewer/Process.cpp
Threedim/GeometryViewer/Inspector.hpp
Threedim/GeometryViewer/Inspector.cpp
Threedim/GeometryViewer/SceneDrawer.hpp
Threedim/GeometryViewer/SceneDrawer.cpp
Threedim/GeometryViewer/SceneMonitor.hpp
Threedim/GeometryViewer/OrbitHandle.hpp
Threedim/GeometryViewer/SceneSummary.hpp
Threedim/GeometryViewer/CloudPoints.hpp
Threedim/GeometryViewer/CloudPoints.cpp
Threedim/GeometryViewer/SceneSummary.cpp

  Threedim/SceneEditor/Metadata.hpp
  Threedim/SceneEditor/SceneData.hpp
  Threedim/SceneEditor/SceneData.cpp
  Threedim/SceneEditor/AssetCache.hpp
  Threedim/SceneEditor/AssetCache.cpp
  Threedim/SceneEditor/SceneBuilder.hpp
  Threedim/SceneEditor/SceneGraft.hpp
  Threedim/SceneEditor/SceneBuilder.cpp
  Threedim/SceneEditor/Process.hpp
  Threedim/SceneEditor/Process.cpp
  Threedim/SceneEditor/Commands.hpp
  Threedim/SceneEditor/Commands.cpp
  Threedim/SceneEditor/Node.hpp
  Threedim/SceneEditor/Node.cpp
  Threedim/SceneEditor/Executor.hpp
  Threedim/SceneEditor/Executor.cpp
  Threedim/SceneEditor/ViewGeometry.hpp
  Threedim/SceneEditor/ViewGeometry.cpp
  Threedim/SceneEditor/SceneView.hpp
  Threedim/SceneEditor/SceneView.cpp
  Threedim/SceneEditor/Viewport.hpp
  Threedim/SceneEditor/Viewport.cpp
  Threedim/SceneEditor/Editor.hpp
  Threedim/SceneEditor/Editor.cpp
  Threedim/SceneEditor/Layer.hpp
  Threedim/SceneEditor/Layer.cpp
Threedim/ModelDisplay/Executor.hpp
  Threedim/ModelDisplay/Executor.cpp
  Threedim/ModelDisplay/Metadata.hpp
  Threedim/ModelDisplay/Process.hpp
  Threedim/ModelDisplay/Process.cpp

  Threedim/RenderPipeline/Executor.hpp
  Threedim/RenderPipeline/Executor.cpp
  Threedim/RenderPipeline/Metadata.hpp
  Threedim/RenderPipeline/Process.hpp
  Threedim/RenderPipeline/Process.cpp
  Threedim/RenderPipeline/Layer.hpp
  Threedim/RaytracePipeline/Executor.hpp
  Threedim/RaytracePipeline/Executor.cpp
  Threedim/RaytracePipeline/Metadata.hpp
  Threedim/RaytracePipeline/Process.hpp
  Threedim/RaytracePipeline/Process.cpp
  Threedim/RaytracePipeline/Layer.hpp

  Threedim/Splat/Executor.hpp
  Threedim/Splat/Executor.cpp
  Threedim/Splat/Metadata.hpp
  Threedim/Splat/Process.hpp
  Threedim/Splat/Process.cpp
  Threedim/Splat/GaussianSplatNode.hpp
  Threedim/Splat/GaussianSplatNode.cpp

  "${3RDPARTY_FOLDER}/ufbx/ufbx.c"
  score_plugin_threedim.hpp
  score_plugin_threedim.cpp)

# The shaderlib headers the built-in renderers include, as C++ strings.
# shaderlib/include holds copies of the score-csf-testers package's own,
# unchanged, so that both shade scenes alike.
set(_threedim_shaderlib "${CMAKE_CURRENT_SOURCE_DIR}/shaderlib/include")
set(_threedim_shaderlib_header "// Generated from shaderlib/include by CMakeLists.txt\n#pragma once\nnamespace Threedim::shaderlib\n{\n")
foreach(_glsl score_scene_common score_pbr_brdf)
  file(READ "${_threedim_shaderlib}/${_glsl}.glsl" _glsl_source)
  string(APPEND _threedim_shaderlib_header
    "inline constexpr const char ${_glsl}[] = R\"_glsl_(${_glsl_source})_glsl_\";\n")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${_threedim_shaderlib}/${_glsl}.glsl")
endforeach()
string(APPEND _threedim_shaderlib_header "}\n")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/ShaderLib.hpp.in" "${_threedim_shaderlib_header}")
configure_file(
  "${CMAKE_CURRENT_BINARY_DIR}/ShaderLib.hpp.in"
  "${CMAKE_CURRENT_BINARY_DIR}/Threedim/ShaderLib.hpp" COPYONLY)

set_property(TARGET score_plugin_threedim PROPERTY SCORE_CUSTOM_PCH 1)
setup_score_plugin(score_plugin_threedim)

score_generate_command_list_file(score_plugin_threedim
  "Threedim/RenderPipeline/Process.hpp;Threedim/RaytracePipeline/Process.hpp;Threedim/GeometryViewer/Commands.hpp;Threedim/SceneEditor/Commands.hpp")

set(_t "${3RDPARTY_FOLDER}")
score_register_license(fastgltf URL "https://github.com/spnda/fastgltf" FILES "${_t}/fastgltf/LICENSE.md")
score_register_license(meshoptimizer URL "https://github.com/zeux/meshoptimizer" FILES "${_t}/meshoptimizer/LICENSE.md")
score_register_license(simdjson URL "https://github.com/simdjson/simdjson" FILES "${_t}/simdjson/LICENSE")
score_register_license(nanovdb URL "https://github.com/AcademySoftwareFoundation/openvdb" FILES "${_t}/nanovdb/LICENSE")
score_register_license(spz URL "https://github.com/nianticlabs/spz" FILES "${_t}/spz/LICENSE")
score_register_license(zstd URL "https://github.com/facebook/zstd" FILES "${_t}/zstd/LICENSE")
score_register_license(ufbx URL "https://github.com/ufbx/ufbx" FILES "${_t}/ufbx/LICENSE")
score_register_license(miniply URL "https://github.com/vilya/miniply" FILES "${_t}/miniply/LICENSE.md")
score_register_license(mikktspace URL "https://github.com/mmikk/MikkTSpace" NOTICES "${_t}/mikktspace/mikktspace.h")
score_register_license(opengametools URL "https://github.com/jpaver/opengametools" FILES "${_t}/opengametools/LICENSE.md")
score_register_license(tinyobjloader URL "https://github.com/tinyobjloader/tinyobjloader" NOTICES "${_t}/tiny_obj_loader.h")
score_register_license(vcglib URL "https://github.com/cnr-isti-vclab/vcglib" FILES "${_t}/vcglib/LICENSE.txt")
score_register_license(libssynth URL "https://github.com/jcelerier/libssynth"
  FILES "${_t}/libssynth/LICENSE.README" "${_t}/libssynth/LICENSE.LGPL" "${_t}/libssynth/LICENSE.GPL3")

# ufbx.c is compiled straight into this plug-in, so it needs its header path
# here. libssynth / vcglib / miniply / mikktspace / opengametools come in as
# targets from their own .cmake files and carry their own include dirs.
target_include_directories(
  score_plugin_threedim SYSTEM
  PRIVATE
    "${3RDPARTY_FOLDER}/ufbx")

# It defines TINYOBJLOADER_IMPLEMENTATION for a header with a #pragma once, which
# another file of a unity build can include before it.
set_source_files_properties(
  Threedim/TinyObj.cpp PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)

# The decoders of EXT_meshopt_compression, and the search for the vertices that
# are the same, without the mesh optimizers.
add_library(score_meshopt STATIC
  "${3RDPARTY_FOLDER}/meshoptimizer/src/allocator.cpp"
  "${3RDPARTY_FOLDER}/meshoptimizer/src/indexcodec.cpp"
  "${3RDPARTY_FOLDER}/meshoptimizer/src/indexgenerator.cpp"
  "${3RDPARTY_FOLDER}/meshoptimizer/src/vertexcodec.cpp"
  "${3RDPARTY_FOLDER}/meshoptimizer/src/vertexfilter.cpp")
target_include_directories(
  score_meshopt SYSTEM PUBLIC "${3RDPARTY_FOLDER}/meshoptimizer/src")
set_target_properties(score_meshopt PROPERTIES
  POSITION_INDEPENDENT_CODE ON UNITY_BUILD OFF)

target_link_libraries(
  score_plugin_threedim PRIVATE score_plugin_engine score_plugin_avnd
                                score_plugin_gfx fmt::fmt ssynth Eigen3::Eigen
                                miniply mikktspace vcglib opengametools
                                fastgltf::fastgltf spz score_meshopt)

# OpenVDB / NanoVDB volumes (Threedim/Vdb). NanoVDB is header-only; the file
# readers and the Blosc decoder are ours, and only zlib is needed besides, for
# the files compressed with it: the same one spz found or fetched above.
target_include_directories(
  score_plugin_threedim SYSTEM
  PRIVATE
    "${3RDPARTY_FOLDER}/nanovdb")
score_vdb_use_zlib(score_plugin_threedim)
