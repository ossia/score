# Regression guards for the split/threedim hardening work.
#
# The score_plugin_threedim symbols are hidden (default visibility), so the
# execution tests COMPILE the specific engine .cpp under test directly into the
# test target (mirroring tests/unit's test_unit_threedim_loaders), pulling the
# plugin's own include set via its INCLUDE_DIRECTORIES property. External
# symbols they reference (score::gfx::GpuResourceRegistry / RenderList) are
# exported by score_plugin_gfx, so those targets link it.
#
# Shader-string / extension / leak-path findings are constant-text or failure-
# path fixes; their GPU-free guard reads the SHIPPED engine source and asserts
# the expected text (THREEDIM_SRC_DIR).
#
# Every target is its own executable so a crash-on-failure (e.g. the OBJ OOB
# segfault) cannot perturb its neighbours — mirroring the isolated gfx finding
# targets.

set(THREEDIM_DIR "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-threedim/Threedim")
set(THREEDIM_MIKKT "${SCORE_ROOT_SOURCE_DIR}/3rdparty/mikktspace/mikktspace.c")

# Add the engine plugins' full compile include set so a plugin .cpp compiled
# into a test target resolves its headers exactly as the plugin build does.
function(threedim_test_includes tgt)
  target_include_directories(${tgt} SYSTEM PRIVATE
    # The plugins' own source/binary dirs (so <Threedim/...> and <Gfx/...>
    # resolve) — CMAKE_INCLUDE_CURRENT_DIR adds these implicitly to the plugin
    # targets, so they are not in the INCLUDE_DIRECTORIES property below.
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-threedim"
    "${SCORE_ROOT_BINARY_DIR}/src/plugins/score-plugin-threedim"
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-gfx"
    "${SCORE_ROOT_BINARY_DIR}/src/plugins/score-plugin-gfx"
    # Deep 3rdparty include set the plugin sources need (mikktspace, avendish,
    # fastgltf, ufbx, vcglib, …).
    $<TARGET_PROPERTY:score_plugin_threedim,INCLUDE_DIRECTORIES>
    $<TARGET_PROPERTY:score_plugin_gfx,INCLUDE_DIRECTORIES>)
endfunction()

# -----------------------------------------------------------------------------
# DOCUMENTED GAP — finding #11 (equirect->cube per-face UBO): each of the 6 cube
# faces must get its own UBO slot (bound via a distinct dynamic offset) so every
# face samples its own direction. The entire fix lives inside CubemapLoader's
# setupEquirectPipeline() / renderEquirectangular(), both of which require a
# FULLY-INITIALISED score::gfx::RenderList (outputUBO() allocated, shaders
# compiled, and the 6 face QRhiTextureRenderTargets bound to the cube texture)
# driving CubemapLoader through its CpuFilterNode wrapper. The headless fixture
# only constructs RenderLists for score::gfx graph nodes (ISF/CSF/BackgroundNode)
# via Graph::createAllRenderLists — there is no standalone path to build one for
# an avnd 3D CPU-filter node, and a bare RenderList(output,state) is unusable
# until that Graph init runs. Proving the defect (all 6 faces coming out
# identical) further needs a 6-face cubemap render + per-face readback.
# That is real render infrastructure, not a unit seam, so #11 is left as an
# honest gap rather than a faked pass. The sibling clamp fix (#3) IS covered
# because createCubemapTexture() needs only a QRhi.
#
# -----------------------------------------------------------------------------
# Source-text guards (findings #5, #6, #12, #14). Pure Catch2 — no engine link.
foreach(pair
    "shader_strings:ShaderStrings.cpp"       # #5 triplanar + #6 equirect
    "hdr_extensions:HdrExtensions.cpp"       # #12 HDR extension honesty
    "extract_leak:ExtractLeak.cpp"           # #14 partial-init release (source)
    "fisheye:FisheyeProjections.cpp")
  string(REPLACE ":" ";" _p "${pair}")
  list(GET _p 0 _name)
  list(GET _p 1 _src)
  score_add_test(test_threedim_${_name} SOURCES ${_src})
  target_compile_definitions(test_threedim_${_name}
    PRIVATE THREEDIM_SRC_DIR="${THREEDIM_DIR}")
endforeach()

# -----------------------------------------------------------------------------
# #1 CRASH — OBJ loader OOB. Drives ObjFromString directly with malformed .obj.
# Compiles TinyObj.cpp; mikktspace.c (its only out-of-line dependency) is built
# as a separate C static lib so the test target's C++ PCH stays consistent.
add_library(threedim_test_mikktspace STATIC "${THREEDIM_MIKKT}")
target_include_directories(threedim_test_mikktspace SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/mikktspace")
set_target_properties(threedim_test_mikktspace PROPERTIES
  DISABLE_PRECOMPILE_HEADERS ON
  POSITION_INDEPENDENT_CODE ON
  FOLDER "Tests")

score_add_test(test_threedim_obj_crash
  SOURCES ObjCrash.cpp "${THREEDIM_DIR}/TinyObj.cpp"
  LIBS threedim_test_mikktspace)
threedim_test_includes(test_threedim_obj_crash)

# -----------------------------------------------------------------------------
# #10 correctness — AnimationPlayer Speed advances. Compiles AnimationPlayer.cpp
# (needs Qt Gui for QMatrix4x4/QQuaternion). No GPU.
score_add_test(test_threedim_animation_speed
  SOURCES AnimationSpeed.cpp "${THREEDIM_DIR}/AnimationPlayer.cpp"
  LIBS ${QT_PREFIX}::Gui)
threedim_test_includes(test_threedim_animation_speed)

# #9 correctness — AnimationPlayer must write sampled TRS into skeleton
# joints[] (the data the renderer's FK consumes) so skinned meshes deform.
# Pure state — no GPU.
score_add_test(test_threedim_animation_skinning
  SOURCES AnimationSkinning.cpp "${THREEDIM_DIR}/AnimationPlayer.cpp"
  LIBS ${QT_PREFIX}::Gui)
threedim_test_includes(test_threedim_animation_skinning)

# -----------------------------------------------------------------------------
# #2 CRASH — Instancer instance_count clamp.  #7 — ExtractBuffer2 index sizing.
# #8 — Camera::release resets m_state.  Each compiles its engine .cpp and links
# score_plugin_gfx for the exported GpuResourceRegistry/RenderList symbols (and
# its PUBLIC Qt GuiPrivate include for qrhi_p.h). Pure logic — no GPU / display.
score_add_test(test_threedim_instancer_clamp
  SOURCES InstancerClamp.cpp "${THREEDIM_DIR}/Instancer.cpp"
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_instancer_clamp)

# Scene-object contracts: live buffer views, a named attribute, instancer
# subview and packed points, a reflected prototype, and camera projection.
# Pure logic, no GPU: the nodes are compiled in and no QRhi handle is
# dereferenced.
score_add_test(test_threedim_scene_object_contracts
  SOURCES SceneObjectContracts.cpp "${THREEDIM_DIR}/Instancer.cpp"
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_scene_object_contracts)

# #4 CRASH — Instancer must rebuild when ANY Points buffer handle changes (a
# reallocated secondary attribute buffer left a dangling handle -> GPU UAF).
# Pure logic — no GPU.
score_add_test(test_threedim_instancer_stale
  SOURCES InstancerStaleBuffer.cpp "${THREEDIM_DIR}/Instancer.cpp"
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_instancer_stale)

# PBR Mesh publishes its material factors from the colour controls (base
# RGBA, emissive colour x strength). Pure logic — no GPU.
score_add_test(test_threedim_pbr_mesh_material
  SOURCES PBRMeshMaterial.cpp "${THREEDIM_DIR}/PBRMesh.cpp"
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_pbr_mesh_material)

score_add_test(test_threedim_extract_index
  SOURCES ExtractIndex.cpp "${THREEDIM_DIR}/ExtractBuffer2.cpp"
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_extract_index)

# #13 correctness — compute-extraction SRB rebuild must stay layout-compatible
# with the pipeline (uniform@0/src@1/out@2). Header-only strategy driven on a
# REAL offscreen QRhi: init()+update()+dispatch, then read the extracted buffer
# back and assert it equals the source normals. GPU — needs DISPLAY; SKIPs where
# compute / non-uniform readback is unavailable.
score_add_test(test_threedim_extract_compute_srb
  SOURCES ExtractComputeSrb.cpp
  GUI
  PLUGINS score_plugin_gfx score_plugin_scenario score_lib_process)
threedim_test_includes(test_threedim_extract_compute_srb)
set_property(TEST test_threedim_extract_compute_srb APPEND PROPERTY LABELS gpu)

score_add_test(test_threedim_camera_release
  SOURCES CameraRelease.cpp "${THREEDIM_DIR}/Camera.cpp"
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_camera_release)

# The Geometry viewer's walk of a scene: draws, framed bounds, gizmos and the
# summary of its views. Pure logic, no GPU.
score_add_test(test_threedim_geometry_viewer_scene
  SOURCES GeometryViewerScene.cpp "${THREEDIM_DIR}/GeometryViewer/SceneSummary.cpp"
  PLUGINS score_plugin_gfx score_lib_process
  LIBS ${QT_PREFIX}::Gui fmt::fmt)
threedim_test_includes(test_threedim_geometry_viewer_scene)

# The plane and the axes of the Geometry viewer are one frame of reference.
if(TARGET score_plugin_threedim)
  score_plugin_hidden_sources(_geometry_viewer_guides_sources
    "${THREEDIM_DIR}/GeometryViewer/Node.cpp"
    "${THREEDIM_DIR}/GeometryViewer/SceneDrawer.cpp"
    "${THREEDIM_DIR}/GeometryViewer/SceneSummary.cpp")
  score_add_test(test_threedim_geometry_viewer_guides
    SOURCES GeometryViewerGuides.cpp ${_geometry_viewer_guides_sources}
    PLUGINS score_plugin_threedim score_plugin_gfx score_lib_process
    LIBS ${QT_PREFIX}::Gui)
  threedim_test_includes(test_threedim_geometry_viewer_guides)
endif()

# -----------------------------------------------------------------------------
# The pure scene_state -> scene_state algebra, plus TagAs. Header-inline nodes
# need no engine .cpp; the rest compile theirs in. score_plugin_gfx supplies
# the GpuResourceRegistry / RenderList symbols
# their init/update/release reference — none of which these tests call, so the
# arena slots stay invalid and no GPU is touched.
score_add_test(test_threedim_scene_graph_ops
  SOURCES SceneGraphOps.cpp
    "${THREEDIM_DIR}/ConfigurePrimitive.cpp"
    "${THREEDIM_DIR}/SceneGroup.cpp"
    "${THREEDIM_DIR}/SceneSelector.cpp"
    "${THREEDIM_DIR}/SceneDuplicator.cpp"
    "${THREEDIM_DIR}/TagAs.cpp"
    "${THREEDIM_DIR}/PrimitiveCloud/FormatOverride.cpp"
  PLUGINS score_plugin_gfx
  LIBS ${QT_PREFIX}::Gui)
threedim_test_includes(test_threedim_scene_graph_ops)

# CameraArray's six cubemap faces — the producer side of issue #163. Entirely
# header-inline; only Qt Gui is needed for QQuaternion.
score_add_test(test_threedim_camera_array_faces
  SOURCES CameraArrayFaces.cpp
  LIBS ${QT_PREFIX}::Gui)
threedim_test_includes(test_threedim_camera_array_faces)

# Transform3D TRS composition + the TransformHelper free functions.
score_add_test(test_threedim_transform3d
  SOURCES Transform3DCompose.cpp "${THREEDIM_DIR}/Transform3D.cpp"
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_transform3d)

# ShadowCascadeSetup's cascade math: split scheme, findActiveCamera id
# filtering, the reverse-Z NDC flip, the zPad direction, the shadow-casting
# light choice, the light slot it records and the no-camera fallback volume.
score_add_test(test_threedim_shadow_cascades
  SOURCES ShadowCascades.cpp "${THREEDIM_DIR}/ShadowCascadeSetup.cpp"
  LIBS ${QT_PREFIX}::Gui
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_shadow_cascades)

# EnvironmentLoader's fog mode and density controls reach scene_environment.
score_add_test(test_threedim_environment_fog
  SOURCES EnvironmentFog.cpp "${THREEDIM_DIR}/EnvironmentLoader.cpp"
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_environment_fog)

# EXPECTED RED. Contracts the engine does not satisfy yet (issue #163's
# one-entry `camera` aux; CameraSwitch's Blend accumulating onto default-
# constructed components). Isolated so an open defect does not mask the
# green suites, and so the entry flips to PASS on the day it is fixed.
score_add_test(test_threedim_known_defects
  SOURCES KnownDefects.cpp
  PLUGINS score_plugin_gfx
  LIBS ${QT_PREFIX}::Gui)
threedim_test_includes(test_threedim_known_defects)
target_compile_definitions(test_threedim_known_defects PRIVATE
  GFX_SRC_DIR="${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-gfx/Gfx")

# #3 CRASH — CubemapLoader must clamp the cube face size to the device
# TextureSizeMax (and check create()). Drives createCubemapTexture() directly on
# a REAL offscreen QRhi with an over-limit size and asserts the clamp. GPU —
# needs DISPLAY; SKIPs without a real device. Compiles CubemapLoader.cpp for the
# createCubemapTexture symbol.
score_plugin_hidden_sources(_cubemap_hidden
  "${THREEDIM_DIR}/CubemapLoader.cpp")
score_add_test(test_threedim_cubemap_clamp
  SOURCES CubemapClamp.cpp ${_cubemap_hidden}
  GUI
  PLUGINS score_plugin_gfx score_plugin_scenario score_lib_process)
threedim_test_includes(test_threedim_cubemap_clamp)
set_property(TEST test_threedim_cubemap_clamp APPEND PROPERTY LABELS gpu)

# -----------------------------------------------------------------------------
# ASSET INGESTION + MESH GENERATION. All CPU: parsers, primitive generators and
# the descriptor-building code between them. None of these touch a QRhi, so they
# run headless with no display.

# The attribute-description layer every extraction strategy goes through
# (attributeFormat*/isFloatFormat/findAttribute/attribute_lookup). Header-only;
# score_plugin_gfx supplies the RenderState/RenderList declarations the header
# pulls in.
score_add_test(test_threedim_geometry_attributes
  SOURCES GeometryAttributeLookup.cpp
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_geometry_attributes)

# Primitive generators (Plane/Cube/Sphere/Icosahedron/Cone/Cylinder/Torus) and
# ArrayToMesh. Both build on vcglib (header-only) and on the shared
# createMesh/loadTriMesh expansion in Primitive.cpp; Qt Gui is needed for the
# QMatrix4x4 in TinyObj.hpp.
score_add_test(test_threedim_primitive_meshes
  SOURCES PrimitiveMeshes.cpp
    "${THREEDIM_DIR}/Primitive.cpp"
    "${THREEDIM_DIR}/ArrayToGeometry.cpp"
  LIBS ${QT_PREFIX}::Gui)
threedim_test_includes(test_threedim_primitive_meshes)

# MagicaVoxel ingestion: Vox.cpp (opengametools is header-only, pulled in by
# Vox.cpp's own OGT_*_IMPLEMENTATION defines) plus the VoxelLoader node that
# wraps it. Malformed .vox fixtures are driven in a forked child, so a parser
# crash is reported instead of killing the executable.
score_add_test(test_threedim_voxel_assets
  SOURCES VoxelAssets.cpp
    "${THREEDIM_DIR}/Vox.cpp"
    "${THREEDIM_DIR}/VoxelLoader.cpp"
  LIBS ${QT_PREFIX}::Gui)
threedim_test_includes(test_threedim_voxel_assets)

# GeometryLoader's extension dispatch and the four parsers behind it: TinyObj
# (needs the mikktspace tangent generator), Ply (miniply) and VcgImporters
# (STL/OFF, vcglib header-only). Also covers GaussianSplatsFromPly.
score_add_test(test_threedim_geometry_loader_formats
  SOURCES GeometryLoaderFormats.cpp
    "${THREEDIM_DIR}/GeometryLoader.cpp"
    "${THREEDIM_DIR}/TinyObj.cpp"
    "${THREEDIM_DIR}/Ply.cpp"
    "${THREEDIM_DIR}/VcgImporters.cpp"
  LIBS ${QT_PREFIX}::Gui miniply mikktspace)
threedim_test_includes(test_threedim_geometry_loader_formats)

# PCLToMesh2 (Pointcloud to mesh): GPU-buffer -> dynamic_gpu_geometry
# descriptor building. Pure CPU state — the buffer handle is opaque — so no
# QRhi / display. Compiles PCLToGeometry.cpp for the out-of-line ctor and
# operator(); Qt Gui supplies QMatrix4x4/QQuaternion for TinyObj.hpp's
# rebuild_transform.
score_add_test(test_threedim_pcl_to_geometry
  SOURCES PCLToGeometryTest.cpp "${THREEDIM_DIR}/PCLToGeometry.cpp"
  LIBS ${QT_PREFIX}::Gui)
threedim_test_includes(test_threedim_pcl_to_geometry)

# MaterialOverride through flattenScene: the draws resolve to the clones.
score_add_test(test_threedim_material_override_draws
  SOURCES MaterialOverrideDraws.cpp "${THREEDIM_DIR}/MaterialOverride.cpp"
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_material_override_draws)

# InverseKinematics (2-bone analytic solver). Entirely header-inline — pure
# scene_state / QQuaternion math, no engine .cpp and no GPU; Qt Gui supplies
# QQuaternion/QVector3D/QMatrix4x4 (same shape as test_threedim_camera_array_faces).
score_add_test(test_threedim_inverse_kinematics
  SOURCES InverseKinematicsTest.cpp
  LIBS ${QT_PREFIX}::Gui)
threedim_test_includes(test_threedim_inverse_kinematics)

# MaterialOverride's material-table rewrite: clone targeting (All/ByIndex),
# factor/texture override + revert, clone-pointer stability, dirty/version
# algebra. Pure scene_state logic — no GPU, no Qt Gui, no exported gfx
# symbols (rebuild()/operator()() reference no GpuResourceRegistry/RenderList).
score_add_test(test_threedim_material_override
  SOURCES MaterialOverrideTest.cpp "${THREEDIM_DIR}/MaterialOverride.cpp")
threedim_test_includes(test_threedim_material_override)

# Material Override takes its base and emissive colours from colour controls.
score_add_test(test_threedim_material_override_color
  SOURCES MaterialOverrideColor.cpp "${THREEDIM_DIR}/MaterialOverride.cpp")
threedim_test_includes(test_threedim_material_override_color)

# SceneGraphFilter: the scene_state -> scene_state culling predicate walker.
# Pure CPU — the whole unit is rebuild()/operator()(); no GPU, no Qt.
score_add_test(test_threedim_scene_graph_filter
  SOURCES SceneGraphFilterTest.cpp "${THREEDIM_DIR}/SceneGraphFilter.cpp")
threedim_test_includes(test_threedim_scene_graph_filter)

# GeometryPacker's CPU-side packing contract: interleave order, output stride,
# per-attribute offsets, vec4 padding, missing-attribute skip, source-location
# arithmetic and index passthrough — all computed in PackedExtractionStrategy::
# init() before any QRhi work (the vertices==0 "Zero output size" guard returns
# first). Compiles GeometryPacker.cpp for buildAttributeSpecs()/specsChanged();
# score_plugin_gfx supplies the exported makeCompute / RenderList symbols the
# header-inline strategy references (never reached at runtime). No GPU/display.
score_add_test(test_threedim_geometry_packer
  SOURCES GeometryPackerTest.cpp "${THREEDIM_DIR}/GeometryPacker.cpp"
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_geometry_packer)

# Humanoid pose/retarget family: presets, source maps, keypoint/tracker
# adapters and the HumanoidRetarget offset math. Entirely header-inline
# (HumanoidRetarget.hpp and friends), so no engine .cpp TU is compiled in;
# score_plugin_gfx supplies the ossia scene_state/geometry_port declarations,
# same as test_threedim_geometry_attributes. Pure state — no GPU / display.
score_add_test(test_threedim_humanoid_retarget
  SOURCES HumanoidRetargetTest.cpp
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_humanoid_retarget)

# StrucSynth (Structure Synth): EisenScript -> mesh through the vendored
# libssynth and ObjFromString. The unit's whole surface is the synchronous
# static worker::work() seam, so no threads/GPU/QApplication (libssynth's
# ProgressDialog is a stub). Compiles StructureSynth.cpp (the unit) and
# TinyObj.cpp (ObjFromString); links the vendored `ssynth` static target
# and threedim_test_mikktspace for TinyObj.cpp's genTangSpaceDefault reference
# (never reached: ssynth OBJ output carries no texcoords); Qt Gui for
# QMatrix4x4/QQuaternion in TinyObj.hpp.
score_add_test(test_threedim_structure_synth
  SOURCES StructureSynthTest.cpp
          "${THREEDIM_DIR}/StructureSynth.cpp"
          "${THREEDIM_DIR}/TinyObj.cpp"
  LIBS ssynth threedim_test_mikktspace ${QT_PREFIX}::Gui)
threedim_test_includes(test_threedim_structure_synth)

# BuffersToGeometry / BuffersToGeometry2 (Buffers to geometry): raw GPU
# buffers + layout controls -> dynamic_gpu_geometry descriptor building.
# Pure CPU state — handles are opaque — so no QRhi / display. Compiles both
# engine .cpps for the out-of-line ctors and operator(); score_plugin_gfx
# supplies the include set GeometryToBufferStrategies.hpp pulls in; Qt Gui
# supplies QMatrix4x4/QQuaternion for TransformHelper.hpp / TinyObj.hpp.
score_add_test(test_threedim_buffer_to_geometry
  SOURCES BufferToGeometryTest.cpp
    "${THREEDIM_DIR}/BufferToGeometry.cpp"
    "${THREEDIM_DIR}/BufferToGeometry2.cpp"
  PLUGINS score_plugin_gfx
  LIBS ${QT_PREFIX}::Gui)
threedim_test_includes(test_threedim_buffer_to_geometry)

# TextToMesh: the QRawFont -> QPainterPath -> ear-clip tessellation pipeline
# and its scene_state / mesh-reuse / dirty contract. CPU-only (init/update/
# release never called), but QFont needs a QGuiApplication + font database:
# the test makes one on first use and defaults QT_QPA_PLATFORM=offscreen.
# score_plugin_gfx supplies the exported GpuResourceRegistry/RenderList
# symbols the compiled-in TU references (never reached at runtime).
score_add_test(test_threedim_text_to_mesh
  SOURCES TextToMeshTest.cpp "${THREEDIM_DIR}/TextToMesh.cpp"
  PLUGINS score_plugin_gfx
  LIBS ${QT_PREFIX}::Gui)
threedim_test_includes(test_threedim_text_to_mesh)

# Text to Texture — CPU rasterization of a string into an RGBA8 texture.
# Header-only node (QPainter on QImage — no GPU / QRhi / engine .cpp), so
# only the include set is needed. Qt Gui for QImage/QPainter/QFont; the test
# makes a QGuiApplication on demand. Assertions are font-independent.
score_add_test(test_threedim_text_to_texture
  SOURCES TextToTextureTest.cpp
  LIBS ${QT_PREFIX}::Gui)
threedim_test_includes(test_threedim_text_to_texture)

# SplatLoader ("Splat loader" node, BufferLoader.cpp): the file-port process()
# closure that moves GaussianSplatsFromPly results into node state, and the
# m_changed dirty-flag lifecycle. CPU seam only — init/update/release need a
# live RenderList/QRhi. Compiles BufferLoader.cpp for the node's out-of-line
# members and Ply.cpp for GaussianSplatsFromPly (miniply); score_plugin_gfx
# exports the RenderList symbols BufferLoader.cpp's TU references; Qt Gui
# supplies QMatrix4x4 (TinyObj.hpp) and the QRhi symbols.
score_add_test(test_threedim_buffer_loader
  SOURCES BufferLoaderTest.cpp
    "${THREEDIM_DIR}/BufferLoader.cpp"
    "${THREEDIM_DIR}/Ply.cpp"
  LIBS ${QT_PREFIX}::Gui miniply
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_buffer_loader)

# InjectBuffer + ExtractSceneBuffer: the aux-buffer injection / scene-slot
# extraction pair. InjectBuffer is pure scene_state algebra (no GPU symbol);
# ExtractSceneBuffer.cpp references GpuResourceRegistry::buffer() and pulls in
# RenderList.hpp, so score_plugin_gfx supplies those exported symbols (never
# reached at runtime — the tests stop at the null-scene guard). GPU-side slot
# resolution is out of scope here.
score_add_test(test_threedim_buffer_inject_extract
  SOURCES BufferInjectExtractTest.cpp
    "${THREEDIM_DIR}/InjectBuffer.cpp"
    "${THREEDIM_DIR}/ExtractSceneBuffer.cpp"
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_buffer_inject_extract)

# InjectTexture / ExtractTexture / TextureToBuffer — the aux-texture trio
# around the scene cable. InjectTexture is pure scene_state algebra;
# ExtractTexture's update()/release() never dereference their RenderList& /
# batch& (inert-reference seam, as CameraRelease.cpp), with stub QRhiTexture/
# QRhiBuffer subclasses providing the inline metadata getters; TextureToBuffer
# is header-only and only its pre-QRhi guard paths are driven. No GPU/display.
score_add_test(test_threedim_texture_inject_extract
  SOURCES TextureInjectExtractTest.cpp
    "${THREEDIM_DIR}/InjectTexture.cpp"
    "${THREEDIM_DIR}/ExtractTexture.cpp"
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_texture_inject_extract)

# The four payload kinds SceneGPUState.cpp:617-618 admits it does not
# render (gaussian_splat, voxel_field, point_cloud, volume) survive
# merge_scenes + the SceneGraphFilter payload rebuild, and contribute ZERO
# entries to every FlatScene counter. Compiles SceneGraphFilter.cpp (the
# transport visitor under test); ossia::merge_scenes comes from libossia
# through score_lib_base, and score::gfx::flattenScene is
# SCORE_PLUGIN_GFX_EXPORT, so score_plugin_gfx is LINKED, not recompiled.
# Qt Gui for the QMatrix4x4 in FlatScene. Pure CPU: no QRhi, no display.
score_add_test(test_threedim_scene_payload_transport
  SOURCES ScenePayloadTransportTest.cpp
    "${THREEDIM_DIR}/SceneGraphFilter.cpp"
  PLUGINS score_plugin_gfx
  LIBS ${QT_PREFIX}::Gui)
threedim_test_includes(test_threedim_scene_payload_transport)
target_compile_definitions(test_threedim_scene_payload_transport PRIVATE
  GFX_SRC_DIR="${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-gfx/Gfx")

# The two scene approximations the product admits to in
# comments -- area lights collapsed to points, and SceneFilterNode mode 2
# behaving like mode 1 -- asserted as the CORRECT behaviour so they flip to a
# plain pass the day they are implemented.
score_add_test(test_threedim_scene_approximation_pins
  SOURCES SceneApproximationPins.cpp
    "${THREEDIM_DIR}/Light.cpp"
  PLUGINS score_plugin_gfx
  LIBS ${QT_PREFIX}::Gui)
threedim_test_includes(test_threedim_scene_approximation_pins)
target_compile_definitions(test_threedim_scene_approximation_pins
  PRIVATE THREEDIM_SRC_DIR="${THREEDIM_DIR}")

# Primitive subdivision inputs are clamped to their declared ranges.
score_add_test(test_threedim_primitive_range_clamp
  SOURCES PrimitiveRangeClamp.cpp
    "${THREEDIM_DIR}/Primitive.cpp"
  LIBS ${QT_PREFIX}::Gui)
threedim_test_includes(test_threedim_primitive_range_clamp)

# PLY column fingerprint: 3DGS / Mip-GOF (filter_3D) / 2DGS (no scale_2) get
# distinct format_id + struct_type_name. Pure parsing, no GPU.
score_add_test(test_threedim_ply_fingerprint
  SOURCES PlyFingerprint.cpp
    "${THREEDIM_DIR}/PrimitiveCloud/PlyParser.cpp"
    "${3RDPARTY_FOLDER}/miniply/miniply.cpp"
  LIBS ${QT_PREFIX}::Core)
threedim_test_includes(test_threedim_ply_fingerprint)
target_include_directories(test_threedim_ply_fingerprint SYSTEM PRIVATE
  "${3RDPARTY_FOLDER}/miniply")

# Repack attributes rebinds once its source buffers arrive, never aliasing its
# output as a load binding.
score_add_test(test_threedim_geometry_packer_rebind
  SOURCES GeometryPackerRebind.cpp
  GUI
  PLUGINS score_plugin_gfx score_plugin_scenario score_lib_process)
threedim_test_includes(test_threedim_geometry_packer_rebind)
set_property(TEST test_threedim_geometry_packer_rebind APPEND PROPERTY LABELS gpu)

# Text to Mesh: glyph coverage under the non-zero rule and newline handling.
score_add_test(test_threedim_text_to_mesh_triangulation
  SOURCES TextToMeshTriangulation.cpp "${THREEDIM_DIR}/TextToMesh.cpp"
  PLUGINS score_plugin_gfx
  LIBS ${QT_PREFIX}::Gui)
threedim_test_includes(test_threedim_text_to_mesh_triangulation)

# AnimationPlayer samples TRS channels per glTF 2.0: the anim_box.gltf scenario,
# STEP and CUBICSPLINE interpolation. Pure state, no GPU.
score_add_test(test_threedim_animation_interpolation
  SOURCES AnimationInterpolation.cpp "${THREEDIM_DIR}/AnimationPlayer.cpp"
  LIBS ${QT_PREFIX}::Gui)
threedim_test_includes(test_threedim_animation_interpolation)

# A glTF animation is imported and drives AnimationPlayer.
score_plugin_hidden_sources(_gltf_anim_hidden
    "${THREEDIM_DIR}/GltfParser.cpp" "${THREEDIM_DIR}/MorphTargets.cpp"
    "${THREEDIM_DIR}/AnimationPlayer.cpp")
score_add_test(test_threedim_gltf_animation
  SOURCES GltfAnimation.cpp ${_gltf_anim_hidden}
  PLUGINS score_plugin_threedim score_plugin_gfx score_plugin_avnd
  LIBS fastgltf ${QT_PREFIX}::Gui)
threedim_test_includes(test_threedim_gltf_animation)
target_compile_definitions(test_threedim_gltf_animation PRIVATE
  THREEDIM_TEST_DIR="${CMAKE_CURRENT_SOURCE_DIR}")

# A glTF skin keeps its joint hierarchy and rest pose, animated or not.
score_plugin_hidden_sources(_gltf_skin_hidden
    "${THREEDIM_DIR}/GltfParser.cpp" "${THREEDIM_DIR}/MorphTargets.cpp"
    "${THREEDIM_DIR}/AnimationPlayer.cpp")
score_add_test(test_threedim_gltf_skin_hierarchy
  SOURCES GltfSkinHierarchy.cpp ${_gltf_skin_hidden}
  PLUGINS score_plugin_threedim score_plugin_gfx score_plugin_avnd
  LIBS fastgltf ${QT_PREFIX}::Gui)
threedim_test_includes(test_threedim_gltf_skin_hierarchy)
target_compile_definitions(test_threedim_gltf_skin_hierarchy PRIVATE
  THREEDIM_TEST_DIR="${CMAKE_CURRENT_SOURCE_DIR}")

# Nodes that instance one glTF mesh share its mesh_primitive stable_id, so the
# scene preprocessor keeps one GPU copy of it.
score_plugin_hidden_sources(_gltf_shared_mesh_hidden
    "${THREEDIM_DIR}/GltfParser.cpp" "${THREEDIM_DIR}/MorphTargets.cpp")
score_add_test(test_threedim_gltf_shared_mesh
  SOURCES GltfSharedMeshTest.cpp ${_gltf_shared_mesh_hidden}
  PLUGINS score_plugin_threedim score_plugin_gfx score_plugin_avnd
  LIBS fastgltf ${QT_PREFIX}::Gui)
threedim_test_includes(test_threedim_gltf_shared_mesh)
target_compile_definitions(test_threedim_gltf_shared_mesh PRIVATE
  THREEDIM_TEST_DIR="${CMAKE_CURRENT_SOURCE_DIR}")

# FBX: nodes instancing one geometry share its mesh_primitive stable_id, and
# FBX node TRS animation is imported and drives AnimationPlayer.
get_target_property(_fbx_threedim_type score_plugin_threedim TYPE)
set(_fbx_libs ${QT_PREFIX}::Gui)
if(NOT _fbx_threedim_type STREQUAL "STATIC_LIBRARY")
  add_library(threedim_test_ufbx STATIC "${SCORE_ROOT_SOURCE_DIR}/3rdparty/ufbx/ufbx.c")
  set_target_properties(threedim_test_ufbx PROPERTIES
    DISABLE_PRECOMPILE_HEADERS ON
    POSITION_INDEPENDENT_CODE ON
    FOLDER "Tests")
  list(APPEND _fbx_libs threedim_test_ufbx threedim_test_mikktspace)
endif()
score_plugin_hidden_sources(_fbx_instancing_hidden
    "${THREEDIM_DIR}/FbxParser.cpp"
    "${THREEDIM_DIR}/AnimationPlayer.cpp")
score_add_test(test_threedim_fbx_instancing_animation
  SOURCES FbxInstancingAnimation.cpp ${_fbx_instancing_hidden}
  PLUGINS score_plugin_threedim score_plugin_gfx score_plugin_avnd
  LIBS ${_fbx_libs})
threedim_test_includes(test_threedim_fbx_instancing_animation)
target_compile_definitions(test_threedim_fbx_instancing_animation PRIVATE
  THREEDIM_TEST_DIR="${CMAKE_CURRENT_SOURCE_DIR}")

# The scene nodes' list inputs are string-list controls; the nodes read
# the texts of keyed rows, plain lists and single strings through the
# executors' oscr::from_ossia_value call.
score_add_test(test_threedim_string_list_control
  SOURCES StringListControlTest.cpp)
threedim_test_includes(test_threedim_string_list_control)

# Camera Roll control and the straight-down / straight-up orientation.
score_add_test(test_threedim_camera_roll_pole
  SOURCES CameraRollPole.cpp "${THREEDIM_DIR}/Camera.cpp"
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_camera_roll_pole)

# Off-axis camera: lens shift, OpenCV intrinsics, raw pose and projection.
score_add_test(test_threedim_camera_off_axis
  SOURCES CameraOffAxis.cpp "${THREEDIM_DIR}/Camera.cpp"
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_camera_off_axis)

# Calibration files: one reader and writer of name.json and its listed maps.
score_add_test(test_threedim_calibration_files
  SOURCES CalibrationFiles.cpp "${THREEDIM_DIR}/CalibrationFiles.cpp"
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_calibration_files)

# Save / Load Float Texture: PFM files and the json sidecar.
score_add_test(test_threedim_float_texture_io
  SOURCES FloatTextureIO.cpp
    "${THREEDIM_DIR}/FloatTextureIO.cpp"
    "${THREEDIM_DIR}/CalibrationFiles.cpp"
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_float_texture_io)

# Multi-projector blend and black-level maps on simulated walls and a CAVE.
score_add_test(test_threedim_projector_blend
  SOURCES ProjectorBlend.cpp
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_projector_blend)

# Projector Blend Maps as a process: loads calibrations, writes alpha and beta.
score_add_test(test_threedim_projector_blend_process
  SOURCES ProjectorBlendProcess.cpp
    "${THREEDIM_DIR}/ProjectorBlend.cpp"
    "${THREEDIM_DIR}/CalibrationFiles.cpp"
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_projector_blend_process)

# Register Calibrations: the transform between two camera frames.
score_add_test(test_threedim_calibration_registration
  SOURCES CalibrationRegistration.cpp
    "${THREEDIM_DIR}/CalibrationRegistration.cpp"
    "${THREEDIM_DIR}/CalibrationFiles.cpp"
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_calibration_registration)

# Manual Projector Calibration: DLT + LM and EPnP from hand-picked pairs.
score_add_test(test_threedim_manual_projector_calibration
  SOURCES ManualProjectorCalibration.cpp
    "${THREEDIM_DIR}/ManualProjectorCalibration.cpp"
    "${THREEDIM_DIR}/CalibrationFiles.cpp"
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_manual_projector_calibration)

# The calibration wizard's plan: canvas layout, names, output stage bypass.
score_add_test(test_threedim_calibration_plan
  SOURCES CalibrationPlan.cpp
    "${THREEDIM_DIR}/CalibrationPlan.cpp"
    "${THREEDIM_DIR}/CalibrationFiles.cpp"
    "${THREEDIM_DIR}/StructuredLight.cpp"
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_calibration_plan)

# Projector to Viewer Frustum: cached calibration, OpenGL matrices a Camera
# reads; Viewer From Pose's 1 euro filter on every tick.
score_add_test(test_threedim_viewer_frustum
  SOURCES ViewerFrustum.cpp
    "${THREEDIM_DIR}/ViewerFrustum.cpp"
    "${THREEDIM_DIR}/CalibrationFiles.cpp"
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_viewer_frustum)

# LED walls and LED discovery by binary blinking.
score_add_test(test_threedim_led_mapping
  SOURCES LedMapping.cpp
    "${THREEDIM_DIR}/LedWall.cpp"
    "${THREEDIM_DIR}/LedDiscovery.cpp"
    "${THREEDIM_DIR}/PatternCapture.cpp"
    "${THREEDIM_DIR}/CalibrationFiles.cpp"
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_led_mapping)



# Gray code + phase shift decoding: frame order, missing frames, stripe edges,
# clipped pixels.
score_add_test(test_threedim_structured_light_decoder
  SOURCES StructuredLightDecoder.cpp "${THREEDIM_DIR}/StructuredLight.cpp"
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_structured_light_decoder)

# The capture of one shown pattern: settle, average, timeout, frozen camera.
score_add_test(test_threedim_pattern_capture
  SOURCES PatternCapture.cpp "${THREEDIM_DIR}/PatternCapture.cpp"
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_pattern_capture)


# StructuredLightSession on a simulated bench: several projectors, camera
# latency, dropped, frozen and missing frames, gamma, clipping, files.
score_add_test(test_threedim_structured_light_session
  SOURCES StructuredLightSession.cpp
    "${THREEDIM_DIR}/StructuredLight.cpp"
    "${THREEDIM_DIR}/StructuredLightCore.cpp"
    "${THREEDIM_DIR}/StructuredLightPhotometric.cpp"
    "${THREEDIM_DIR}/StructuredLightSession.cpp"
    "${THREEDIM_DIR}/PatternCapture.cpp"
    "${THREEDIM_DIR}/CalibrationFiles.cpp"
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_structured_light_session)

# Structured light photometric phases on a simulated bench: camera response,
# projector response, compensation, colour mixing, a rejected camera response.
score_add_test(test_threedim_structured_light_photometric
  SOURCES StructuredLightPhotometric.cpp
    "${THREEDIM_DIR}/StructuredLight.cpp"
    "${THREEDIM_DIR}/StructuredLightCore.cpp"
    "${THREEDIM_DIR}/StructuredLightPhotometric.cpp"
    "${THREEDIM_DIR}/StructuredLightSession.cpp"
    "${THREEDIM_DIR}/PatternCapture.cpp"
    "${THREEDIM_DIR}/CalibrationFiles.cpp"
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_structured_light_photometric)

# Structured Light Calibration as a process: depth and viewer cameras, surface
# models, intrinsics modes, the driving renderer, abort and the idle pattern.
score_add_test(test_threedim_structured_light
  SOURCES StructuredLightCalibration.cpp
    "${THREEDIM_DIR}/StructuredLight.cpp"
    "${THREEDIM_DIR}/StructuredLightCore.cpp"
    "${THREEDIM_DIR}/StructuredLightPhotometric.cpp"
    "${THREEDIM_DIR}/StructuredLightSession.cpp"
    "${THREEDIM_DIR}/StructuredLightCalibration.cpp"
    "${THREEDIM_DIR}/PatternCapture.cpp"
    "${THREEDIM_DIR}/CalibrationFiles.cpp"
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_structured_light)

# Phase shift against Gray code on a resolution-limited bench, through the process.
score_add_test(test_threedim_structured_light_phase
  SOURCES StructuredLightPhase.cpp
    "${THREEDIM_DIR}/StructuredLight.cpp"
    "${THREEDIM_DIR}/StructuredLightCore.cpp"
    "${THREEDIM_DIR}/StructuredLightPhotometric.cpp"
    "${THREEDIM_DIR}/StructuredLightSession.cpp"
    "${THREEDIM_DIR}/StructuredLightCalibration.cpp"
    "${THREEDIM_DIR}/PatternCapture.cpp"
    "${THREEDIM_DIR}/CalibrationFiles.cpp"
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_structured_light_phase)

# Two projectors in one run on their own outlets, with the photometric maps.
score_add_test(test_threedim_structured_light_multi
  SOURCES StructuredLightMulti.cpp
    "${THREEDIM_DIR}/StructuredLight.cpp"
    "${THREEDIM_DIR}/StructuredLightCore.cpp"
    "${THREEDIM_DIR}/StructuredLightPhotometric.cpp"
    "${THREEDIM_DIR}/StructuredLightSession.cpp"
    "${THREEDIM_DIR}/StructuredLightCalibration.cpp"
    "${THREEDIM_DIR}/PatternCapture.cpp"
    "${THREEDIM_DIR}/CalibrationFiles.cpp"
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_structured_light_multi)

# Camera response, projector response and radiometric compensation math.
score_add_test(test_threedim_photometric
  SOURCES Photometric.cpp
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_photometric)

# FBX: a non-bone node between two bones is part of the joint chain, so the
# bind pose skins vertices in place.
score_plugin_hidden_sources(_fbx_joint_rest_hidden "${THREEDIM_DIR}/FbxParser.cpp")
score_add_test(test_threedim_fbx_joint_rest
  SOURCES FbxJointRest.cpp ${_fbx_joint_rest_hidden}
  PLUGINS score_plugin_threedim score_plugin_gfx score_plugin_avnd
  LIBS ${_fbx_libs})
threedim_test_includes(test_threedim_fbx_joint_rest)
target_compile_definitions(test_threedim_fbx_joint_rest PRIVATE
  THREEDIM_TEST_DIR="${CMAKE_CURRENT_SOURCE_DIR}")

# Camera Array faces span the cube map face sc / tc axes, the +Y / -Y faces
# included.
score_add_test(test_threedim_camera_array_cube_basis
  SOURCES CameraArrayCubeBasis.cpp
  LIBS ${QT_PREFIX}::Gui)
threedim_test_includes(test_threedim_camera_array_cube_basis)

# merge_scenes carries skeletons, shadow cascades, injected buffers / textures
# and the material variant selection.
score_add_test(test_threedim_scene_merge_skeletons
  SOURCES SceneMergeSkeletons.cpp)
threedim_test_includes(test_threedim_scene_merge_skeletons)

# Calibration maths on hostile input: NaN, invalid fits, oversized LED rasters,
# duplicated XYZ samples, the slope constraint without links.
score_add_test(test_threedim_calibration_math_hardening
  SOURCES CalibrationMathHardening.cpp
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_calibration_math_hardening)

# The pose and projector solvers, registration, plane fits and the off-axis
# frustum against known ground truth.
score_add_test(test_threedim_calibration_solvers
  SOURCES CalibrationSolvers.cpp
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_calibration_solvers)

# Kooima frustum of a CAVE wall, and the viewer frustum of a projector map.
score_add_test(test_threedim_offaxis_frustum
  SOURCES OffAxisFrustum.cpp
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_offaxis_frustum)

# The equirectangular warp a viewer-camera calibration writes per output.
score_add_test(test_threedim_equirect_warp
  SOURCES EquirectWarp.cpp "${THREEDIM_DIR}/EquirectWarp.cpp" "${THREEDIM_DIR}/CalibrationFiles.cpp"
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_equirect_warp)

# Viewer-camera direction maps completed from their flat surfaces (holes,
# noise and the room corner).
score_add_test(test_threedim_plane_completion
  SOURCES PlaneCompletion.cpp "${THREEDIM_DIR}/PlaneCompletion.cpp"
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_plane_completion)

# Room geometry for the calibration tool: a measured box or a mesh, and the
# viewer-camera directions cast into it.
score_add_test(test_threedim_room_geometry
  SOURCES RoomGeometry.cpp "${THREEDIM_DIR}/RoomGeometry.cpp" "${THREEDIM_DIR}/TinyObj.cpp"
  PLUGINS score_plugin_gfx
  LIBS threedim_test_mikktspace)
threedim_test_includes(test_threedim_room_geometry)
target_link_libraries(test_threedim_room_geometry PRIVATE miniply)

# Camera lens models of the calibration tool, conversion between them and the
# radial distortion found from flat surfaces.
score_add_test(test_threedim_camera_lens
  SOURCES CameraLens.cpp "${THREEDIM_DIR}/LensConversion.cpp" "${THREEDIM_DIR}/PlaneCompletion.cpp"
    "${THREEDIM_DIR}/CalibrationFiles.cpp"
  PLUGINS score_plugin_gfx)
threedim_test_includes(test_threedim_camera_lens)

# What follows a projector calibration capture: results and their display,
# lens, alignment, planes, pose, points and warp maps, stale products, blend.
score_add_test(test_threedim_calibration_post_process
  SOURCES CalibrationPostProcess.cpp
    "${THREEDIM_DIR}/CalibrationPostProcess.cpp"
    "${THREEDIM_DIR}/StructuredLight.cpp"
    "${THREEDIM_DIR}/StructuredLightCore.cpp"
    "${THREEDIM_DIR}/StructuredLightPhotometric.cpp"
    "${THREEDIM_DIR}/CalibrationFiles.cpp"
    "${THREEDIM_DIR}/EquirectWarp.cpp"
    "${THREEDIM_DIR}/PlaneCompletion.cpp"
    "${THREEDIM_DIR}/RoomGeometry.cpp"
    "${THREEDIM_DIR}/TinyObj.cpp"
    "${THREEDIM_DIR}/LensConversion.cpp"
    "${THREEDIM_DIR}/PoseRefinement.cpp"
    "${THREEDIM_DIR}/ProjectorBlend.cpp"
  PLUGINS score_plugin_gfx
  LIBS threedim_test_mikktspace)
threedim_test_includes(test_threedim_calibration_post_process)
target_link_libraries(test_threedim_calibration_post_process PRIVATE miniply)

# The calibration tool's run without a GPU: the simulated bench through a fake
# camera and display; per-output patterns, exposure restored, abort while
# computing, frozen and wrong-size cameras, a camera device created again.
score_add_test(test_threedim_calibration_run
  SOURCES CalibrationRun.cpp
    "${THREEDIM_DIR}/CalibrationRun.cpp"
    "${THREEDIM_DIR}/CalibrationPlan.cpp"
    "${THREEDIM_DIR}/CalibrationPostProcess.cpp"
    "${THREEDIM_DIR}/StructuredLight.cpp"
    "${THREEDIM_DIR}/StructuredLightCore.cpp"
    "${THREEDIM_DIR}/StructuredLightPhotometric.cpp"
    "${THREEDIM_DIR}/StructuredLightSession.cpp"
    "${THREEDIM_DIR}/PatternCapture.cpp"
    "${THREEDIM_DIR}/CalibrationFiles.cpp"
    "${THREEDIM_DIR}/EquirectWarp.cpp"
    "${THREEDIM_DIR}/PlaneCompletion.cpp"
    "${THREEDIM_DIR}/RoomGeometry.cpp"
    "${THREEDIM_DIR}/TinyObj.cpp"
    "${THREEDIM_DIR}/LensConversion.cpp"
    "${THREEDIM_DIR}/PoseRefinement.cpp"
    "${THREEDIM_DIR}/ProjectorBlend.cpp"
  PLUGINS score_plugin_gfx
  LIBS threedim_test_mikktspace)
threedim_test_includes(test_threedim_calibration_run)
target_link_libraries(test_threedim_calibration_run PRIVATE miniply)

# Camera pose in the room found from the outputs' projector consistency.
score_add_test(test_threedim_pose_refinement
  SOURCES PoseRefinement.cpp "${THREEDIM_DIR}/PoseRefinement.cpp" "${THREEDIM_DIR}/RoomGeometry.cpp"
    "${THREEDIM_DIR}/TinyObj.cpp"
  PLUGINS score_plugin_gfx
  LIBS threedim_test_mikktspace)
threedim_test_includes(test_threedim_pose_refinement)
target_link_libraries(test_threedim_pose_refinement PRIVATE miniply)
