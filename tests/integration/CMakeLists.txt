# Integration tests: full headless application + document lifecycle.

# The vendored manual Protocols QML corpus, executed by real Mapper devices
# against independent local socket peers. No user package or network service.
if(TARGET score_plugin_protocols AND TARGET score_plugin_js
   AND TARGET ${QT_PREFIX}::Qml AND TARGET ${QT_PREFIX}::WebSockets)
  foreach(_protocol_suite Tcp Http Datagram)
    string(TOLOWER "${_protocol_suite}" _protocol_name)
    score_add_test(test_integration_mapper_${_protocol_name}
      SOURCES Mapper${_protocol_suite}ProtocolsTest.cpp
      APP
      PLUGINS score_plugin_js score_plugin_protocols score_plugin_deviceexplorer
              score_lib_device
      LIBS ossia ${QT_PREFIX}::Qml ${QT_PREFIX}::WebSockets)
    target_include_directories(test_integration_mapper_${_protocol_name} PRIVATE
      "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-js"
      "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-protocols")
    target_compile_definitions(test_integration_mapper_${_protocol_name} PRIVATE
      "SCORE_TEST_QML_PROTOCOL_DIR=\"${SCORE_ROOT_SOURCE_DIR}/tests/testdata/protocols-qml\"")
    set_tests_properties(test_integration_mapper_${_protocol_name} PROPERTIES
      TIMEOUT 180 LABELS "integration;mapper;network")
  endforeach()

  score_add_test(test_integration_mapper_cross_device_teardown
    SOURCES MapperCrossDeviceTeardownTest.cpp
    APP
    PLUGINS score_plugin_js score_plugin_protocols score_plugin_deviceexplorer
            score_lib_device
    LIBS ossia ${QT_PREFIX}::Qml)
  target_include_directories(test_integration_mapper_cross_device_teardown PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-js"
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-protocols")
  target_compile_definitions(test_integration_mapper_cross_device_teardown PRIVATE
    "SCORE_TEST_QML_PROTOCOL_DIR=\"${SCORE_ROOT_SOURCE_DIR}/tests/testdata/protocols-qml\"")
  set_tests_properties(test_integration_mapper_cross_device_teardown PROPERTIES
    TIMEOUT 180 LABELS "integration;mapper")

  score_add_test(test_integration_mapper_values
    SOURCES MapperValuesTest.cpp
    APP
    PLUGINS score_plugin_js score_plugin_protocols score_plugin_deviceexplorer
            score_lib_device
    LIBS ossia ${QT_PREFIX}::Qml)
  target_include_directories(test_integration_mapper_values PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-js"
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-protocols")
  target_compile_definitions(test_integration_mapper_values PRIVATE
    "SCORE_TEST_QML_PROTOCOL_DIR=\"${SCORE_ROOT_SOURCE_DIR}/tests/testdata/protocols-qml\"")
  set_tests_properties(test_integration_mapper_values PROPERTIES
    TIMEOUT 120 LABELS "integration;mapper")
endif()

# Every shell harness below spawns the real score binary and maps real windows.
# Put them behind the same private X server score_add_test(GUI) uses, so they do
# not land on the developer's session. Empty when SCORE_TESTS_XVFB is off.
score_test_display_wrapper(_display_wrapper)

# ossia-score loads libclang from the SDK at runtime and the dev build carries
# no RPATH to it, so a test that launches the binary must say where it lives.
# Derived from LLVM_DIR rather than written out: the SDK is not always in /opt.
if(NOT DEFINED SCORE_TEST_RUNTIME_LIBDIR)
  set(SCORE_TEST_RUNTIME_LIBDIR "")
  if(LLVM_DIR)
    get_filename_component(SCORE_TEST_RUNTIME_LIBDIR "${LLVM_DIR}/../.." ABSOLUTE)
  endif()
endif()
if(SCORE_TEST_RUNTIME_LIBDIR AND NOT WIN32)
  if(APPLE)
    # ossia-score refuses to start with DYLD_LIBRARY_PATH set (ensureDyldPath
    # in main.cpp, #1711). The fallback path is only searched for what the
    # binary's own load commands do not find, so it cannot shadow the system
    # libraries the way DYLD_LIBRARY_PATH does. Setting it replaces dyld's
    # default fallback, hence /usr/local/lib and /usr/lib after it.
    set(_score_libpath_mod "DYLD_FALLBACK_LIBRARY_PATH=path_list_append:${SCORE_TEST_RUNTIME_LIBDIR}:/usr/local/lib:/usr/lib")
  else()
    set(_score_libpath_mod "LD_LIBRARY_PATH=path_list_prepend:${SCORE_TEST_RUNTIME_LIBDIR}")
  endif()
else()
  set(_score_libpath_mod "")
endif()

# Tests that launch the score binary themselves (QProcess or a script) need the
# same library path in their environment. They are labelled "media" like the
# other tests that run the real application, which developer machines leave
# out (ctest -LE "gpu|media|hardware").
function(score_test_app_libpath)
  foreach(_t ${ARGN})
    if(TEST ${_t})
      set_property(TEST ${_t} APPEND PROPERTY LABELS media)
      if(_score_libpath_mod)
        set_property(TEST ${_t} APPEND PROPERTY ENVIRONMENT_MODIFICATION "${_score_libpath_mod}")
      endif()
    endif()
  endforeach()
endfunction()

# SCORE_HAS_SHELL_HARNESS is set once in cmake/ScoreTests.cmake so that
# tests/hardware sees the same value.
# These run from the build root so the dynamic plugins in <build>/plugins are
# discovered at runtime (handled by score_add_test ... APP).

score_add_test(test_integration_document
  SOURCES DocumentLifecycleTest.cpp
  APP)

score_add_test(test_integration_roundtrip
  SOURCES DocumentRoundtripTest.cpp
  APP)

# Skin files carry fonts as well as colours. Needs the GUI stack: the fonts
# come from the application's Qt resources, and QFontDatabase needs a GUI app.
score_add_test(test_integration_skin_fonts
  SOURCES SkinFontsTest.cpp
  GUI
  PLUGINS score_plugin_scenario)

score_add_test(test_integration_default_skin_fonts
  SOURCES DefaultSkinFontsTest.cpp
  GUI
  PLUGINS score_plugin_scenario)

score_add_test(test_integration_skin_editor
  SOURCES SkinEditorTest.cpp
  GUI
  PLUGINS score_plugin_scenario)

score_add_test(test_integration_validation_palette
  SOURCES ValidationPaletteTest.cpp
  GUI
  PLUGINS score_plugin_scenario)

score_add_test(test_integration_interval_header_skin
  SOURCES IntervalHeaderSkinTest.cpp
  GUI
  PLUGINS score_plugin_scenario)

score_add_test(test_integration_pixmaps_skin
  SOURCES PixmapsSkinTest.cpp
  GUI
  PLUGINS score_plugin_scenario)

# Every cursor score shows is its own: no standard shape reaches the platform,
# from score's code or from Qt's widgets, the main window, the settings, the
# menus, drag and drop, QML and a zoom changed live included.
score_add_test(test_integration_cursor_theme_audit
  SOURCES CursorThemeAuditTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process)
if(TARGET ${QT_PREFIX}::Quick)
  target_link_libraries(test_integration_cursor_theme_audit PRIVATE ${QT_PREFIX}::Quick)
  target_compile_definitions(test_integration_cursor_theme_audit PRIVATE
    SCORE_CURSOR_TEST_HAS_QUICK=1)
endif()
if(APPLE)
  # What AppKit shows, read back.
  target_sources(test_integration_cursor_theme_audit PRIVATE CursorThemeAuditMac.mm)
  find_library(_cursor_test_appkit AppKit)
  target_link_libraries(test_integration_cursor_theme_audit PRIVATE ${_cursor_test_appkit})
  target_compile_definitions(test_integration_cursor_theme_audit PRIVATE
    SCORE_CURSOR_TEST_MAC=1)
endif()

score_add_test(test_integration_skin_palette
  SOURCES SkinPaletteTest.cpp
  GUI
  PLUGINS score_plugin_scenario)


# GUI so that the test gets its own X server: it maps a window and cycles every
# top-level one. The score_test fixture still runs it on the offscreen platform,
# which is enough -- the assertions are on devicePixelRatio, which the offscreen
# plugin reports like any other.
score_add_test(test_integration_graphical_zoom
  SOURCES GraphicalZoomTest.cpp
  GUI
  PLUGINS score_plugin_scenario)

# A process whose factory is not installed should be kept on load, with its
# ports and cables, and saved back unchanged. The loader still drops it
# (ProcessFactory::loadMissing returns nullptr), so the test is [!shouldfail]
# and listed in ScoreExpectedRedGuard.cmake until PR #2179 lands. It asserts on
# the content that came back, since "the document opened" cannot see a loss.
score_add_test(test_integration_missing_process_roundtrip
  SOURCES MissingProcessRoundtripTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_plugin_automation score_plugin_mapping score_lib_process)

# An avnd raw-file port pointed at a path that does not exist must be
# reported -- otherwise nothing is emitted anywhere: no load, no callback, no
# message. The diagnostic lives in oscr::loadRawfile because that is the only
# layer that sees the failure; the object's process() is never reached. Needs
# media (AudioDecoder, pulled in by Crousti/File.hpp) and avnd.
if(TARGET score_plugin_media AND TARGET score_plugin_avnd)
  score_add_test(test_integration_avnd_file_port_diagnostic
    SOURCES AvndFilePortDiagnostic.cpp
    GUI
    PLUGINS score_plugin_scenario score_plugin_media score_plugin_avnd score_lib_process)
endif()

# The Audio recorder's writer: silence before the first audio, channel count
# fixed for the take, a finished WAV header.
if(TARGET score_plugin_avnd)
  score_add_test(test_integration_audio_recorder
    SOURCES AudioRecorderTest.cpp
    GUI
    PLUGINS score_plugin_scenario score_plugin_avnd score_lib_process)
endif()

# The avendish object contract plug-in addons rely on: worker-thread jobs and
# callback outlets, and a buffer outlet whose payload is resized every tick,
# across destroy/recreate.
if(TARGET score_plugin_avnd)
  score_add_test(test_integration_avnd_worker_lifecycle
    SOURCES AvndWorkerLifecycleTest.cpp
    GUI
    PLUGINS score_plugin_avnd score_plugin_scenario score_lib_process)
  set_tests_properties(test_integration_avnd_worker_lifecycle PROPERTIES
    TIMEOUT 180 LABELS "integration;usecase")
  # Observing a resized buffer outlet through the real Crousti path needs the
  # gfx render headers, the same way tests/gfx does for test_gfx_crousti_cpu_nodes.
  if(TARGET score_plugin_gfx)
    target_link_libraries(test_integration_avnd_worker_lifecycle PRIVATE
      score_plugin_gfx ${QT_PREFIX}::Gui)
    target_include_directories(test_integration_avnd_worker_lifecycle SYSTEM PRIVATE
      "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-gfx"
      "${SCORE_ROOT_BINARY_DIR}/src/plugins/score-plugin-gfx")
    target_compile_definitions(test_integration_avnd_worker_lifecycle PRIVATE
      GFX_TEST_CORPUS_DIR="${SCORE_ROOT_SOURCE_DIR}/tests/gfx/corpus")
  endif()
endif()

score_add_test(test_integration_scenario_undo
  SOURCES ScenarioUndoTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process)

score_add_test(test_integration_object_panel
  SOURCES ObjectPanelTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process)

score_add_test(test_integration_interval_mute_solo
  SOURCES IntervalMuteSoloTest.cpp
  GUI
  PLUGINS score_plugin_nodal score_plugin_scenario score_lib_process)

score_add_test(test_integration_scenario_roundtrip
  SOURCES ScenarioContentRoundtripTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process)

# What a script edits while another edit is applied is undone with it.
score_add_test(test_integration_nested_edit_undo
  SOURCES NestedEditUndoTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_js)

# The File > Project files submenu: present, placed, and unambiguous.
score_add_test(test_integration_project_files_menu
  SOURCES ProjectFilesMenuTest.cpp
  GUI
  PLUGINS score_lib_process)

# Project consolidation end to end: collect a document's media into its own
# folder and repoint it. GUI because adding a process to an interval goes
# through the document presenter.
if(TARGET score_plugin_media)
  score_add_test(test_integration_consolidation
    SOURCES ProjectConsolidationTest.cpp
    GUI
    PLUGINS score_plugin_scenario score_plugin_media score_lib_process)

  # Finding, and re-finding, the media a document points at.
  score_add_test(test_integration_missing_files
    SOURCES MissingFilesTest.cpp
    GUI
    PLUGINS score_plugin_scenario score_plugin_media score_lib_process)

  # Trimming is the one operation here that can destroy audio: it runs with
  # the filesystem read-only outside /tmp so a regression cannot reach any
  # real file. See tests/tools/sandboxed-test.sh.
  score_add_test(test_integration_media_trim
    SOURCES MediaTrimTest.cpp
    GUI
    SANDBOXED
    PLUGINS score_plugin_scenario score_plugin_media score_lib_process)

  # Scrolling a sound layer must keep a waveform under the viewport: the image
  # covers only the span it was asked for, so every way the view can move has
  # to end in a new request.
  score_add_test(test_integration_waveform_scroll
    SOURCES WaveformScrollTest.cpp
    GUI
    PLUGINS score_plugin_scenario score_plugin_media score_lib_process)

  # Clearing leftovers out of the project folder. Deletes files, so sandboxed.
  score_add_test(test_integration_unused_files
    SOURCES UnusedFilesTest.cpp
    GUI
    SANDBOXED
    PLUGINS score_plugin_scenario score_plugin_media score_lib_process)

  # Packing a whole project into a single zip.
  score_add_test(test_integration_project_archive
    SOURCES ProjectArchiveTest.cpp
    GUI
    PLUGINS score_plugin_scenario score_plugin_media score_lib_process)
endif()

score_add_test(test_integration_js_process
  SOURCES JsProcessTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_js)

score_add_test(test_integration_js_document_close
  SOURCES JsDocumentCloseTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_js score_plugin_engine)

score_add_test(test_integration_js_library_script_saving
  SOURCES JsLibraryScriptSavingTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_js)

# The order of the edits of a macro in the history, and saving meanwhile.
score_add_test(test_integration_js_macro_integrity
  SOURCES JsMacroIntegrityTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_js)

# A Faust import folder is saved <LIBRARY>: / <PROJECT>:-relative.
score_add_test(test_integration_faust_library_path_saving
  SOURCES FaustLibraryPathSavingTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process)

score_add_test(test_integration_js_script_file_reload
  SOURCES JsScriptFileReloadTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_js)

score_add_test(test_integration_js_script_out_of_date
  SOURCES JsScriptOutOfDateTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_js)

if(TARGET Qt6::Canvas2DPrivate)
  score_add_test(test_integration_canvas_painting
    SOURCES CanvasPaintingTest.cpp
    GUI
    PLUGINS score_plugin_js score_plugin_library score_plugin_inspector)
  score_add_test(test_integration_painter_state
    SOURCES PainterStateTest.cpp
    GUI
    PLUGINS score_plugin_js score_plugin_library score_plugin_inspector score_plugin_scenario score_lib_process)
endif()

# Script editors and custom UIs of processes: placements, moves, closing paths,
# the chromeless editor over the document's background, the navigation bar.
score_add_test(test_integration_process_ui_placement
  SOURCES ProcessUIPlacementTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_js)
# Process UIs are QQuickWindows: with GraphicsApi=Vulkan they pick Vulkan,
# which cannot present on Xvfb (no DRI3) and qFatal()s. Force GL.
set_property(TEST test_integration_process_ui_placement APPEND PROPERTY
  ENVIRONMENT_MODIFICATION "QSG_RHI_BACKEND=set:opengl")

# A process alone in the main view: the full views of processes with and
# without a time axis, hosted processes, the pattern editor.
score_add_test(test_integration_process_full_view
  SOURCES ProcessFullViewTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_js score_plugin_automation
          score_plugin_midi score_plugin_library)
target_link_libraries(test_integration_process_full_view PRIVATE ${QT_PREFIX}::GuiPrivate)
if(TARGET score_plugin_nodal AND TARGET score_plugin_fx)
  target_link_libraries(
    test_integration_process_full_view PRIVATE score_plugin_nodal score_plugin_fx)
  target_compile_definitions(
    test_integration_process_full_view PRIVATE SCORE_TEST_HAS_FX)
endif()
if(TARGET score_plugin_clips)
  target_link_libraries(test_integration_process_full_view PRIVATE score_plugin_clips)
  target_compile_definitions(
    test_integration_process_full_view PRIVATE SCORE_TEST_HAS_CLIPS)
endif()

set(_effect_sequencer_plugins)
if(TARGET score_plugin_faust)
  set(_effect_sequencer_plugins score_plugin_faust)
endif()
if(TARGET score_plugin_gfx)
  list(APPEND _effect_sequencer_plugins score_plugin_gfx)
endif()
score_add_test(test_integration_effect_sequencer_editor
  SOURCES EffectSequencerEditorTest.cpp
  GUI
  PLUGINS score_plugin_nodal score_plugin_scenario score_plugin_engine score_plugin_fx
          score_plugin_avnd score_plugin_library score_lib_process
          ${_effect_sequencer_plugins})
if(TARGET score_plugin_midi)
  score_add_test(test_integration_grid_delete
    SOURCES GridDeleteTest.cpp
    GUI
    PLUGINS score_plugin_nodal score_plugin_midi score_plugin_scenario score_lib_process)
endif()
if(TARGET score_plugin_js AND TARGET score_plugin_media)
  score_add_test(test_integration_note_rack_editor
    SOURCES NoteRackEditorTest.cpp
    GUI
    PLUGINS score_plugin_nodal score_plugin_scenario score_plugin_engine score_plugin_js
            score_plugin_media score_plugin_library score_lib_process)
endif()

set(_js_definitions)
if(TARGET score_plugin_js)
  get_target_property(_js_definitions score_plugin_js COMPILE_DEFINITIONS)
endif()
if("SCORE_HAS_GPU_JS" IN_LIST _js_definitions)
  score_add_test(test_integration_texture_preview
    SOURCES TexturePreviewTest.cpp
    GUI
    PLUGINS score_plugin_scenario score_lib_process score_plugin_js
            score_plugin_gfx score_plugin_engine score_plugin_transport)
  if(TARGET score_plugin_clips)
    target_link_libraries(test_integration_texture_preview PRIVATE score_plugin_clips)
    target_compile_definitions(test_integration_texture_preview PRIVATE SCORE_TEST_HAS_CLIPS)
  endif()
  score_add_test(test_integration_gpu_javascript
    SOURCES GpuJavascriptTest.cpp
    GUI
    PLUGINS score_plugin_scenario score_lib_process score_plugin_js
            score_plugin_gfx score_plugin_engine)
  # The 2D half of the preview row-order contract (the 3D half is
  # tests/gfx/GfxPreviewSourceItemOrientation.cpp). QSGRhiSupport latches
  # QSG_RHI_BACKEND once per process, so the backend cannot be a GENERATE:
  # one ctest entry per backend over the same binary. Unlike
  # test_integration_process_ui_placement this one never shows its window --
  # QQuickWindow::grabWindow() renders an invisible window offscreen -- so
  # Vulkan is fine on Xvfb, which has no DRI3 and could not present.
  score_add_test(test_integration_texture_source_orientation_gl
    SOURCES TextureSourceOrientationTest.cpp
    GUI
    PLUGINS score_plugin_scenario score_lib_process score_plugin_js
            score_plugin_gfx score_plugin_engine)
  set_property(TEST test_integration_texture_source_orientation_gl APPEND PROPERTY
    ENVIRONMENT_MODIFICATION "QSG_RHI_BACKEND=set:opengl")
  score_test_display_wrapper(_texture_orientation_display_wrapper)
  add_test(NAME test_integration_texture_source_orientation_vk
    COMMAND ${_texture_orientation_display_wrapper}
            "$<TARGET_FILE:test_integration_texture_source_orientation_gl>")
  set_property(TEST test_integration_texture_source_orientation_vk APPEND PROPERTY
    ENVIRONMENT_MODIFICATION ${SCORE_TEST_ENVIRONMENT} "QSG_RHI_BACKEND=set:vulkan")
  set_tests_properties(test_integration_texture_source_orientation_vk PROPERTIES
    WORKING_DIRECTORY "${SCORE_ROOT_BINARY_DIR}"
    ENVIRONMENT "SCORE_AUDIO_BACKEND=dummy;SCORE_DISABLE_AUDIOPLUGINS=1"
    LABELS "gui"
    SKIP_RETURN_CODE 4)
endif()

# Sweeps every Javascript preset in the user library through the real QML
# engine: parses it, ticks it, and checks it never throws or emits a NaN.
# Skips itself when the user library is not installed.
score_add_test(test_integration_js_presets
  SOURCES JsPresetsTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_js score_plugin_library)

# The preset of a Javascript process: controls and script state together.
score_add_test(test_integration_js_process_preset
  SOURCES JsProcessPresetTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_js)

# A Javascript process hosting other processes: commands, saving, presets,
# execution.
score_add_test(test_integration_js_process_host
  SOURCES JsProcessHostTest.cpp
  GUI
  PLUGINS score_plugin_engine score_plugin_scenario score_lib_process score_plugin_js score_plugin_nodal)
if(TARGET score_plugin_gfx)
  target_link_libraries(test_integration_js_process_host PRIVATE score_plugin_gfx)
endif()

# How long a video process says its file plays, read off the GUI thread.
if(TARGET score_plugin_gfx)
  score_add_test(test_integration_video_content_duration
    SOURCES VideoContentDurationTest.cpp
    GUI
    PLUGINS score_plugin_gfx score_plugin_media score_plugin_scenario score_lib_process)
endif()

# The bypass and the mute of a process, as used: buttons, old documents, a
# Nodal process with its content.
score_add_test(test_integration_process_bypass
  SOURCES ProcessBypassTest.cpp
  GUI
  PLUGINS score_plugin_engine score_plugin_scenario score_lib_process score_plugin_nodal
          score_plugin_media score_plugin_fx)

# The icons of the headers of nodes and slots, as they are painted
if(TARGET score_plugin_nodal)
  score_add_test(test_integration_header_icons
    SOURCES HeaderIconsTest.cpp
    GUI
    PLUGINS score_plugin_engine score_plugin_scenario score_lib_process score_plugin_nodal
            score_plugin_js score_plugin_automation)
  if(TARGET score_plugin_clips)
    target_link_libraries(test_integration_header_icons PRIVATE score_plugin_clips)
    target_compile_definitions(test_integration_header_icons PRIVATE SCORE_TEST_HAS_CLIPS)
  endif()
endif()

# Bypass and mute for every pair of types of ports, wherever a process plays,
# then for every process there is.
if(TARGET score_plugin_clips AND TARGET score_plugin_nodal AND TARGET score_plugin_gfx)
  score_add_test(test_integration_bypass_ports
    SOURCES BypassPortsTest.cpp
    APP
    PLUGINS score_plugin_engine score_plugin_scenario score_lib_process score_plugin_js
            score_plugin_nodal score_plugin_clips score_plugin_gfx)
  foreach(_part RANGE 0 3)
    score_add_test(test_integration_bypass_sweep_${_part}
      SOURCES BypassSweepTest.cpp
      APP
      PLUGINS score_plugin_engine score_plugin_scenario score_lib_process score_plugin_js
              score_plugin_nodal score_plugin_clips score_plugin_gfx)
    target_compile_definitions(
      test_integration_bypass_sweep_${_part} PRIVATE SCORE_TEST_PART=${_part})
  endforeach()

  # What a launcher sends, against the tracks that record it.
  score_add_test(test_integration_launcher_routing
    SOURCES LauncherRoutingTest.cpp
    APP
    PLUGINS score_plugin_engine score_plugin_scenario score_lib_process score_plugin_nodal
            score_plugin_clips score_plugin_gfx score_plugin_dataflow)
endif()

# Editing what a process hosts: removal with and without relinking, copy and
# paste of a host and of its children, script edits and presets, and the
# cables of the children through each.
if(TARGET score_plugin_nodal)
  score_add_test(test_integration_js_process_host_editing
    SOURCES JsProcessHostEditingTest.cpp
    GUI
    PLUGINS score_plugin_engine score_plugin_scenario score_lib_process score_plugin_js
            score_plugin_nodal)
endif()

# The CPU executor of the Javascript process (JS::js_node), driven port by port
# and tick by tick: audio in and out asserted by sample value, value messages
# with their timestamps, MIDI, buffer-size and channel-count changes, a
# throwing tick, an unparseable script, live script replacement and
# determinism. JsPresetsTest above never touches the node itself.
score_add_test(test_integration_js_cpu_node
  SOURCES JsCpuNodeTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_js score_plugin_library)

# AudioOutlet::setChannel validates its argument: handed something that is not
# an array it must not convert a NaN to int and hand the result to
# QVector::resize(), which aborts the process -- reachable from user content,
# since a JS script arrives in a .score like anything else. The case runs to the
# end and exits 0.
#
# It keeps its own executable and its SIGABRT handler: they are what make the
# case report properly if the validation regresses -- ctest reports a signal
# death as "Subprocess aborted" without inverting it, and Catch2's
# [!shouldfail] never gets to report at all. Do not register a WILL_FAIL here;
# the test passes, and a green test is what we want.
score_add_test(test_integration_js_setchannel
  SOURCES JsSetChannelTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_js score_plugin_library)

# The custom-UI half of the Javascript process: a UI script that loads, one
# that does not parse, one whose root is not a ScriptUI, one that imports a
# module that does not exist, no UI at all, and repeated show/hide.
score_add_test(test_integration_js_process_ui
  SOURCES JsProcessUiTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_js score_plugin_library)

# Clicking a process's script button selects the process.
score_add_test(test_integration_script_button_select
  SOURCES ScriptButtonSelectTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_js score_plugin_library)

# JS::ProcessModel::rootPath() must not cache the Library settings in a static:
# a second application in the same process would read freed settings. Own
# executable, since a regression aborts.
score_add_test(test_integration_js_rootpath_static
  SOURCES JsRootPathStaticTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_js score_plugin_library)

# Opening a Javascript process UI emits externalUIVisible(true), so the
# controls that opened it show the open state.
score_add_test(test_integration_js_external_ui_visible
  SOURCES JsExternalUiVisibleTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_js score_plugin_library)

# Which executor a Javascript process gets is decided by the ports its script
# declares (isGpu()): the texture ports must reach the model as Gfx ports and
# editing the script must re-route the process in place. The GPU node's own
# rendering is not covered here.
score_add_test(test_integration_js_gpu_process
  SOURCES JsGpuProcessTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_js score_plugin_library)
if(TARGET score_plugin_gfx)
  target_link_libraries(test_integration_js_gpu_process PRIVATE score_plugin_gfx)
endif()

score_add_test(test_integration_scenario_rename
  SOURCES ScenarioRenameTest.cpp
  APP
  PLUGINS score_plugin_scenario score_lib_process)

# How a node displays a process with far more controls than fits on screen.
score_add_test(test_integration_nodal_controls
  SOURCES NodalControlsTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process)

if(TARGET score_plugin_fx)
  # Inspector widgets make no command for a value they are shown: one user
  # action, one undo step.
  score_add_test(test_integration_inspector_widget_commands
    SOURCES InspectorWidgetCommandsTest.cpp
    APP
    PLUGINS score_plugin_fx score_plugin_avnd score_plugin_automation score_plugin_mapping score_plugin_media score_plugin_curve score_plugin_scenario score_lib_process)

  # A document closed while one of its processes is selected: the inspector
  # shows nothing of that process once the model is destroyed.
  score_add_test(test_integration_inspector_document_close
    SOURCES InspectorDocumentCloseTest.cpp
    GUI
    PLUGINS score_plugin_fx score_plugin_avnd score_plugin_scenario score_lib_process)

  # The fields and buttons of the inspectors follow the score, act on what they
  # show, and make no undo step for a value left as it was.
  set(_inspector_edits_plugins
    score_plugin_automation score_plugin_mapping score_plugin_curve score_plugin_inspector
    score_plugin_scenario
    score_lib_process score_lib_inspector)
  if(TARGET score_plugin_media)
    list(APPEND _inspector_edits_plugins score_plugin_media)
  endif()
  if(TARGET score_plugin_pd)
    list(APPEND _inspector_edits_plugins score_plugin_pd)
  endif()
  if(TARGET score_plugin_gfx)
    list(APPEND _inspector_edits_plugins score_plugin_gfx)
  endif()
  score_add_test(test_integration_inspector_edits
    SOURCES InspectorEditsTest.cpp
    GUI
    PLUGINS ${_inspector_edits_plugins})
  if(TARGET score_plugin_gfx)
    target_compile_definitions(test_integration_inspector_edits PRIVATE
      SCORE_TEST_HAS_GFX=1)
  endif()

  # The speed of an interval: played with, not edited.
  score_add_test(test_integration_interval_speed
    SOURCES IntervalSpeedTest.cpp
    GUI
    PLUGINS score_plugin_scenario score_lib_process)

  # The expression of the Expression processes takes the width of its node.
  score_add_test(test_integration_expression_editor_width
    SOURCES ExpressionEditorWidthTest.cpp
    APP
    PLUGINS score_plugin_fx score_plugin_avnd score_plugin_dataflow score_plugin_scenario score_lib_process)
endif()

if(TARGET score_plugin_audio)
  # The device's rate is used for the session; only a chosen one is saved.
  score_add_test(test_integration_audio_rate_policy
    SOURCES AudioRatePolicyTest.cpp
    APP
    PLUGINS score_plugin_audio score_plugin_engine)
endif()

if(TARGET score_plugin_clap)
  # A CLAP instrument that writes its process calls to its output.
  add_library(clap_block_recorder MODULE clap-block-recorder/BlockRecorder.cpp)
  target_include_directories(clap_block_recorder PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/clap/include")
  set_target_properties(clap_block_recorder PROPERTIES PREFIX "" SUFFIX ".clap")

  # A tick longer than a CLAP plug-in's activated block size reaches it in
  # blocks, each with the notes dated in it.
  score_add_test(test_integration_clap_tick_blocks
    SOURCES ClapTickBlocksTest.cpp
    APP
    PLUGINS score_plugin_clap score_plugin_engine score_plugin_scenario score_lib_process)
  add_dependencies(test_integration_clap_tick_blocks clap_block_recorder)
  target_compile_definitions(test_integration_clap_tick_blocks PRIVATE
    CLAP_BLOCK_RECORDER_PATH="$<TARGET_FILE:clap_block_recorder>")

  # A CLAP entry is initialised with its library's path, its bundle's on
  # macOS.
  add_library(clap_init_path MODULE clap-init-path/InitPath.cpp)
  target_include_directories(clap_init_path PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/clap/include")
  if(APPLE)
    set_target_properties(clap_init_path PROPERTIES BUNDLE TRUE BUNDLE_EXTENSION clap)
    set(_clap_init_path_expected "$<TARGET_BUNDLE_DIR:clap_init_path>")
  else()
    set_target_properties(clap_init_path PROPERTIES PREFIX "" SUFFIX ".clap")
    set(_clap_init_path_expected "$<TARGET_FILE:clap_init_path>")
  endif()
  if(NOT WIN32)
    score_add_test(test_integration_clap_entry_path
      SOURCES ClapEntryPathTest.cpp
      APP
      PLUGINS score_plugin_clap score_plugin_scenario score_lib_process
      LIBS ${CMAKE_DL_LIBS})
    add_dependencies(test_integration_clap_entry_path clap_init_path)
    target_compile_definitions(test_integration_clap_entry_path PRIVATE
      CLAP_INIT_PATH_BINARY="$<TARGET_FILE:clap_init_path>"
      CLAP_INIT_PATH_EXPECTED="${_clap_init_path_expected}")
  endif()

  # On macOS a CLAP library is never unloaded: Cocoa outlives the plug-ins
  # that showed an editor.
  if(APPLE)
    score_add_test(test_integration_clap_library_lifetime
      SOURCES ClapLibraryLifetimeTest.cpp
      APP
      PLUGINS score_plugin_clap score_plugin_scenario score_lib_process
      LIBS ${CMAKE_DL_LIBS})
    add_dependencies(test_integration_clap_library_lifetime clap_block_recorder)
    target_compile_definitions(test_integration_clap_library_lifetime PRIVATE
      CLAP_BLOCK_RECORDER_PATH="$<TARGET_FILE:clap_block_recorder>")
  endif()

  # A CLAP process names its plug-in, so that its presets recreate it and are
  # only listed for it.
  score_add_test(test_integration_clap_preset_effect
    SOURCES ClapPresetEffectTest.cpp
    GUI
    PLUGINS score_plugin_clap score_plugin_scenario score_lib_process)

  # A mono CLAP effect that counts what its host does wrong; its gain is its
  # second parameter, after a read-only one.
  add_library(clap_mono_gain MODULE clap-mono-gain/MonoGain.cpp)
  target_include_directories(clap_mono_gain PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/clap/include")
  set_target_properties(clap_mono_gain PROPERTIES PREFIX "" SUFFIX ".clap")
  # The same, whose entry gives its plug-in factory for any factory id
  add_library(clap_mono_gain_any_factory MODULE clap-mono-gain/MonoGain.cpp)
  target_include_directories(clap_mono_gain_any_factory PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/clap/include")
  target_compile_definitions(clap_mono_gain_any_factory PRIVATE CLAP_MONO_GAIN_ANY_FACTORY)
  set_target_properties(clap_mono_gain_any_factory PROPERTIES PREFIX "" SUFFIX ".clap")

  # Controls reach the parameter they show, as values; each instance of a
  # mono plug-in gets parameters of its own, without main-thread calls from
  # the audio thread.
  if(NOT WIN32)
    score_add_test(test_integration_clap_host_rules
      SOURCES ClapHostRulesTest.cpp
      APP
      PLUGINS score_plugin_clap score_plugin_engine score_plugin_scenario score_lib_process
      LIBS ${CMAKE_DL_LIBS})
    add_dependencies(test_integration_clap_host_rules clap_mono_gain clap_mono_gain_any_factory)
    target_include_directories(test_integration_clap_host_rules PRIVATE
      "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-clap"
      "${SCORE_ROOT_SOURCE_DIR}/3rdparty/clap/include")
    target_compile_definitions(test_integration_clap_host_rules PRIVATE
      CLAP_MONO_GAIN_PATH="$<TARGET_FILE:clap_mono_gain>"
      CLAP_MONO_GAIN_ANY_FACTORY_PATH="$<TARGET_FILE:clap_mono_gain_any_factory>")
  endif()

  # Two editors that only report a size, one fixed and one resizable, and the
  # windows score gives them.
  add_library(clap_sized_editor MODULE clap-sized-editor/SizedEditor.cpp)
  target_include_directories(clap_sized_editor PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/clap/include")
  set_target_properties(clap_sized_editor PROPERTIES PREFIX "" SUFFIX ".clap")
  if(UNIX)
    score_add_test(test_integration_clap_editor_window
      SOURCES ClapEditorWindowTest.cpp
      GUI
      PLUGINS score_plugin_clap score_plugin_scenario score_lib_process
      LIBS ${CMAKE_DL_LIBS})
    add_dependencies(test_integration_clap_editor_window clap_sized_editor)
    target_include_directories(test_integration_clap_editor_window PRIVATE
      "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-clap"
      "${SCORE_ROOT_SOURCE_DIR}/3rdparty/clap/include")
    target_compile_definitions(test_integration_clap_editor_window PRIVATE
      CLAP_SIZED_EDITOR_PATH="$<TARGET_FILE:clap_sized_editor>")
  endif()

  # The fixtures added, edited and removed while the document plays.
  if(NOT WIN32)
    score_add_test(test_integration_clap_add_while_playing
      SOURCES ClapAddWhilePlayingTest.cpp
      APP
      PLUGINS score_plugin_clap score_plugin_engine score_plugin_scenario score_lib_process
        score_plugin_audio score_plugin_dataflow score_plugin_deviceexplorer
      LIBS ${CMAKE_DL_LIBS})
    add_dependencies(test_integration_clap_add_while_playing clap_mono_gain clap_sized_editor)
    target_compile_definitions(test_integration_clap_add_while_playing PRIVATE
      CLAP_MONO_GAIN_PATH="$<TARGET_FILE:clap_mono_gain>"
      CLAP_SIZED_EDITOR_PATH="$<TARGET_FILE:clap_sized_editor>")
  endif()
endif()

# VST 2 processes with MIDI ports in documents: one saved before they had them
# loads as it was saved; new ones are saved, copied, duplicated, removed and
# given presets with their cables.
if(TARGET score_plugin_vst AND TARGET score_test_vst_unflagged_instrument)
  score_add_test(test_integration_vst2_documents
    SOURCES Vst2DocumentTest.cpp
    GUI
    APP
    PLUGINS score_plugin_vst score_plugin_scenario score_plugin_engine score_plugin_audio
      score_lib_process)
  target_include_directories(test_integration_vst2_documents PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-vst")
  add_dependencies(test_integration_vst2_documents score_test_vst_unflagged_instrument)
  target_compile_definitions(test_integration_vst2_documents PRIVATE
    SCORE_VST_UNFLAGGED_INSTRUMENT="$<TARGET_FILE:score_test_vst_unflagged_instrument>"
    SCORE_VST2_DOCUMENTS_DIR="${SCORE_ROOT_SOURCE_DIR}/tests/testdata/vst2")
endif()

# VST 2 plug-ins added, edited and removed while the document plays.
if(TARGET score_plugin_vst AND TARGET score_test_vst_unflagged_instrument
   AND TARGET score_test_vst_chunk_instrument)
  score_add_test(test_integration_vst2_add_while_playing
    SOURCES Vst2AddWhilePlayingTest.cpp
    APP
    PLUGINS score_plugin_vst score_plugin_scenario score_plugin_engine score_plugin_audio
      score_plugin_dataflow score_plugin_deviceexplorer score_lib_process
    LIBS ${CMAKE_DL_LIBS})
  target_include_directories(test_integration_vst2_add_while_playing PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-vst")
  add_dependencies(test_integration_vst2_add_while_playing
    score_test_vst_unflagged_instrument score_test_vst_chunk_instrument)
  target_compile_definitions(test_integration_vst2_add_while_playing PRIVATE
    SCORE_VST_UNFLAGGED_INSTRUMENT="$<TARGET_FILE:score_test_vst_unflagged_instrument>"
    SCORE_VST_CHUNK_INSTRUMENT="$<TARGET_FILE:score_test_vst_chunk_instrument>")
endif()

# A VST 2 plug-in in a document that plays: what its editor changes, and the
# parameters it adds.
if(TARGET score_plugin_vst AND TARGET score_test_vst_edited_effect)
  score_add_test(test_integration_vst2_playing
    SOURCES Vst2PlayingTest.cpp
    APP
    PLUGINS score_plugin_vst score_plugin_scenario score_plugin_engine score_plugin_audio
      score_plugin_dataflow score_plugin_deviceexplorer score_lib_process)
  target_include_directories(test_integration_vst2_playing PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-vst")
  add_dependencies(test_integration_vst2_playing score_test_vst_edited_effect)
  target_compile_definitions(test_integration_vst2_playing PRIVATE
    SCORE_VST_EDITED_EFFECT="$<TARGET_FILE:score_test_vst_edited_effect>")
endif()

# A preset of the script a process already runs keeps its ports.
score_add_test(test_integration_script_preset_ports
  SOURCES ScriptPresetPortsTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process)

if(TARGET score_plugin_ysfx)
  # A JSFX preset restores what the script keeps in @serialize, and so does
  # undoing it.
  score_add_test(test_integration_ysfx_preset_state
    SOURCES YsfxPresetStateTest.cpp
    APP
    PLUGINS score_plugin_ysfx score_plugin_scenario score_lib_process)

  # A script's state and its audio code never run at once.
  score_add_test(test_integration_ysfx_state_guard
    SOURCES YsfxStateGuardTest.cpp
    APP
    PLUGINS score_plugin_ysfx score_plugin_engine score_plugin_scenario score_lib_process)
  target_include_directories(test_integration_ysfx_state_guard PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-ysfx")

  # A JSFX effect added, edited and removed while the document plays.
  score_add_test(test_integration_ysfx_add_while_playing
    SOURCES JsfxAddWhilePlayingTest.cpp
    APP
    PLUGINS score_plugin_ysfx score_plugin_engine score_plugin_scenario score_lib_process
            score_plugin_audio score_plugin_dataflow score_plugin_deviceexplorer)
  target_include_directories(test_integration_ysfx_add_while_playing PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-ysfx")

  # A slider's port sets that slider when the script skips slider numbers.
  score_add_test(test_integration_ysfx_slider_ports
    SOURCES YsfxSliderPortsTest.cpp
    APP
    PLUGINS score_plugin_ysfx score_plugin_engine score_plugin_scenario score_lib_process)
  target_include_directories(test_integration_ysfx_slider_ports PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-ysfx")

  # The controls of a JSFX process and the sliders of its script agree, in a
  # document just made as in one loaded from a file.
  score_add_test(test_integration_ysfx_controls
    SOURCES YsfxControlsTest.cpp
    APP
    PLUGINS score_plugin_ysfx score_plugin_scenario score_lib_process)
  target_include_directories(test_integration_ysfx_controls PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-ysfx")

  # A slider the @gfx of a JSFX changes moves its control, from any input.
  score_add_test(test_integration_ysfx_gfx_edit
    SOURCES YsfxGfxEditTest.cpp
    GUI
    PLUGINS score_plugin_ysfx score_plugin_scenario score_lib_process)
  target_include_directories(test_integration_ysfx_gfx_edit PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-ysfx")

  # A buffer cut in several ticks: each computes its part of the buffer and
  # takes the MIDI of its part.
  score_add_test(test_integration_ysfx_ticks
    SOURCES YsfxTicksTest.cpp
    APP
    PLUGINS score_plugin_ysfx score_plugin_engine score_plugin_scenario score_lib_process)
  target_include_directories(test_integration_ysfx_ticks PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-ysfx")

  # A JSFX process loaded with its document keeps the presets of its script.
  score_add_test(test_integration_ysfx_reload
    SOURCES YsfxReloadTest.cpp
    APP
    PLUGINS score_plugin_ysfx score_plugin_scenario score_lib_process)
  target_include_directories(test_integration_ysfx_reload PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-ysfx")

  # A JSFX script finds the files of its own tree, whichever were loaded
  # before it.
  score_add_test(test_integration_ysfx_roots
    SOURCES YsfxRootsTest.cpp
    APP
    PLUGINS score_plugin_ysfx score_plugin_scenario score_lib_process)
  target_include_directories(test_integration_ysfx_roots PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-ysfx")
endif()

if(TARGET score_plugin_fx)
  # The cables of the gain and of the pan of an outlet go where it goes.
  if(TARGET score_plugin_js AND TARGET score_plugin_nodal)
    score_add_test(test_integration_sub_port_cables
      SOURCES SubPortCablesTest.cpp
      APP
      PLUGINS score_plugin_fx score_plugin_js score_plugin_nodal score_plugin_scenario
        score_lib_process)
  endif()

  # A preset loads into a process whose presets keep its ports without
  # touching its ports or cables; only a load that can move them does.
  score_add_test(test_integration_preset_ports
    SOURCES PresetPortsTest.cpp
    APP
    PLUGINS score_plugin_fx score_plugin_scenario score_lib_process)
endif()

# A cable never lands on a port of another type.
if(TARGET score_plugin_fx)
  score_add_test(test_integration_invalid_cable
    SOURCES InvalidCableTest.cpp
    APP
    PLUGINS score_plugin_fx score_plugin_scenario score_lib_process)
endif()

# The name given to a script or a plug-in, once its document is loaded.
set(_loaded_name_plugins score_plugin_scenario score_lib_process score_plugin_audio)
set(_loaded_name_libs)
if(TARGET score_plugin_lv2 AND TARGET score_test_gain_lv2)
  list(APPEND _loaded_name_plugins score_plugin_lv2)
  list(APPEND _loaded_name_libs Lilv)
endif()
if(TARGET score_plugin_vst AND TARGET score_test_vst_unflagged_instrument)
  list(APPEND _loaded_name_plugins score_plugin_vst)
endif()
if(TARGET score_test_vst3_edited_gain)
  list(APPEND _loaded_name_plugins score_plugin_vst3)
  list(APPEND _loaded_name_libs sdk_common sdk_hosting)
endif()
score_add_test(test_integration_loaded_name
  SOURCES LoadedNameTest.cpp
  APP
  PLUGINS ${_loaded_name_plugins}
  LIBS ${_loaded_name_libs})
if(TARGET score_plugin_lv2 AND TARGET score_test_gain_lv2)
  target_include_directories(test_integration_loaded_name PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-lv2"
    "${LV2_PATH}"
    $<TARGET_PROPERTY:Suil,INTERFACE_INCLUDE_DIRECTORIES>)
  add_dependencies(test_integration_loaded_name score_test_gain_lv2)
  target_compile_definitions(test_integration_loaded_name PRIVATE
    SCORE_TEST_LV2_BUNDLE="${SCORE_ROOT_BINARY_DIR}/tests/lv2/score-test-gain.lv2")
endif()
if(TARGET score_plugin_vst AND TARGET score_test_vst_unflagged_instrument)
  target_include_directories(test_integration_loaded_name PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-vst")
  add_dependencies(test_integration_loaded_name score_test_vst_unflagged_instrument)
  target_compile_definitions(test_integration_loaded_name PRIVATE
    SCORE_VST_UNFLAGGED_INSTRUMENT="$<TARGET_FILE:score_test_vst_unflagged_instrument>")
endif()
if(TARGET score_test_vst3_edited_gain)
  target_include_directories(test_integration_loaded_name PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-vst3")
  add_dependencies(test_integration_loaded_name score_test_vst3_edited_gain)
  target_compile_definitions(test_integration_loaded_name PRIVATE
    SCORE_VST3_EDITED_GAIN="${SCORE_ROOT_BINARY_DIR}/tests/unit/score-test-edited-gain.vst3")
endif()

# A Faust port rebuilt by a program edit keeps its cables, and undo puts them back.
if(TARGET score_plugin_faust)
  score_add_test(test_integration_faust_script_cables
    SOURCES FaustScriptCablesTest.cpp
    APP
    PLUGINS score_plugin_faust score_plugin_engine score_plugin_scenario score_lib_process)
  target_include_directories(test_integration_faust_script_cables PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-faust")
  target_include_directories(test_integration_faust_script_cables SYSTEM PRIVATE
    ${FAUST_INCLUDE_DIR})

  score_add_test(test_integration_faust_remove_while_playing
    SOURCES FaustRemoveWhilePlayingTest.cpp
    APP
    PLUGINS score_plugin_faust score_plugin_engine score_plugin_scenario score_lib_process
            score_plugin_audio score_plugin_deviceexplorer score_plugin_dataflow
            score_plugin_media)
  target_include_directories(test_integration_faust_remove_while_playing PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-faust")
  target_include_directories(test_integration_faust_remove_while_playing SYSTEM PRIVATE
    ${FAUST_INCLUDE_DIR})
endif()

# Signal display fed 1024 values on every tick repaints within a frame in
# every mode.
if(TARGET score_plugin_ui)
  score_add_test(test_integration_signal_display_large_array
    SOURCES SignalDisplayLargeArrayTest.cpp
    GUI
    PLUGINS score_plugin_ui score_plugin_scenario score_lib_process)

  # A trigger that waits for its quantization date blinks with its whole icon.
  score_add_test(test_integration_trigger_view_waiting
    SOURCES TriggerViewWaitingTest.cpp
    GUI
    PLUGINS score_plugin_scenario score_lib_process)

  # The views of the monitoring processes: a double click clears them, a drop
  # on them goes to their node.
  score_add_test(test_integration_monitor_views
    SOURCES MonitorViewsTest.cpp
    GUI
    PLUGINS score_plugin_ui score_plugin_scenario score_lib_process)
endif()

# The GPU buffer of a Dataset read back by a Buffer view while playing.
if(TARGET score_plugin_dataset AND TARGET score_plugin_ui AND TARGET score_plugin_gfx)
  score_add_test(test_integration_dataset_gpu_buffer_view
    SOURCES DatasetGpuBufferViewTest.cpp
    GUI
    PLUGINS score_plugin_dataset score_plugin_ui score_plugin_gfx score_plugin_engine
            score_plugin_scenario score_lib_process)
endif()

# The orbit handle of the Geometry viewer: a drag sends only where it is, and
# is one undo step.
if(TARGET score_plugin_threedim)
  score_add_test(test_integration_geometry_viewer_orbit
    SOURCES GeometryViewerOrbitTest.cpp
    GUI
    PLUGINS score_plugin_threedim score_plugin_gfx score_plugin_scenario score_lib_process)
endif()

# A node dropped on a cable goes in it only if it has no cable yet.
if(TARGET score_plugin_fx)
  score_add_test(test_integration_node_drop_on_cable
    SOURCES NodeDropOnCableTest.cpp
    GUI
    PLUGINS score_plugin_fx score_plugin_scenario score_lib_process)
endif()

# What is dropped in the node view or on one of its cables lands in the closest
# free place.
if(TARGET score_plugin_fx)
  score_add_test(test_integration_node_drop_position
    SOURCES NodeDropPositionTest.cpp
    GUI
    PLUGINS score_plugin_fx score_plugin_automation score_plugin_scenario
            score_plugin_library score_lib_process score_lib_device)
endif()

# The Connections panel lists cables and address bindings, follows edits,
# selects and reveals on click, removes through undoable commands.
if(TARGET score_plugin_media AND TARGET score_plugin_dataflow)
  score_add_test(test_integration_mapping_panel
    SOURCES MappingPanelTest.cpp
    GUI
    PLUGINS score_plugin_scenario score_plugin_dataflow score_plugin_deviceexplorer score_lib_device
            score_lib_process score_plugin_media)
endif()

# An interval's nodal slot goes with its last node; undoing a move of a node
# gives both intervals their slots back.
if(TARGET score_plugin_fx)
  score_add_test(test_integration_interval_nodal_slot
    SOURCES IntervalNodalSlotTest.cpp
    GUI
    PLUGINS score_plugin_fx score_plugin_scenario score_lib_process)
endif()

# References to published objects, through the widgets, the panel, the
# selection and a running Javascript process.
if(TARGET score_plugin_fx)
  score_add_test(test_integration_scriptable_references
    SOURCES ScriptableReferencesTest.cpp
    GUI
    PLUGINS score_plugin_fx score_plugin_js score_plugin_engine score_plugin_scenario
            score_lib_process score_lib_inspector)
endif()

# Moving messages between states and devices, for each kind of address a state
# can hold.
if(TARGET score_plugin_fx AND TARGET score_plugin_automation)
  score_add_test(test_integration_view_grab_scene
    SOURCES ViewGrabSceneTest.cpp
    GUI
    PLUGINS score_plugin_js score_plugin_scenario score_lib_process)
  score_add_test(test_integration_process_defaults
    SOURCES ProcessDefaultsTest.cpp
    GUI
    PLUGINS score_plugin_avnd score_plugin_dataflow score_plugin_scenario score_lib_process)
  target_include_directories(test_integration_process_defaults PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish")
  score_add_test(test_integration_snapshot_automation_bench
    SOURCES SnapshotAutomationBenchTest.cpp
    GUI
    PLUGINS score_plugin_automation score_plugin_curve score_plugin_engine
            score_plugin_deviceexplorer score_plugin_scenario score_lib_process)
  score_add_test(test_integration_automation_chain
    SOURCES AutomationChainTest.cpp
    GUI
    PLUGINS score_plugin_automation score_plugin_curve score_plugin_engine
            score_plugin_deviceexplorer score_plugin_scenario score_lib_process)
  score_add_test(test_integration_state_explorer_paths
    SOURCES StateExplorerPathsTest.cpp
    GUI
    PLUGINS score_plugin_fx score_plugin_automation score_plugin_engine
            score_plugin_deviceexplorer score_plugin_scenario score_lib_process)
endif()

if(TARGET score_plugin_protocols)
  score_add_test(test_integration_explorer_dialog_placement
    SOURCES DeviceExplorerDialogPlacementTest.cpp
    GUI
    PLUGINS score_plugin_deviceexplorer score_plugin_protocols score_lib_device)
  if(OSSIA_DNSSD AND UNIX AND NOT APPLE AND NOT EMSCRIPTEN)
    score_add_test(test_integration_avahi_unreachable
      SOURCES AvahiUnreachableTest.cpp
      GUI
      PLUGINS score_plugin_deviceexplorer score_plugin_protocols score_lib_device)
    set_tests_properties(test_integration_avahi_unreachable PROPERTIES SKIP_RETURN_CODE 4)
  endif()
endif()

# Writes into a published control while stopped, while playing, and while
# playing with Record playback on.
if(TARGET score_plugin_fx)
  score_add_test(test_integration_scriptable_playback
    SOURCES ScriptablePlaybackTest.cpp
    GUI
    PLUGINS score_plugin_fx score_plugin_js score_plugin_engine score_plugin_scenario
            score_plugin_nodal score_lib_process)
endif()

# What sets an inlet, each turned off and on.
if(TARGET score_plugin_fx)
  score_add_test(test_integration_inlet_sources
    SOURCES InletSourcesTest.cpp
    GUI
    PLUGINS score_plugin_fx score_plugin_engine score_plugin_scenario
            score_plugin_dataflow score_lib_process)
  if(TARGET score_plugin_js)
    target_link_libraries(test_integration_inlet_sources PRIVATE score_plugin_js)
    target_compile_definitions(test_integration_inlet_sources PRIVATE SCORE_TEST_HAS_JS)
  endif()
endif()

# Scenes and states while playing: what they set, and at which sample.
if(TARGET score_plugin_fx AND TARGET score_plugin_nodal)
  score_add_test(test_integration_scene_playback
    SOURCES ScenePlaybackTest.cpp
    APP
    PLUGINS score_plugin_nodal score_plugin_midi score_plugin_automation score_plugin_curve score_plugin_avnd score_plugin_fx score_plugin_engine score_plugin_scenario score_plugin_audio score_plugin_js
            score_plugin_dataflow score_lib_process score_plugin_deviceexplorer score_plugin_protocols)

  # The scenes in the interface: inspector, header, states, table of an inlet.
  score_add_test(test_integration_scene_interface
    SOURCES SceneInterfaceTest.cpp
    APP
    PLUGINS score_plugin_automation score_plugin_curve score_plugin_fx score_plugin_engine score_plugin_scenario score_plugin_dataflow
            score_lib_process score_plugin_deviceexplorer score_plugin_protocols)
  target_link_libraries(test_integration_scene_interface PRIVATE ${QT_PREFIX}::GuiPrivate)
endif()

# A Scenario held by a Nodal node: lookups through the extra level, play from here.
score_add_test(test_integration_nested_scenario
  SOURCES NestedScenarioTest.cpp
  GUI
  PLUGINS score_plugin_engine score_plugin_scenario score_plugin_nodal score_lib_process)

# Requests made from inside the notification of a play or a stop.
score_add_test(test_integration_transport_transitions
  SOURCES TransportTransitionTest.cpp
  GUI
  PLUGINS score_plugin_audio score_plugin_engine score_plugin_scenario score_lib_process)

# The local device's ports taken by another program: warned about, not fatal.
score_add_test(test_integration_local_device_ports_taken
  SOURCES LocalDevicePortsTakenTest.cpp
  APP
  PLUGINS score_plugin_engine score_plugin_deviceexplorer score_lib_device)
set_tests_properties(test_integration_local_device_ports_taken PROPERTIES
  LABELS "network")

if(TARGET score_plugin_remotecontrol)
  score_add_test(test_integration_remote_controllers
    SOURCES RemoteControllersTest.cpp
    GUI
    PLUGINS score_plugin_remotecontrol score_plugin_engine score_plugin_scenario
            score_plugin_js score_lib_process)
  if(TARGET score_plugin_protocols AND OSSIA_PROTOCOL_MIDI)
    target_link_libraries(test_integration_remote_controllers PRIVATE score_plugin_protocols ossia)
    target_compile_definitions(test_integration_remote_controllers PRIVATE SCORE_TEST_MCU)
  endif()
endif()

# The remote control's websocket server and the published namespace
if(TARGET score_plugin_remotecontrol AND TARGET score_plugin_fx)
  score_add_test(test_integration_remotecontrol_scriptable
    SOURCES RemoteControlScriptableTest.cpp
    GUI
    PLUGINS score_plugin_remotecontrol score_plugin_fx score_plugin_engine
            score_plugin_scenario score_plugin_deviceexplorer score_lib_process
            score_plugin_js
    LIBS Qt6::WebSockets)
  set_tests_properties(test_integration_remotecontrol_scriptable PROPERTIES
    LABELS "gui;network")
endif()

# Shaders and scripts snapshotted into states: publication and references
# across recalls, program edits, preset loads and reloads.
if(TARGET score_plugin_gfx)
  score_add_test(test_integration_scriptable_recall
    SOURCES ScriptableRecallTest.cpp
    GUI
    PLUGINS score_plugin_gfx score_plugin_js score_plugin_automation score_plugin_nodal
            score_plugin_engine score_plugin_scenario score_lib_process)
endif()

# The right-click type-in box on a pad of a real process node: the y field is
# reachable, and each field typed into is one command on the document.
score_add_test(test_integration_nodal_type_in
  SOURCES NodalTypeInTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_plugin_dataflow score_lib_process)

# The controls of several numbers use the range of their port.
score_add_test(test_integration_control_ranges
  SOURCES ControlRangesTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_plugin_dataflow score_lib_process)

# A process's preset button opens the library at that process, whose presets
# then load into it, auditioned as the user moves through them.
score_add_test(test_integration_preset_button_library
  SOURCES PresetButtonLibraryTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_plugin_library score_plugin_fx score_plugin_avnd
          score_lib_process)

# A slider of several values shows and sends them in the range of its port.
score_add_test(test_integration_multi_slider_range
  SOURCES MultiSliderRangeTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_plugin_dataflow score_plugin_controlsurface
          score_lib_process score_lib_inspector score_lib_device)
target_include_directories(test_integration_multi_slider_range PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-controlsurface")

# The controls of a Control surface follow the range of their address.
score_add_test(test_integration_control_surface_range
  SOURCES ControlSurfaceRangeTest.cpp
  APP
  PLUGINS score_plugin_controlsurface score_plugin_engine score_plugin_scenario
          score_plugin_deviceexplorer score_lib_process score_lib_device)
target_include_directories(test_integration_control_surface_range PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-controlsurface")

# A folder of the process library describes no process, even with one
# registered under the nil uuid.
score_add_test(test_integration_library_category_info
  SOURCES LibraryCategoryInfoTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_plugin_library score_plugin_fx score_plugin_avnd
          score_lib_process)

# Where nodes land when score picks the position itself (library double-click,
# "create after this process", drops on a cable).
score_add_test(test_integration_nodal_placement
  SOURCES NodalPlacementTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_plugin_automation score_plugin_library
          score_plugin_fx score_plugin_avnd score_lib_process)

# The nodal view's auto-layout: cables left to right, one undoable command
# replayed from its saved form, selections, folded nodes and the JS calls.
score_add_test(test_integration_node_auto_layout
  SOURCES NodeAutoLayoutTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_plugin_mapping score_plugin_js score_lib_process
  LIBS ${QT_PREFIX}::Qml)

# A take dropped in the nodal view is drawn by its loop, not by its box.
score_add_test(test_integration_nodal_looped_clip
  SOURCES NodalLoopedClipTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_plugin_midi score_lib_process)

score_add_test(test_integration_scenario_create
  SOURCES ScenarioCreateTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process)

# A scenario's time syncs attract points dragged in a sibling process.
score_add_test(test_integration_scenario_magnetism
  SOURCES ScenarioMagnetismTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process)

# States are the handles one grabs: a press on one reaches it even when the
# interval below shows its rack or is selected; and a double-click in the
# scenario leaves the state it creates selected.
score_add_test(test_integration_state_hit_zone
  SOURCES StateHitZoneTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_fx)

# Qt-vs-by-value ownership of ScenarioDocumentView's members: the widget must
# not be the Qt owner of anything the view holds by value, with the deferred
# remainder pinned expected-red.
score_add_test(test_integration_scenario_view_ownership
  SOURCES ScenarioViewOwnershipTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process)

# Device explorer address panel: editing values, accepted values, and the
# absence of empty undo steps.
score_add_test(test_integration_device_address_edit
  SOURCES DeviceAddressEditTest.cpp
  GUI
  PLUGINS score_plugin_deviceexplorer score_lib_device score_plugin_scenario)

# Copy and paste in the device explorer tree and address panel.
score_add_test(test_integration_device_explorer_clipboard
  SOURCES DeviceExplorerClipboardTest.cpp
  GUI
  PLUGINS score_plugin_deviceexplorer score_lib_device score_lib_state score_plugin_scenario)

# A Bitfocus companion device loaded from a document, against a mock module.
if(UNIX AND NOT EMSCRIPTEN)
  score_add_test(test_integration_bitfocus_device
    SOURCES BitfocusDeviceTest.cpp
    APP
    PLUGINS score_plugin_deviceexplorer score_lib_device)
  target_compile_definitions(test_integration_bitfocus_device PRIVATE
    SCORE_BITFOCUS_MOCK_DIR="${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-protocols/Tests/data/bitfocus-mock")
endif()

# Learning an OSC namespace: the value type each learned address ends up with.
score_add_test(test_integration_osc_learn_value_type
  SOURCES OscLearnValueTypeTest.cpp
  GUI
  PLUGINS score_plugin_deviceexplorer score_lib_device score_plugin_protocols score_plugin_scenario)

# How the value editors render inside a tree row: fitting the row, covering
# the cell. Writes a PNG per editor to $SCORE_TEST_SHOT_DIR.
score_add_test(test_integration_explorer_editor_look
  SOURCES DeviceExplorerEditorLookTest.cpp
  GUI
  PLUGINS score_plugin_deviceexplorer score_lib_device score_plugin_scenario)

# --- Regression tests for the crash/robustness fixes in this tree. Each
# test names the fix it guards; see the test
# sources for the failure mode without the fix.

# Null document-presenter guard on selection change.
score_add_test(test_regression_null_presenter_selection
  SOURCES RegressionNullPresenterSelectionTest.cpp
  APP)

# No libpd patch open when the script path is empty.
score_add_test(test_regression_pd_empty_script
  SOURCES RegressionPdEmptyScriptTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process)

# MinimalApplication static default arguments — two full
# construct/destroy cycles in one process.
score_add_test(test_regression_minimal_app_twice
  SOURCES RegressionMinimalAppTwiceTest.cpp
  APP)

# A declining PanelDelegateFactory must not register
# a null panel (GUIApplicationRegistrar::registerPanel path).
score_add_test(test_regression_panel_decline
  SOURCES RegressionPanelDeclineTest.cpp
  APP)

# Same guard on the registerPlugin/loadPluginData
# panel-instantiation path (needs a view, hence GUI).
score_add_test(test_regression_panel_plugin_load
  SOURCES RegressionPanelPluginLoadTest.cpp
  GUI)

# The out-of-date package notice lives on the process library panel.
score_add_test(test_integration_library_update_notice
  SOURCES LibraryUpdateNoticeTest.cpp
  GUI
  PLUGINS score_plugin_library)

# Null-tolerant device-explorer panel lookup.
score_add_test(test_regression_panel_null_slot_lookup
  SOURCES RegressionPanelNullSlotLookupTest.cpp
  GUI
  PLUGINS score_plugin_deviceexplorer)

# The event queue is drained before the presenter is
# deleted (deferred slots read presenter-owned memory).
score_add_test(test_regression_presenter_drain
  SOURCES RegressionPresenterDrainTest.cpp
  APP)

# A second exit request during or after shutdown is a no-op
# (re-entering closeAllDocuments aborted the process).
score_add_test(test_regression_double_exit
  SOURCES RegressionDoubleExitTest.cpp
  APP)

# --script failure reporting: exit 0 / N / 2 / 3 and the diagnostics that go
# with them. A subprocess test because the behaviour under test IS the exit
# code of the application binary.
if(TARGET score AND NOT EMSCRIPTEN)
  score_add_test(test_integration_script_exit_code
    SOURCES ScriptExitCodeTest.cpp)
  target_compile_definitions(test_integration_script_exit_code PRIVATE
    "SCORE_APP_BINARY=\"$<TARGET_FILE:score>\"")
  set_tests_properties(test_integration_script_exit_code PROPERTIES
    TIMEOUT 900 RESOURCE_LOCK gpu)

  # Every reachable slot of JS::EditJsContext called with null, a wrong-typed
  # argument or a removed object handle, from a real --script run. Subprocess
  # for the same reason: the behaviour under test is whether the application
  # stays alive. Seven launches, so the timeout is generous.
  score_add_test(test_integration_js_scripting_api
    SOURCES JsScriptingApiTest.cpp)
  target_compile_definitions(test_integration_js_scripting_api PRIVATE
    "SCORE_APP_BINARY=\"$<TARGET_FILE:score>\"")
  set_tests_properties(test_integration_js_scripting_api PROPERTIES
    TIMEOUT 900 RESOURCE_LOCK gpu)

  # A published control addressed by name from a state and a script: played,
  # renamed and reloaded in a real ossia-score process.
  score_add_test(test_integration_scriptable_script
    SOURCES ScriptableScriptTest.cpp)
  target_compile_definitions(test_integration_scriptable_script PRIVATE
    "SCORE_APP_BINARY=\"$<TARGET_FILE:score>\"")
  set_tests_properties(test_integration_scriptable_script PROPERTIES
    TIMEOUT 600 RESOURCE_LOCK gpu)
endif()

# Score.remove() on a cable, which used to be a silent no-op. A subprocess test
# for the same reason: what is under test is the effect on a live document.
if(TARGET score AND NOT EMSCRIPTEN)
  score_add_test(test_integration_js_remove_cable
    SOURCES JsRemoveCableTest.cpp)
  target_compile_definitions(test_integration_js_remove_cable PRIVATE
    "SCORE_APP_BINARY=\"$<TARGET_FILE:score>\""
    "GFX_TEST_CORPUS_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/../gfx/corpus\"")
  set_tests_properties(test_integration_js_remove_cable PROPERTIES
    TIMEOUT 900 RESOURCE_LOCK gpu)
endif()

# Time in the scripting API: the flicks-as-a-number representation scripts
# already depend on, and the positions that were added beside it.
if(TARGET score AND NOT EMSCRIPTEN)
  score_add_test(test_integration_js_time_api
    SOURCES JsTimeApiTest.cpp)
  target_compile_definitions(test_integration_js_time_api PRIVATE
    "SCORE_APP_BINARY=\"$<TARGET_FILE:score>\"")
  set_tests_properties(test_integration_js_time_api PROPERTIES
    TIMEOUT 900 RESOURCE_LOCK gpu)
endif()

# Qt.vector3d() and the other QML value type constructors, which return a silent
# zero in a headless run unless something has imported QtQuick.
if(TARGET score AND NOT EMSCRIPTEN)
  score_add_test(test_integration_js_value_types
    SOURCES JsValueTypesTest.cpp)
  target_compile_definitions(test_integration_js_value_types PRIVATE
    "SCORE_APP_BINARY=\"$<TARGET_FILE:score>\"")
  set_tests_properties(test_integration_js_value_types PROPERTIES
    TIMEOUT 900 RESOURCE_LOCK gpu)
endif()

# PipeWire video input through the whole application, driven by the JS
# scripting API. NO_CTEST: the ctest entries live in tests/hardware, where
# score_add_media_test wraps them in the runner that requires the media stack.
#
# The motion test is the one that can tell a live stream from a still: its
# source publishes a frame-numbered pattern the test wrote itself, so both the
# pixels and the fact that they change are asserted against a reference that
# owes nothing to score.
if(TARGET score AND TARGET score_plugin_gfx AND NOT EMSCRIPTEN)
  score_add_test(test_integration_pipewire_video_input
    SOURCES PipewireVideoInputTest.cpp
    NO_CTEST)
  score_add_test(test_integration_pipewire_video_motion
    SOURCES PipewireVideoMotionTest.cpp
    NO_CTEST)

  # Video graphs assembled entirely through the JS scripting API and asserted
  # on their pixels: file -> filter -> window, one source into two windows, and
  # the same graph built and torn down repeatedly in one process.
  score_add_test(test_integration_js_graph_e2e
    SOURCES JsGraphE2ETest.cpp
    NO_CTEST)

  # Texture sources in a custom `--ui` QML interface: created, destroyed,
  # hidden and shown while the document plays. Each one wires a preview node
  # into the live GfxContext, so this is the path a mapping UI lives on.
  # Runs under ctest (GUI: it needs a display, and skips saying so if the
  # scene graph never rendered).
  score_add_test(test_integration_js_texture_source_ui
    SOURCES JsTextureSourceUiTest.cpp
    GUI)

  # --- Use cases: what applications built on score do with it at runtime.
  # Each target covers one such scenario end to end; see the file headers for
  # the behaviour each case pins down.

  # A QML TextureSource as the only sink of the render graph: a source that is
  # laid out (so it resizes, at fractional sizes), a large fixed-size source
  # rendered while hidden, device pixel ratio, several sources on one process,
  # and destroy/recreate of the process underneath.
  score_add_test(test_integration_texture_source_lifecycle
    SOURCES TextureSourceLifecycleTest.cpp
    GUI
    PLUGINS score_plugin_gfx score_plugin_js score_plugin_scenario score_lib_process)
  set_tests_properties(test_integration_texture_source_lifecycle PROPERTIES
    TIMEOUT 180 LABELS "integration;usecase")

  # The video-input enumeration contract: enumerate a Camera/NDI/Spout/Syphon
  # device, hand its settings back to createDevice, switch backend at runtime.
  # Adding a device while the transport runs is allowed and must work; the
  # other tree edits are out of scope by policy.
  score_add_test(test_integration_device_enumeration_lifecycle
    SOURCES DeviceEnumerationLifecycleTest.cpp
    GUI
    PLUGINS score_plugin_gfx score_plugin_js score_plugin_deviceexplorer
            score_lib_device score_plugin_scenario score_lib_process)
  # This one stands real capture devices up: a machine that has one reaches
  # teardown paths that can block on the driver, and a hang must fail the suite
  # rather than stall it.
  set_tests_properties(test_integration_device_enumeration_lifecycle PROPERTIES
    TIMEOUT 180 LABELS "integration;usecase;hardware")

  # Protocols.* driven from the `--ui` console engine (JS::ApplicationPlugin)
  # rather than from a Mapper device: a different engine, a different
  # io_context, and UDP sockets reopened on every port change.
  score_add_test(test_integration_console_protocols
    SOURCES ConsoleProtocolsTest.cpp
    APP
    PLUGINS score_plugin_js score_plugin_protocols score_lib_device
    LIBS ossia ${QT_PREFIX}::Qml)
  set_tests_properties(test_integration_console_protocols PROPERTIES
    TIMEOUT 180 LABELS "integration;usecase;network")

  # score's PipeWire video OUTPUT through the real application: a device, a
  # process, playing, and a GStreamer consumer reading it. Pixels AND rate --
  # the producer harness drives the node from its own timer, so it can say
  # nothing about how fast the app itself feeds a consumer.
  score_add_test(test_integration_pipewire_video_output
    SOURCES PipewireVideoOutputTest.cpp
    GUI
    LIBS ${QT_PREFIX}::Gui)
  set_tests_properties(test_integration_pipewire_video_output
    PROPERTIES TIMEOUT 900 RUN_SERIAL TRUE)
  target_compile_definitions(test_integration_pipewire_video_output PRIVATE
    "SCORE_TEST_UNOPTIMIZED=$<OR:$<CONFIG:Debug>,$<BOOL:${SCORE_COVERAGE}>>")
  set_tests_properties(test_integration_js_texture_source_ui
    PROPERTIES TIMEOUT 900 RESOURCE_LOCK gpu)

  # The gfx protocol factories and their device-settings parsers, reached the
  # way a script reaches them: Score.availableProtocols() and
  # Score.createDevice(name, uuid, obj). No device is expected to connect and
  # nothing is rendered, so unlike the graph tests above this one needs no
  # display and runs under ctest.
  score_add_test(test_integration_gfx_protocol_settings
    SOURCES GfxProtocolSettingsTest.cpp)
  set_tests_properties(test_integration_gfx_protocol_settings
    PROPERTIES TIMEOUT 600)
  # Mirror the exact condition score-plugin-gfx uses to build the Sh4lt devices
  # (if(TARGET sh4lt)), so the test expects presence on precisely the builds
  # that have it instead of assuming every platform does.
  if(TARGET sh4lt)
    target_compile_definitions(test_integration_gfx_protocol_settings
      PRIVATE SCORE_TEST_HAS_SH4LT)
  endif()
  # Same treatment for Shmdata and Pipewire, mirroring score-plugin-gfx's own
  # conditions: if(TARGET shmdata), and
  # if(NOT EMSCRIPTEN AND NOT APPLE AND NOT WIN32 AND TARGET pipewire::pipewire).
  if(TARGET shmdata)
    target_compile_definitions(test_integration_gfx_protocol_settings
      PRIVATE SCORE_TEST_HAS_SHMDATA)
  endif()
  if(NOT EMSCRIPTEN AND NOT APPLE AND NOT WIN32 AND TARGET pipewire::pipewire)
    target_compile_definitions(test_integration_gfx_protocol_settings
      PRIVATE SCORE_TEST_HAS_PIPEWIRE)
  endif()

  foreach(_pw_tgt test_integration_pipewire_video_input
                  test_integration_pipewire_video_motion
                  test_integration_js_graph_e2e
                  test_integration_js_texture_source_ui
                  test_integration_pipewire_video_output
                  test_integration_gfx_protocol_settings)
    target_link_libraries(${_pw_tgt} PRIVATE ${QT_PREFIX}::Gui)
    target_compile_definitions(${_pw_tgt} PRIVATE
      "SCORE_APP_BINARY=\"$<TARGET_FILE:score>\""
      "GFX_TEST_CORPUS_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/../gfx/corpus\"")
  endforeach()
endif()

# Closing a MODIFIED document with applicationSettings.gui false must not
# raise the save prompt: nothing can answer it and QMessageBox::exec() aborts.
score_add_test(test_regression_headless_close_modified
  SOURCES RegressionHeadlessCloseModifiedTest.cpp
  APP)
# Without the guard the modal is raised and blocks forever under the offscreen
# QPA: the regression shows up as a hang, so it needs a deadline to be a
# failure rather than a stuck job.
set_tests_properties(test_regression_headless_close_modified PROPERTIES TIMEOUT 120)

if(NOT EMSCRIPTEN)
  score_add_test(test_integration_save_on_close
    SOURCES SaveOnCloseTest.cpp
    GUI
    PLUGINS score_plugin_scenario score_lib_process)
  # A question which nothing answers has to be a failure, not a stuck job
  set_tests_properties(test_integration_save_on_close PROPERTIES TIMEOUT 120)
endif()

# A throwing dropCustom handler is contained by the
# noexcept getCustomDrops API.
score_add_test(test_regression_throwing_drop_handler
  SOURCES RegressionThrowingDropHandlerTest.cpp
  APP
  PLUGINS score_lib_process)

# A file several drop handlers take: content checks, supersession (a video
# file is never also a sound file process), one question per extension in a
# menu at the drop, cancelling does nothing; the registry's shared extensions
# are all named.
if(TARGET score_plugin_gfx AND TARGET score_plugin_media AND TARGET score_plugin_midi
   AND TARGET score_plugin_nodal)
  score_add_test(test_integration_drop_handler_choice
    SOURCES DropHandlerChoiceTest.cpp
    GUI
    PLUGINS score_lib_process score_plugin_scenario score_plugin_media score_plugin_gfx
            score_plugin_midi score_plugin_nodal
    LIBS avformat avcodec avutil)
endif()

# One harness per shader kind in the library: they are authored differently,
# fail differently, and each keeps its own baseline. All need a GPU-capable
# display, and all skip when no library is installed.
foreach(kind ISF VSA CSF Raster CSFGeometry Wired)
  string(TOLOWER "${kind}" lc)
  string(TOUPPER "${kind}" uc)
  score_add_test(test_integration_shader_sweep_${lc}
    SOURCES ShaderSweep${kind}.cpp
    GUI
    PLUGINS score_plugin_gfx score_lib_process)
  # Both of these drive render_raster() from the gfx fixture. Raster varies the
  # rasterizer over a fixed geometry producer; CSFGeometry varies the producer
  # over a fixed rasterizer — no .cs in the corpus declares an OUTPUTS block, so
  # an Image sink can never see what a compute shader writes.
  # Wired hand-builds the graph each tester's `Wire:` clause prescribes, one
  # fixture per tester, so it asserts directly instead of keeping a baseline.
  if(kind STREQUAL "Raster" OR kind STREQUAL "CSFGeometry" OR kind STREQUAL "Wired")
    target_include_directories(test_integration_shader_sweep_${lc}
      PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../fixtures")
  endif()
  # The user library has no raster or geometry shader: those two sweep the
  # gfx corpus when the library does not hold the partner shader they need.
  if((kind STREQUAL "Raster" OR kind STREQUAL "CSFGeometry") AND NOT EMSCRIPTEN)
    target_compile_definitions(test_integration_shader_sweep_${lc} PRIVATE
      "GFX_TEST_CORPUS_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/../gfx/corpus\"")
  endif()
  if(EMSCRIPTEN AND SCORE_WASM_PRELOAD_LIBRARY)
    target_link_options(test_integration_shader_sweep_${lc} PRIVATE
      "SHELL:--preload-file ${SCORE_WASM_PRELOAD_LIBRARY}@/score-library")
    target_compile_definitions(test_integration_shader_sweep_${lc} PRIVATE
      "SCORE_SHADER_SWEEP_WASM_LIBRARY=\"/score-library\"")
  endif()

  if(NOT kind STREQUAL "Wired")
    # A prefix: the sweep appends _<api>-<device>.txt for the backend it runs on.
    set(_baseline_dir "${CMAKE_CURRENT_SOURCE_DIR}/../testdata")
    set(_baseline "${_baseline_dir}/shader_sweep_baseline_${lc}")

    # On wasm there is no filesystem to read the baselines from: bake them into
    # the test's own MEMFS image, the way the application does.
    if(EMSCRIPTEN)
      file(GLOB _backend_baselines "${_baseline}_*.txt")
      foreach(_file ${_backend_baselines})
        get_filename_component(_name "${_file}" NAME)
        target_link_options(test_integration_shader_sweep_${lc} PRIVATE
          "SHELL:--preload-file ${_file}@/${_name}")
      endforeach()
      set(_baseline "/shader_sweep_baseline_${lc}")
    endif()

    target_compile_definitions(test_integration_shader_sweep_${lc} PRIVATE
      "SCORE_SHADER_SWEEP_BASELINE_${uc}=\"${_baseline}\"")
  endif()
endforeach()

# Drags that never get their mouse release: QGraphicsScene drops the implicit
# grab on a button-less move, so the control keeps its ongoing command open and
# redirects the next control's edits onto itself.
score_add_test(test_integration_lost_mouse_grab
  SOURCES LostMouseGrabTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_fx)

# New documents start on a 1 bar sync; loaded ones keep their own.
score_add_test(test_integration_new_document_defaults
  SOURCES NewDocumentDefaultsTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process)

score_add_test(test_integration_interval_brace_drag
  SOURCES IntervalBraceDragTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process)

# The piano roll: arrow keys transpose the selection, undoing a resize resizes
# the note views, and the rows are tints that let the bar lines through.
score_add_test(test_integration_piano_roll
  SOURCES PianoRollTest.cpp
  APP
  PLUGINS score_plugin_scenario score_lib_process score_plugin_midi)

# Fold state lives on the process so that it survives save/reload and follows a
# preset dropped onto an open node.
score_add_test(test_integration_process_fold_mode
  SOURCES ProcessFoldModeTest.cpp
  APP
  PLUGINS score_plugin_scenario score_lib_process score_plugin_fx score_plugin_nodal)

# What a press next to a port hits: the port's hit zone is a circle around the
# drawn circle, not a square spilling onto the control beside it; and cables
# anchor on the center of that circle.
score_add_test(test_integration_port_hit_zone
  SOURCES PortHitZoneTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process)

# The zone that grabs a cable's end to re-plug it has to clear the port, which
# starts a new cable, by enough that it can be aimed at.
score_add_test(test_integration_cable_endpoint_grab
  SOURCES CableEndpointGrabTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process)

# Dragging a cable against the edge of the central view reveals more of the
# score, in the timeline (scene grows) and on the nodal canvas (pans).
score_add_test(test_integration_cable_drag_view_scroll
  SOURCES CableDragViewScrollTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process)

# The nodal canvas' zoom and position come back as saved, from the JSON and
# binary formats, whatever happened to the nodes since; older documents open
# centered on their nodes.
score_add_test(test_integration_nodal_viewport
  SOURCES NodalViewportTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process)

# An effect dropped on an interval: centered in its new nodal slot, which fits it.
score_add_test(test_integration_nodal_slot_placement
  SOURCES NodalSlotPlacementTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process)

# What the inspector shows for a process never shows as a window of its own
score_add_test(test_integration_inspector_no_window
  SOURCES InspectorNoWindowTest.cpp
  GUI
  PLUGINS score_plugin_nodal score_plugin_scenario score_lib_process)
if(TARGET score_plugin_clips)
  target_link_libraries(test_integration_inspector_no_window PRIVATE score_plugin_clips)
  target_compile_definitions(
    test_integration_inspector_no_window PRIVATE SCORE_TEST_HAS_CLIPS)
endif()

# The header of a node: propagation, host ports, double click on the name
score_add_test(test_integration_node_header
  SOURCES NodeHeaderTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_plugin_dataflow score_lib_process)
target_link_libraries(test_integration_node_header PRIVATE ${QT_PREFIX}::GuiPrivate)

# Beside the timeline, its overview scrolls it up and down
score_add_test(test_integration_timeline_minimap
  SOURCES TimelineMinimapTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_plugin_media score_lib_process)

# The Nodes view's overview, while some nodes are out of view
score_add_test(test_integration_nodal_overview
  SOURCES NodalOverviewTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process)

# Frame-step determinism across two processes: the same case rendered to the same
# frame index in two separate applications must be byte-identical.
# Skips (77) without the binary or the out-of-repo tests-scene corpus.
if(SCORE_HAS_SHELL_HARNESS)
  add_test(NAME test_frame_determinism
    COMMAND ${_display_wrapper} "${CMAKE_CURRENT_SOURCE_DIR}/golden-render/frame-determinism.sh"
    WORKING_DIRECTORY "${SCORE_ROOT_BINARY_DIR}")
  set_tests_properties(test_frame_determinism PROPERTIES
    SKIP_RETURN_CODE 77
    TIMEOUT 600
    RUN_SERIAL TRUE
    LABELS "gui"
    ENVIRONMENT "OSSIA_SCORE=${SCORE_ROOT_BINARY_DIR}/ossia-score")
  score_test_app_libpath(test_frame_determinism)

  # The immediate-cycle error names the Gfx processes of the cycle, not
  # "Gfx::filter_node".
  add_test(NAME test_integration_gfx_cycle_label
    COMMAND ${_display_wrapper} "${CMAKE_CURRENT_SOURCE_DIR}/gfx-cycle-label/gfx-cycle-label.sh"
    WORKING_DIRECTORY "${SCORE_ROOT_BINARY_DIR}")
  set_tests_properties(test_integration_gfx_cycle_label PROPERTIES
    SKIP_RETURN_CODE 77
    TIMEOUT 180
    RESOURCE_LOCK gpu
    LABELS "gui"
    ENVIRONMENT "OSSIA_SCORE=${SCORE_ROOT_BINARY_DIR}/ossia-score")
  score_test_app_libpath(test_integration_gfx_cycle_label)

  # Golden-image render regression, one ctest per backend class. Each renders the
  # pinned tests-scene corpus through the real binary and compares against the
  # SHARED golden set in golden-render/refs/ -- one golden per case, not one per
  # backend, so a regression on any single backend is condemned by the same
  # reference every other backend is held to. Skips (77) without the binary, the
  # out-of-repo tests-scene corpus, oscsend/ImageMagick/numpy, an X server for
  # the classes that need one, or a not-yet-generated reference set.
  #
  # The backend a run actually got is asserted, not assumed: a class that lands on
  # a different GPU or rasteriser fails as WRONG-BACKEND. Without that assertion a
  # run under QT_QPA_PLATFORM=offscreen falls back to the Null RHI backend and
  # still emits a plausible, perfectly reproducible, WRONG picture.
  # One ctest entry per (class, case) rather than per class: a case is ~20 s, and
  # a failure names the case it is instead of covering sixteen of them.
  foreach(_gr_backend nvidia nvidia-vulkan llvmpipe vulkan-lavapipe)
    string(REPLACE "-" "_" _gr_name "${_gr_backend}")
    set(_gr_cases_file "${CMAKE_CURRENT_SOURCE_DIR}/golden-render/cases-${_gr_backend}.txt")
    if(NOT EXISTS "${_gr_cases_file}")
      set(_gr_cases_file "${CMAKE_CURRENT_SOURCE_DIR}/golden-render/cases-llvmpipe.txt")
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_gr_cases_file}")
    file(STRINGS "${_gr_cases_file}" _gr_cases REGEX "^[A-Za-z0-9_-]+$")
    foreach(_gr_case ${_gr_cases})
      add_test(NAME test_golden_render_${_gr_name}.${_gr_case}
        COMMAND ${_display_wrapper} "${CMAKE_CURRENT_SOURCE_DIR}/golden-render/golden-render.sh"
                --backend ${_gr_backend} --cases ${_gr_case}
        WORKING_DIRECTORY "${SCORE_ROOT_BINARY_DIR}")
      set_tests_properties(test_golden_render_${_gr_name}.${_gr_case} PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 120
        RUN_SERIAL TRUE
        LABELS "gui;golden-render;gpu"
        REQUIRED_FILES
          "${CMAKE_CURRENT_SOURCE_DIR}/golden-render/compare.py;${CMAKE_CURRENT_SOURCE_DIR}/golden-render/assert-content.py"
        # OUT puts the run's PNGs -- and, on failure, diff/<case>.{golden,actual,diff}.png
        # -- in the build tree instead of /tmp, so CI can collect them.
        ATTACHED_FILES_ON_FAIL
          "${CMAKE_CURRENT_BINARY_DIR}/golden-artifacts/${_gr_backend}/diff"
        ENVIRONMENT "OSSIA_SCORE=${SCORE_ROOT_BINARY_DIR}/ossia-score;OUT=${CMAKE_CURRENT_BINARY_DIR}/golden-artifacts/${_gr_backend}")
      score_test_app_libpath(test_golden_render_${_gr_name}.${_gr_case})
    endforeach()
  endforeach()
endif()


# The scene testers need the producers their `Wire:` clauses name — Primitive
# cube, Camera, DirectionalLight — which are halp processes in
# score_plugin_threedim, wrapped into score::gfx nodes by oscr::GfxNode<T>. The
# plugin is built with hidden visibility, so (exactly as tests/threedim and
# tests/unit already do) the specific engine .cpp files are compiled straight
# into the test target and the plugin's own include set is pulled in via its
# INCLUDE_DIRECTORIES property. score::gfx::ScenePreprocessorNode and
# oscr::CustomGfxNodeBase are exported by score_plugin_gfx / score_plugin_avnd,
# so those come from the link.
if(TARGET score_plugin_threedim AND TARGET score_plugin_avnd)
  set(_3d "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-threedim/Threedim")
  score_plugin_hidden_sources(_sweep_scene_hidden
      "${_3d}/Camera.cpp"
      "${_3d}/Light.cpp"
      "${_3d}/Primitive.cpp")
  score_add_test(test_integration_shader_sweep_scene
    SOURCES
      ShaderSweepScene.cpp
      ${_sweep_scene_hidden}
    GUI
    PLUGINS score_plugin_gfx score_plugin_avnd score_lib_process)
  target_include_directories(test_integration_shader_sweep_scene
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../fixtures")
  target_include_directories(test_integration_shader_sweep_scene SYSTEM PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-threedim"
    "${SCORE_ROOT_BINARY_DIR}/src/plugins/score-plugin-threedim"
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-gfx"
    "${SCORE_ROOT_BINARY_DIR}/src/plugins/score-plugin-gfx"
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-avnd"
    "${SCORE_ROOT_BINARY_DIR}/src/plugins/score-plugin-avnd"
    $<TARGET_PROPERTY:score_plugin_threedim,INCLUDE_DIRECTORIES>
    $<TARGET_PROPERTY:score_plugin_avnd,INCLUDE_DIRECTORIES>
    $<TARGET_PROPERTY:score_plugin_gfx,INCLUDE_DIRECTORIES>)
endif()

# Encoder matrix: renders through each available graphics API
# (SCORE_TEST_API=opengl|vulkan) and byte-checks the outputs. Registered GUI
# (-> LABELS gui) because GL/Vulkan context creation needs a windowing system;
# exclude with `ctest -LE gui` on displayless machines. Works under static
# plugins too: score_add_test's GUI path links the whole SCORE_PLUGINS_LIST
# there (cmake/ScoreTests.cmake), which is the same remedy EncoderTester gets
# from score_link_plugins_for_static.
if(TARGET score_plugin_gfx)
  score_add_test(test_integration_encoder_matrix
    SOURCES EncoderMatrixTest.cpp
    GUI
    PLUGINS score_plugin_gfx score_plugin_media)
  # GL drivers (llvmpipe in particular) leak internally; don't let LSAN turn
  # that into a test failure.
  set_tests_properties(test_integration_encoder_matrix PROPERTIES
    ENVIRONMENT "SCORE_AUDIO_BACKEND=dummy;ASAN_OPTIONS=detect_leaks=0:halt_on_error=0")
endif()

# On-demand frame stepping: renderFrames / grabFrame / setStepRate and the
# synthetic step clock. Drives the application binary because the mechanism only
# exists inside a real gfx document, and uses separate processes because anything
# cached in one would hide the nondeterminism it looks for. Needs a real display:
# the offscreen QPA has no GL and reads back a flat colour.
if(TARGET score AND TARGET score_plugin_gfx AND NOT EMSCRIPTEN)
  score_add_test(test_integration_frame_determinism
    SOURCES FrameDeterminismTest.cpp
    GUI
    LIBS ${QT_PREFIX}::Gui)
  target_compile_definitions(test_integration_frame_determinism PRIVATE
    "SCORE_APP_BINARY=\"$<TARGET_FILE:score>\""
    "GFX_TEST_CORPUS_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/../gfx/corpus\"")
  set_tests_properties(test_integration_frame_determinism PROPERTIES
    TIMEOUT 1800 RESOURCE_LOCK gpu LABELS "gui")
endif()

# A gfx process inside a sub-interval of the document's own Scenario.1
# starts and stops cleanly during playback: three-phase pixel oracle (baseline
# "renders nothing" / magenta / EXACTLY back to baseline) plus the
# SCORE_GFX_TRACE GFX-EDGES half proving both transitions were consumed
# incrementally (full=0, edge set grows at t1 and shrinks at t2). Drives the
# application binary; SKIPs itself when the binary, the corpus or a display is
# missing.
if(TARGET score AND TARGET score_plugin_gfx AND NOT EMSCRIPTEN)
  score_add_test(test_integration_gfx_nested_interval
    SOURCES GfxNestedIntervalTest.cpp
    GUI
    LIBS ${QT_PREFIX}::Gui)
  target_compile_definitions(test_integration_gfx_nested_interval PRIVATE
    "SCORE_APP_BINARY=\"$<TARGET_FILE:score>\""
    "GFX_TEST_CORPUS_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/../gfx/corpus\"")
  set_tests_properties(test_integration_gfx_nested_interval PROPERTIES
    TIMEOUT 600 RUN_SERIAL TRUE LABELS "gui;timing")
endif()

# A light added or removed mid-render changes the frame, and only that.
# Adds the Light process and its cable live during playback, then removes it,
# and requires the frame to return byte-for-byte; the SCORE_GFX_TRACE half
# proves both transitions were consumed incrementally.
if(TARGET score AND TARGET score_plugin_gfx AND TARGET score_plugin_threedim
   AND NOT EMSCRIPTEN)
  score_add_test(test_integration_gfx_light_live
    SOURCES GfxLightLiveTest.cpp
    GUI
    LIBS ${QT_PREFIX}::Gui)
  target_compile_definitions(test_integration_gfx_light_live PRIVATE
    "SCORE_APP_BINARY=\"$<TARGET_FILE:score>\"")
  set_tests_properties(test_integration_gfx_light_live PROPERTIES
    TIMEOUT 600 RESOURCE_LOCK gpu LABELS "gui")
endif()

# The T-A scene assembly chain renders a lit model -- closed-form
# bright/dark inequality across the lit and unlit faces, difference oracle
# light-on vs light-off, exact clear colour in the background, non-uniform
# frame. Drives the application binary; SKIPs without a display, the asset or
# the threedim processes.
if(TARGET score AND TARGET score_plugin_gfx AND TARGET score_plugin_threedim
   AND NOT EMSCRIPTEN)
  score_add_test(test_integration_threedim_lit_scene
    SOURCES ThreedimLitSceneTest.cpp
    GUI
    LIBS ${QT_PREFIX}::Gui)
  target_compile_definitions(test_integration_threedim_lit_scene PRIVATE
    "SCORE_APP_BINARY=\"$<TARGET_FILE:score>\""
    "GFX_TEST_CORPUS_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/../gfx/corpus\"")
  set_tests_properties(test_integration_threedim_lit_scene PROPERTIES
    TIMEOUT 900 RESOURCE_LOCK gpu LABELS "gui")
endif()

# A decoded video frame textures 3D geometry -- the frame index visible
# ON the geometry advances 1:1 with the decoder, and a still frame is exact
# where the geometry is axis-aligned and unscaled. Drives the application
# binary; SKIPs without a display, libav or the threedim processes.
if(TARGET score AND TARGET score_plugin_gfx AND TARGET score_plugin_media
   AND NOT EMSCRIPTEN)
  score_add_test(test_integration_gfx_video_on_geometry
    SOURCES GfxVideoOnGeometryTest.cpp
    GUI
    LIBS ${QT_PREFIX}::Gui)
  target_compile_definitions(test_integration_gfx_video_on_geometry PRIVATE
    "SCORE_APP_BINARY=\"$<TARGET_FILE:score>\""
    "GFX_TEST_CORPUS_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/../gfx/corpus\"")
  set_tests_properties(test_integration_gfx_video_on_geometry PROPERTIES
    TIMEOUT 900 RESOURCE_LOCK gpu LABELS "gui")
endif()

# Manual tool (not a ctest): enumerate and live-preview every registered
# object.  Run:  <build>/tests/integration/ObjectGallery --list
#          or:  cd <build> && ./tests/integration/ObjectGallery --filter camera
add_executable(ObjectGallery "${CMAKE_CURRENT_SOURCE_DIR}/ObjectGallery.cpp")
target_include_directories(ObjectGallery PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/tests/fixtures")
target_link_libraries(ObjectGallery PRIVATE
  score_lib_base
  score_plugin_scenario score_plugin_engine score_plugin_gfx
  score_plugin_deviceexplorer score_lib_process score_lib_device
  ${QT_PREFIX}::Core ${QT_PREFIX}::Gui ${QT_PREFIX}::Widgets
  ${QT_PREFIX}::Network ${QT_PREFIX}::Xml)
score_link_plugins_for_static(ObjectGallery)
setup_score_common_exe_features(ObjectGallery)
enable_minimal_qt_plugins(ObjectGallery 1)
set_target_properties(ObjectGallery PROPERTIES FOLDER "Tests")

# Splat ports stay stable across save/reload
# (score_plugin_threedim is discovered dynamically at runtime).
score_add_test(test_regression_splat_reload
  SOURCES RegressionSplatReloadTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process)
# ...and the two render-regression sweeps built on it. Both need a real X
# display (llvmpipe over GLX) and skip with 77 without one; csf-sweep also
# needs the out-of-repo shader corpus, keyed off SCORE_SHADER_LIBRARY_DIR
# like the other shader sweeps. Labelled "gui" so display-less CI can gate
# them out, RUN_SERIAL because each spawns a full GL app per case.
if(SCORE_HAS_SHELL_HARNESS)
foreach(sweep object_render_sweep:render-sweep.sh object_csf_sweep:csf-sweep.sh)
  string(REPLACE ":" ";" _s "${sweep}")
  list(GET _s 0 _sweep_name)
  list(GET _s 1 _sweep_script)
  add_test(NAME test_integration_${_sweep_name}
    COMMAND ${_display_wrapper} "${CMAKE_CURRENT_SOURCE_DIR}/${_sweep_script}"
    WORKING_DIRECTORY "${SCORE_ROOT_BINARY_DIR}")
  set_tests_properties(test_integration_${_sweep_name} PROPERTIES
    SKIP_RETURN_CODE 77
    TIMEOUT 7200
    RUN_SERIAL TRUE
    LABELS "gui;sweep"
    ENVIRONMENT "OBJECT_GALLERY=$<TARGET_FILE:ObjectGallery>;SCORE_AUDIO_BACKEND=dummy;ASAN_OPTIONS=detect_leaks=0:halt_on_error=0")
endforeach()
endif()





# Live graph mutation DURING execution, one ctest entry per scenario. Each
# builds a small ISF scene, plays it headless, and injects mutations over OSC
# while frames flow -- process add/remove storms, cable storms, undo/redo
# storms, transport storms, and window resize/full-screen storms.
#
# Every path is derived from the tree, and the shader corpus is the in-repo one.
#
# The sweep runs on a real X server (Xvfb, else Xephyr) with QT_QPA_PLATFORM=xcb,
# and grabs through the window's own swap chain rather than the desktop, so a
# grab shows what the scene rendered and not whatever is in front of the window.
#
# window-storm additionally drives the Window device's parameter tree while the
# scene plays; it is the only entry here that covers GfxContext's clock and
# updateGraph() between the window and the graph.
#
# camera-storm and ndi-storm run that identical viewport storm with a real
# streaming device as the source instead of an ISF, so a failure in one of them
# but not in window-storm belongs to the device rather than to the storm. Both
# skip with a printed reason when the device is absent (no /dev/video*, no
# libndi); a bench machine sets SCORE_REQUIRE_DEVICES=1 to turn that into a
# failure. ndi-storm needs no external sender: score sends and receives its own
# stream over localhost, covering both NDI nodes at once.
#
# Keep the coverage gate as it is. A build where the device plugin is absent
# renders the disconnected-input fallback -- 24% of the frame, the rest black --
# and the gate is what tells a real device frame from that fallback rather than
# passing it as "non-blank".
if(SCORE_HAS_SHELL_HARNESS)
  foreach(_le_scen baseline add-remove-storm cable-storm undo-redo-during-play
                   transport-storm mixed-chaos window-storm scene-storm
                   camera-storm ndi-storm)
    add_test(NAME test_live_edit.${_le_scen}
      COMMAND ${_display_wrapper} "${CMAKE_CURRENT_SOURCE_DIR}/live-edit-sweep.sh" ${_le_scen}
      WORKING_DIRECTORY "${SCORE_ROOT_BINARY_DIR}")
    set_tests_properties(test_live_edit.${_le_scen} PROPERTIES
      SKIP_RETURN_CODE 77
      # Above live-edit-sweep.sh's own `timeout --foreground 150`, so the harness
      # reaches its verdict instead of ctest killing it first and reporting a bare
      # Timeout.
      TIMEOUT 240
      RUN_SERIAL TRUE
      LABELS "live-edit;gpu"
      ENVIRONMENT "OSSIA_SCORE=${SCORE_ROOT_BINARY_DIR}/ossia-score")
    score_test_app_libpath(test_live_edit.${_le_scen})
  endforeach()
endif()


# Resource/leak/lifetime soak.
# Creates+destroys 4 gfx processes/cycle during playback via the JS harness and
# asserts exit 0, ASAN-clean, and stable RSS/fd/process counts.
#
# Criterion 7, post-warmup RSS slope, budgets 40 KB/cycle. Do not raise the
# budget -- it is doing its job.
#
# EXPECTED-RED now on criterion 5, the final grab, and for a fully traced
# reason that is NOT a leak: grabTo drives its readback with a loop that calls
# QCoreApplication::processEvents(). At 150 cycles the document is heavy enough
# that a frame costs ~0.25 s, so the 60-iteration loop spans ~15 s -- exactly
# the harness's patience -- and the pump therefore dispatches the harness's own
# queued Score.stop() *inside* the grab. Stopping execution destroys the
# persistent ISF's executor node, which unregisters its gfx node; the Window
# loses its only producer, RenderList::renderers falls 2 -> 1,
# ScreenNode::onRendererChange gates on size() > 1 and sets canRender = false,
# and the frame the grab is waiting for never arrives. At 3 cycles the readback
# lands on iteration 0 and the test passes. The defect is that a capture
# routine which re-enters the event loop can be dismantled by what it
# dispatches; the s_grabbing guard in Gfx/WindowDevice.cpp stops recursion but
# not teardown.
# Deterministic-headless -> CI-able. Self-serializes on /tmp/score-harness.lock.
if(SCORE_HAS_SHELL_HARNESS)
  add_test(NAME test_gfx_soak
    COMMAND ${_display_wrapper} "${CMAKE_CURRENT_SOURCE_DIR}/gfx-soak/soak-leak.sh" 300
    WORKING_DIRECTORY "${SCORE_ROOT_BINARY_DIR}")
  set_tests_properties(test_gfx_soak PROPERTIES
    SKIP_RETURN_CODE 77
    TIMEOUT 1200
    RUN_SERIAL TRUE
    ENVIRONMENT "OSSIA_SCORE=${SCORE_ROOT_BINARY_DIR}/ossia-score")
  score_test_app_libpath(test_gfx_soak)
endif()



# Timeline-driven scenario.
# Seeks an automation ramp with OSC /transport, pausing + grabbing at fixed
# positions, and asserts the rendered frame mean == position/duration.
# Deterministic-headless -> CI-able. Self-serializes on /tmp/score-harness.lock.
if(SCORE_HAS_SHELL_HARNESS)
  add_test(NAME test_timeline_scenario_ramp
    COMMAND ${_display_wrapper} "${CMAKE_CURRENT_SOURCE_DIR}/timeline-scenarios/timeline-scenario.sh"
    WORKING_DIRECTORY "${SCORE_ROOT_BINARY_DIR}")
  set_tests_properties(test_timeline_scenario_ramp PROPERTIES
    SKIP_RETURN_CODE 77
    TIMEOUT 600
    RUN_SERIAL TRUE
    ENVIRONMENT "OSSIA_SCORE=${SCORE_ROOT_BINARY_DIR}/ossia-score")
  score_test_app_libpath(test_timeline_scenario_ramp)
endif()



# TEXT node render validation (depends on the scene render path). One llvmpipe
# app run under an Xvfb the harness starts itself (falling back to $DISPLAY,
# SKIPping with neither). The renderer QRhi reports is asserted to be llvmpipe
# and a Null backend fails the run: under QT_QPA_PLATFORM=offscreen there is no
# GL at all, QRhi falls back to Null, and its Qt::yellow texture fill satisfies
# most of the value assertions below.
# Grabs the
# Gfx::Text process with DEFAULT controls (off-screen-default visibility
# regression), then live-edits text/font/size/position/scale/color over OSC
# /script and asserts pixel VALUES per case (analyze.py: coverage, bbox
# ordering across sizes, centroid movement, channel dominance, blank empty
# string, unicode/CJK/tofu/2000-char edge cases) + golden refs for the
# stable subset (text-render/refs, backend-independent, compare.py profile
# shared; regenerate with text-render.sh --update-refs -- double-render
# self-consistency).
# SKIPs (77) without deps.
if(SCORE_HAS_SHELL_HARNESS)
  add_test(NAME test_text_render
    COMMAND ${_display_wrapper} "${CMAKE_CURRENT_SOURCE_DIR}/text-render/text-render.sh"
    WORKING_DIRECTORY "${SCORE_ROOT_BINARY_DIR}")
  set_tests_properties(test_text_render PROPERTIES
    SKIP_RETURN_CODE 77
    TIMEOUT 900
    RUN_SERIAL TRUE
    REQUIRED_FILES
      "${CMAKE_CURRENT_SOURCE_DIR}/text-render/analyze.py;${CMAKE_CURRENT_SOURCE_DIR}/golden-render/compare.py"
    ATTACHED_FILES_ON_FAIL
      "${CMAKE_CURRENT_BINARY_DIR}/golden-artifacts/text-render/diff"
    ENVIRONMENT "OSSIA_SCORE=${SCORE_ROOT_BINARY_DIR}/ossia-score;OUT=${CMAKE_CURRENT_BINARY_DIR}/golden-artifacts/text-render")
  score_test_app_libpath(test_text_render)
endif()

# Headless end of playback: a 3 s document played with --no-gui --autoplay must
# survive reaching its end, where no GUI Actions::Stop exists to look up.
if(SCORE_HAS_SHELL_HARNESS)
  add_test(NAME test_headless_end
    COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/headless-end/headless-end.sh"
    WORKING_DIRECTORY "${SCORE_ROOT_BINARY_DIR}")
  set_tests_properties(test_headless_end PROPERTIES
    SKIP_RETURN_CODE 77
    TIMEOUT 300
    RUN_SERIAL TRUE
    REQUIRED_FILES "${CMAKE_CURRENT_SOURCE_DIR}/headless-end/headless-end.js"
    ENVIRONMENT "OSSIA_SCORE=${SCORE_ROOT_BINARY_DIR}/ossia-score;OUT=${CMAKE_CURRENT_BINARY_DIR}/headless-end")
  score_test_app_libpath(test_headless_end)
endif()

# Offscreen-teardown regression: a full-app offscreen
# render followed by /stop + /exit must exit 0, not segfault on a freed node.
# The script serializes itself on /tmp/score-harness.lock (shared output dirs).
if(SCORE_HAS_SHELL_HARNESS)
  add_test(NAME test_regression_offscreen_teardown
    COMMAND ${_display_wrapper} "${CMAKE_CURRENT_SOURCE_DIR}/offscreen-teardown-regression.sh"
    WORKING_DIRECTORY "${SCORE_ROOT_BINARY_DIR}")
  set_tests_properties(test_regression_offscreen_teardown PROPERTIES
    SKIP_RETURN_CODE 77
    TIMEOUT 600
    RUN_SERIAL TRUE
    ENVIRONMENT "SCORE_BIN=${SCORE_ROOT_BINARY_DIR}/ossia-score")
endif()



# Video decode-correctness matrix: every SOFTWARE-
# decodable pixel format in Gfx/Graph/decoders is encoded as a known pattern
# (ffprobe-verified pix_fmt), played through VideoDecoderTester with
# --expect/--psnr, and the rendered RGBA is asserted against ffmpeg's own
# decode of the same clip (per-format PSNR bound), plus truncated/garbage
# fuzz clips asserting they are rejected. Needs an X display (llvmpipe over
# GLX — the Qt 6.4 offscreen QPA has no headless GL/Vulkan): labeled gui,
# skips (77) without ffmpeg/tester/display. Each tester run self-serializes
# on /tmp/score-harness.lock.
if(SCORE_VIDEO_TESTER)
  add_test(NAME test_video_decode_correctness
    COMMAND ${_display_wrapper} "${CMAKE_CURRENT_SOURCE_DIR}/video-decode-correctness.sh"
    WORKING_DIRECTORY "${SCORE_ROOT_BINARY_DIR}")
  set_tests_properties(test_video_decode_correctness PROPERTIES
    SKIP_RETURN_CODE 77
    TIMEOUT 3600
    RUN_SERIAL TRUE
    LABELS "gui"
    ENVIRONMENT "VIDEO_TESTER=${SCORE_ROOT_BINARY_DIR}/VideoDecoderTester;SCORE_AUDIO_BACKEND=dummy;ASAN_OPTIONS=detect_leaks=0:halt_on_error=0:handle_segv=1:detect_odr_violation=0:protect_shadow_gap=0")
endif()

# End-to-end threedim asset renders against visually-validated goldens
# (tests/integration/ThreedimRenderTest.cpp). Drives the real ossia-score
# binary over OSC, on ports picked for each launch.
score_add_test(test_integration_threedim_render
  SOURCES ThreedimRenderTest.cpp
  GUI
  PLUGINS score_lib_base)
target_compile_definitions(test_integration_threedim_render PRIVATE
  "SCORE_APP_BINARY=\"$<TARGET_FILE:score>\""
  "THREEDIM_RENDER_REFS_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/threedim-render/refs\""
  # The one comparator. Every golden threshold in the tree is defined in this
  # file and nowhere else; the C++ helper calls it rather than reimplementing
  # the metrics. See tests/integration/GoldenImage.hpp.
  "GOLDEN_COMPARE_PY=\"${CMAKE_CURRENT_SOURCE_DIR}/golden-render/compare.py\""
  # Failure artifacts (golden / actual / diff, named after the case) land in
  # the build tree so a CI failure is diagnosable without a local repro.
  "GOLDEN_ARTIFACT_DIR=\"${CMAKE_CURRENT_BINARY_DIR}/golden-artifacts\""
  "GFX_TEST_CORPUS_DIR=\"${SCORE_ROOT_SOURCE_DIR}/tests/gfx/corpus\"")
set_tests_properties(test_integration_threedim_render PROPERTIES
  RESOURCE_LOCK gpu
  TIMEOUT 900
  ATTACHED_FILES_ON_FAIL
    "${CMAKE_CURRENT_BINARY_DIR}/golden-artifacts/threedim-render"
  REQUIRED_FILES
    "${CMAKE_CURRENT_SOURCE_DIR}/threedim-render/fetch-real-assets.sh")

score_add_test(test_integration_port_value_restore
  SOURCES PortValueRestoreTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_media)

# A document saved before an avendish process gained a port: the port comes
# back at its default, the saved ones keep their data, and nothing is printed.
if(TARGET score_plugin_ui)
  score_add_test(test_integration_avnd_port_drift
    SOURCES AvndPortDriftTest.cpp
    GUI
    PLUGINS score_plugin_scenario score_lib_process score_plugin_ui)
endif()

# A cable let go of over an interval: the process picked for it, cabled to the
# port and placed at the drop without covering other nodes.
if(TARGET score_plugin_fx)
  score_add_test(test_integration_port_drop_in_interval
    SOURCES PortDropInIntervalTest.cpp
    APP
    PLUGINS score_plugin_scenario score_lib_process score_plugin_dataflow score_plugin_fx)
endif()

if(TARGET score_plugin_midi AND TARGET score_plugin_nodal AND TARGET score_plugin_fx)
  score_add_test(test_integration_pattern_automation
    SOURCES PatternAutomationTest.cpp
    GUI
    PLUGINS score_plugin_scenario score_lib_process score_plugin_dataflow
            score_plugin_automation score_plugin_curve score_plugin_library
            score_plugin_midi score_plugin_nodal score_plugin_engine score_plugin_fx)
endif()

# Alt while dropping into a scenario gives the created interval a start-on-play
# trigger, like a double-click, and a single undo removes the whole drop; ports
# and presets, always dropped in the void, get it without Alt.
score_add_test(test_integration_drop_start_on_play
  SOURCES DropStartOnPlayTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_dataflow
          score_plugin_automation score_plugin_library)

# A .scp file dropped in the scenario or on a box: its <PRESET>: paths name
# the files next to it, as when the library reads it.
if(TARGET score_plugin_fx)
  score_add_test(test_integration_preset_file_drop
    SOURCES PresetFileDropTest.cpp
    GUI
    PLUGINS score_plugin_fx score_plugin_scenario score_lib_process score_plugin_dataflow)

  # What a preset does with the files it uses: copied with it or named where they
  # are, and the question asked for it.
  score_add_test(test_integration_preset_files
    SOURCES PresetFilesTest.cpp
    GUI
    PLUGINS score_plugin_library score_plugin_nodal score_plugin_scenario
            score_plugin_avnd score_plugin_fx score_lib_process)
endif()

# A file dragged onto a node, its port or its file control: refused when the
# process does not take it or two file controls could, else in the process in
# one undo step; a node that takes no file is still replaced as before.
if(TARGET score_plugin_media)
  score_add_test(test_integration_file_drop_on_node
    SOURCES FileDropOnNodeTest.cpp
    GUI
    PLUGINS score_plugin_scenario score_plugin_media score_plugin_dataflow
            score_lib_process)
endif()

# Dragging the start of an interval moves it whole, or resizes it with Shift
# held: the modifiers held decide, whichever widget got their key events.
score_add_test(test_integration_scenario_lock_modifier
  SOURCES ScenarioLockModifierTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process)

# Appending a process after an audio outlet hands over its routing state, and
# the cable commands restore the propagation they saved instead of forcing it on.
# A process pasted into a box keeps its content's dates: Ctrl+V does not
# squeeze a piano roll into a shorter box.
if(TARGET score_plugin_midi)
  # A process moved into a box of the scenario: by its slot header in the full
# view of its own box, or from the object list.
score_add_test(test_integration_process_move_drop
  SOURCES ProcessMoveDropTest.cpp
  APP
  PLUGINS score_plugin_scenario score_lib_process score_plugin_midi)
target_link_libraries(
  test_integration_process_move_drop PRIVATE ${QT_PREFIX}::GuiPrivate)
if(TARGET score_plugin_clips)
  target_link_libraries(test_integration_process_move_drop PRIVATE score_plugin_clips)
  target_compile_definitions(test_integration_process_move_drop PRIVATE SCORE_TEST_HAS_CLIPS)
endif()
score_add_test(test_integration_process_move_drop_gui
  SOURCES ProcessMoveDropGuiTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_midi)

score_add_test(test_integration_magnetism_button
  SOURCES MagnetismButtonTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_engine)

score_add_test(test_integration_box_border
  SOURCES BoxBorderTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_automation score_plugin_fx
          score_plugin_avnd)

score_add_test(test_integration_empty_place
  SOURCES EmptyPlaceTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_midi score_plugin_library)

score_add_test(test_integration_snippet_drop
  SOURCES SnippetDropTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_automation
          score_plugin_library)

score_add_test(test_integration_slot_header_zoom
  SOURCES SlotHeaderZoomTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_midi)

if(TARGET score_plugin_automation AND TARGET score_plugin_gfx)
  # Layer views with drops of their own: what they accept, what they leave.
  score_add_test(test_integration_layer_view_drop
    SOURCES LayerViewDropTest.cpp
    GUI
    PLUGINS score_plugin_scenario score_lib_process score_plugin_midi
            score_plugin_automation score_plugin_media score_plugin_gfx)
endif()

score_add_test(test_integration_process_paste_duration
    SOURCES ProcessPasteDurationTest.cpp
    GUI
    PLUGINS score_plugin_scenario score_lib_process score_plugin_midi)
endif()

score_add_test(test_integration_audio_outlet_chaining
  SOURCES AudioOutletChainingTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_media)

# Delete and Shift+Delete on processes in chains: sub-chains relinked as a
# whole, no duplicate cable, the tail's propagation and address handed back.
score_add_test(test_integration_process_removal
  SOURCES ProcessRemovalTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_media
          score_plugin_dataflow)

# The ports in the inspector and in the audio output panel: their cables, when
# those cables keep the address from being used, the texture settings drawer.
set(_port_inspector_plugins
    score_plugin_scenario score_lib_process score_plugin_media score_plugin_dataflow
    score_plugin_engine)
if(TARGET score_plugin_gfx)
  list(APPEND _port_inspector_plugins score_plugin_gfx)
endif()
if(TARGET score_plugin_avnd)
  list(APPEND _port_inspector_plugins score_plugin_avnd)
endif()
if(TARGET score_plugin_fx)
  list(APPEND _port_inspector_plugins score_plugin_fx)
endif()
if(TARGET score_plugin_js)
  list(APPEND _port_inspector_plugins score_plugin_js)
endif()
score_add_test(test_integration_port_inspector
  SOURCES PortInspectorTest.cpp
  GUI
  PLUGINS ${_port_inspector_plugins})

# A change of the ports of a process only touches their rows in its inspector.
score_add_test(test_integration_port_list
  SOURCES PortListTest.cpp
  GUI
  PLUGINS ${_port_inspector_plugins})

# Process inspectors at narrow to wide and short to tall sizes: no row overlaps
# another or is stretched, and the list of ports stays reachable.
if(TARGET score_plugin_dataset AND TARGET score_plugin_automation
   AND TARGET score_plugin_fx AND TARGET score_plugin_js AND TARGET score_plugin_faust)
  score_add_test(test_integration_process_inspector_layout
    SOURCES ProcessInspectorLayoutTest.cpp
    GUI
    PLUGINS score_plugin_scenario score_lib_process score_lib_inspector
            score_plugin_dataset score_plugin_automation score_plugin_fx
            score_plugin_avnd score_plugin_js score_plugin_faust)
endif()

# The ports added to a Nodal process, and the cables of an inlet, edited from the
# inspector; the blocks of these ports in the patch follow.
if(TARGET score_plugin_nodal)
  score_add_test(test_integration_port_editing
    SOURCES PortEditingTest.cpp
    GUI
    PLUGINS score_plugin_scenario score_lib_process score_plugin_dataflow
            score_plugin_nodal)
endif()

# score's video output against gstreamer consumers of several shapes. Needs the
# PipewirePublish tool, which only exists when the pipewire tester is built.
if(SCORE_HAS_SHELL_HARNESS AND TARGET PipewirePublish)
  add_test(NAME test_integration_pipewire_gst_matrix
    COMMAND ${_display_wrapper}
            "${CMAKE_CURRENT_SOURCE_DIR}/pipewire-gst-matrix.sh" --seconds 3
    WORKING_DIRECTORY "${SCORE_ROOT_BINARY_DIR}")
  set_tests_properties(test_integration_pipewire_gst_matrix PROPERTIES
    SKIP_RETURN_CODE 77
    TIMEOUT 900
    RUN_SERIAL TRUE
    LABELS "gui;pipewire;media"
    ENVIRONMENT "SCORE_BUILD=${SCORE_ROOT_BINARY_DIR}")
endif()

# Score.enumerateDevices(protocols): only the protocols asked for are asked for
# their enumerators. Registers two probe protocols of its own and counts the
# getEnumerators() calls, so the skip is checked directly rather than inferred
# from the results. A static build links every plug-in, so the test leaves only
# its probes in the protocol list while it runs: the no-argument case cannot
# reach a camera or an NDI discovery.
score_add_test(test_integration_js_enumerate_protocols
  SOURCES JsEnumerateProtocolsTest.cpp
  GUI
  PLUGINS score_plugin_js score_plugin_deviceexplorer score_lib_device
  LIBS ${QT_PREFIX}::Qml)
set_tests_properties(test_integration_js_enumerate_protocols PROPERTIES
  TIMEOUT 120 LABELS "integration;device")

# The same contract through the declarative API, where QML and not the author
# picks the order the properties are written in. One probe protocol blocks for
# seconds, standing in for the Windows COM/RPC wait, so entering a protocol the
# enumerator was not asked for shows up in the wall clock.
score_add_test(test_integration_js_qml_enumerator_order
  SOURCES JsQmlEnumeratorOrderTest.cpp
  GUI
  PLUGINS score_plugin_js score_plugin_deviceexplorer score_lib_device
  LIBS ${QT_PREFIX}::Qml)
set_tests_properties(test_integration_js_qml_enumerator_order PROPERTIES
  TIMEOUT 120 LABELS "integration;device")

# The spatialization device's source offset, read off a loopback UDP socket:
# what SpatGRIS / ADM-OSC / SPAT actually put in the packet. Only the protocol
# headers are needed, so this links no plug-in.
if(TARGET score_addon_spatgris)
  score_add_test(test_integration_spatgris_source_offset
    SOURCES SpatGrisSourceOffsetTest.cpp
    LIBS ossia)
  target_include_directories(test_integration_spatgris_source_offset PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/addons/score-addon-spatgris"
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/libossia/3rdparty/oscpack")
  set_tests_properties(test_integration_spatgris_source_offset PROPERTIES
    TIMEOUT 60 LABELS "integration;device")
endif()

# The shell harnesses register themselves with add_test() rather than through
# score_add_test(), so they get none of its environment. Each starts a score
# process that can be killed mid-document, which leaves the document in the
# crash-recovery list the developer's next real session offers to restore: give
# them a temp directory of their own so that list is not the one score reads.
get_property(_integration_tests DIRECTORY PROPERTY TESTS)
get_property(_score_registered GLOBAL PROPERTY SCORE_TEST_TARGET_REGISTRY)
foreach(_t ${_integration_tests})
  if(NOT "${_t}" IN_LIST _score_registered)
    set_property(TEST ${_t} APPEND PROPERTY
      ENVIRONMENT_MODIFICATION ${SCORE_TEST_HARNESS_ENVIRONMENT})
  endif()
endforeach()

if(TARGET score_plugin_avnd AND TARGET score_plugin_engine)
  score_add_test(test_integration_scriptable_dynamic_ports
    SOURCES ScriptableDynamicPortsTest.cpp
    GUI
    PLUGINS score_plugin_avnd score_plugin_automation score_plugin_js score_plugin_engine
            score_plugin_scenario score_lib_process)
  target_include_directories(test_integration_scriptable_dynamic_ports PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish")
endif()

if(TARGET score_plugin_fx AND TARGET score_plugin_protocols)
  score_add_test(test_integration_scriptable_interactions
    SOURCES ScriptableInteractionsTest.cpp
    GUI
    PLUGINS score_plugin_fx score_plugin_protocols score_plugin_engine
            score_plugin_deviceexplorer score_plugin_scenario score_lib_process)
endif()

# The Asset Loader's file port reads binary assets byte for byte (.splat
# rows containing 0x0D) through oscr::loadRawfile, and a CRLF .obj still parses.
if(TARGET score_plugin_threedim AND TARGET score_plugin_media AND TARGET score_plugin_avnd)
  set(_albb_src "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-threedim/Threedim")
  set(_albb_libs fastgltf spz)
  if(TARGET test_unit_threedim_3rdparty)
    list(PREPEND _albb_libs test_unit_threedim_3rdparty)
  endif()
  score_plugin_hidden_sources(_albb_hidden
      "${_albb_src}/AssetLoader.cpp"
      "${_albb_src}/GltfParser.cpp" "${_albb_src}/MorphTargets.cpp"
      "${_albb_src}/FbxParser.cpp"
      "${_albb_src}/TinyObj.cpp"
      "${_albb_src}/Ply.cpp"
      "${_albb_src}/VcgImporters.cpp"
      "${_albb_src}/SceneFromMeshes.cpp"
      "${_albb_src}/PrimitiveCloud/PlyParser.cpp"
      "${_albb_src}/PrimitiveCloud/SplatBinary.cpp"
      "${_albb_src}/PrimitiveCloud/SpzCodec.cpp"
      "${_albb_src}/PrimitiveCloud/SceneFromCloud.cpp"
      "${_albb_src}/PrimitiveCloud/FormatOverride.cpp")
  score_add_test(test_integration_asset_loader_binary_bytes
    SOURCES AssetLoaderBinaryBytes.cpp ${_albb_hidden}
    APP
    PLUGINS score_plugin_scenario score_plugin_media score_plugin_avnd
            score_plugin_threedim score_plugin_gfx score_lib_process
    LIBS ${_albb_libs} "${QT_PREFIX}::Gui")
  target_include_directories(test_integration_asset_loader_binary_bytes SYSTEM PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/vcglib"
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/eigen")
endif()

# Score.setValue against the kind of port it lands on (Bool/Int/VecN coercion,
# plain value inlets), and a texture inlet's renderSize written from a script.
if(TARGET score AND NOT EMSCRIPTEN)
  score_add_test(test_integration_js_setvalue_port_kinds
    SOURCES JsSetValuePortKindsTest.cpp)
  target_compile_definitions(test_integration_js_setvalue_port_kinds PRIVATE
    "SCORE_APP_BINARY=\"$<TARGET_FILE:score>\""
    "GFX_TEST_CORPUS_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/../gfx/corpus\"")
  set_tests_properties(test_integration_js_setvalue_port_kinds PROPERTIES
    TIMEOUT 900 RESOURCE_LOCK gpu)
endif()

# Stepped rendering owns TIME/TIMEDELTA even when execution ticks land between
# steps, and the offscreen grab is InputWidth x InputHeight whatever size
# the saved device tree carries. Drives the application binary; SKIPs
# without a display.
if(TARGET score AND TARGET score_plugin_gfx AND NOT EMSCRIPTEN)
  score_add_test(test_integration_gfx_step_clock
    SOURCES GfxStepClockTest.cpp
    GUI
    LIBS ${QT_PREFIX}::Gui)
  target_compile_definitions(test_integration_gfx_step_clock PRIVATE
    "SCORE_APP_BINARY=\"$<TARGET_FILE:score>\""
    "GFX_TEST_CORPUS_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/../gfx/corpus\"")
  set_tests_properties(test_integration_gfx_step_clock PROPERTIES
    TIMEOUT 900 RESOURCE_LOCK gpu LABELS "gui")
endif()

# An Academy Texture Loader opens a "<PROJECT>:" path.
if(TARGET score AND TARGET score_addon_academy AND NOT EMSCRIPTEN)
  score_add_test(test_integration_academy_project_path
    SOURCES AcademyProjectPathTest.cpp
    GUI
    LIBS ${QT_PREFIX}::Gui)
  target_compile_definitions(test_integration_academy_project_path PRIVATE
    "SCORE_APP_BINARY=\"$<TARGET_FILE:score>\"")
  set_tests_properties(test_integration_academy_project_path PROPERTIES
    TIMEOUT 300 RUN_SERIAL TRUE LABELS "gui")
endif()

# A GPU Javascript script draws in frames rendered by a script's renderFrames().
if(TARGET score AND TARGET score_plugin_js AND TARGET score_plugin_gfx AND NOT EMSCRIPTEN)
  score_add_test(test_integration_js_gpu_stepped_render
    SOURCES JsGpuSteppedRenderTest.cpp
    GUI
    LIBS ${QT_PREFIX}::Gui)
  target_compile_definitions(test_integration_js_gpu_stepped_render PRIVATE
    "SCORE_APP_BINARY=\"$<TARGET_FILE:score>\"")
  get_target_property(_js_definitions_stepped score_plugin_js COMPILE_DEFINITIONS)
  if("SCORE_HAS_GPU_JS" IN_LIST _js_definitions_stepped)
    target_compile_definitions(test_integration_js_gpu_stepped_render PRIVATE SCORE_HAS_GPU_JS)
  endif()
  set_tests_properties(test_integration_js_gpu_stepped_render PROPERTIES
    TIMEOUT 300 RESOURCE_LOCK gpu LABELS "gui")
endif()

# A GPU Javascript scene is placed the same in an on-screen output window at
# every device pixel ratio.
if(TARGET score AND TARGET score_plugin_js AND TARGET score_plugin_gfx AND NOT EMSCRIPTEN)
  score_add_test(test_integration_js_gpu_device_pixel_ratio
    SOURCES JsGpuDevicePixelRatioTest.cpp
    GUI
    LIBS ${QT_PREFIX}::Gui)
  target_compile_definitions(test_integration_js_gpu_device_pixel_ratio PRIVATE
    "SCORE_APP_BINARY=\"$<TARGET_FILE:score>\"")
  get_target_property(_js_definitions_dpr score_plugin_js COMPILE_DEFINITIONS)
  if("SCORE_HAS_GPU_JS" IN_LIST _js_definitions_dpr)
    target_compile_definitions(test_integration_js_gpu_device_pixel_ratio PRIVATE SCORE_HAS_GPU_JS)
  endif()
  set_tests_properties(test_integration_js_gpu_device_pixel_ratio PROPERTIES
    TIMEOUT 300 RESOURCE_LOCK gpu LABELS "gui")
endif()

# A text-mode avnd file port hands the object exactly the bytes that were read
# (QIODevice::Text drops '\r'), both through oscr::executePortPreprocess and
# through oscr::raw_file_storage::load.
if(TARGET score_plugin_media AND TARGET score_plugin_avnd)
  score_add_test(test_integration_avnd_text_file_port_size
    SOURCES AvndTextFilePortSize.cpp
    APP
    PLUGINS score_plugin_scenario score_plugin_media score_plugin_avnd score_lib_process)
endif()

# Execution graph with an all-immediate cycle: reported, naming the nodes.
score_add_test(test_integration_dataflow_immediate_cycle
  SOURCES DataflowImmediateCycleTest.cpp
  PLUGINS score_lib_process)

# A Javascript View3D rendered after an earlier draw in the same Vulkan frame
# must not lose the device.
set(_js_definitions_quick3d)
if(TARGET score_plugin_js)
  get_target_property(_js_definitions_quick3d score_plugin_js COMPILE_DEFINITIONS)
endif()
if("SCORE_HAS_GPU_JS" IN_LIST _js_definitions_quick3d)
  score_add_test(test_integration_js_quick3d_vulkan
    SOURCES JsQuick3DVulkanTest.cpp
    GUI
    PLUGINS score_plugin_scenario score_lib_process score_plugin_js
            score_plugin_gfx score_plugin_engine)
  target_compile_definitions(test_integration_js_quick3d_vulkan PRIVATE
    GFX_TEST_CORPUS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../gfx/corpus")
endif()

# An offscreen grab waits in wall-clock time for the execution to deliver the
# graph: a Javascript process with a slow first tick next to a shader cabled
# to the Window.
if(TARGET score AND TARGET score_plugin_gfx AND NOT EMSCRIPTEN)
  score_add_test(test_integration_gfx_grab_slow_start
    SOURCES GfxGrabSlowStartTest.cpp
    GUI
    LIBS ${QT_PREFIX}::Gui)
  target_compile_definitions(test_integration_gfx_grab_slow_start PRIVATE
    "SCORE_APP_BINARY=\"$<TARGET_FILE:score>\""
    "GFX_TEST_CORPUS_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/../gfx/corpus\"")
  set_tests_properties(test_integration_gfx_grab_slow_start PROPERTIES
    TIMEOUT 300 RESOURCE_LOCK gpu LABELS "gui")
endif()

# A Spout output whose graphics API falls back to the Null QRhi (offscreen
# platform: no OpenGL on Windows) stays silent instead of crashing, and sends
# once the graphics API is changed to one that works.
if(TARGET score AND TARGET score_plugin_gfx AND WIN32
   AND "${CMAKE_SYSTEM_PROCESSOR}" MATCHES "(x86_64|AMD64)")
  score_add_test(test_integration_spout_output_no_gpu
    SOURCES SpoutOutputNoGpuTest.cpp)
  target_compile_definitions(test_integration_spout_output_no_gpu PRIVATE
    "SCORE_APP_BINARY=\"$<TARGET_FILE:score>\"")
  # Reads the shared texture as a Spout receiver does
  target_link_libraries(test_integration_spout_output_no_gpu PRIVATE d3d11)
  set_tests_properties(test_integration_spout_output_no_gpu PROPERTIES
    TIMEOUT 300 RUN_SERIAL TRUE LABELS "gui")
endif()

# From a script: the scene nodes' list inputs are controls (and load
# as controls from older documents), Score.pushExecutionValue feeds an
# executing inlet for one tick, Score.setCurvePoints edits 2D / 3D automations.
if(TARGET score AND NOT EMSCRIPTEN)
  score_add_test(test_integration_js_list_controls
    SOURCES JsListControlsTest.cpp
    GUI
    LIBS ${QT_PREFIX}::Gui)
  target_compile_definitions(test_integration_js_list_controls PRIVATE
    "SCORE_APP_BINARY=\"$<TARGET_FILE:score>\""
    "LEGACY_LIST_SCORE=\"${CMAKE_CURRENT_SOURCE_DIR}/../threedim/legacy-list-valueinlets.score\"")
  set_tests_properties(test_integration_js_list_controls PROPERTIES
    TIMEOUT 900 RESOURCE_LOCK gpu)
endif()

# A Javascript process with texture ports: the Score namespaces and the
# execution Editor on the thread its Script renders on.
if(TARGET score AND TARGET score_plugin_gfx AND NOT EMSCRIPTEN)
  score_add_test(test_integration_js_gpu_script_api
    SOURCES JsGpuScriptApiTest.cpp
    GUI
    LIBS ${QT_PREFIX}::Gui)
  target_compile_definitions(test_integration_js_gpu_script_api PRIVATE
    "SCORE_APP_BINARY=\"$<TARGET_FILE:score>\"")
  set_tests_properties(test_integration_js_gpu_script_api PROPERTIES
    TIMEOUT 900 RUN_SERIAL TRUE)
endif()

# The first recorded message while playing leaves the playback running.
score_add_test(test_integration_record_while_playing
  SOURCES RecordWhilePlayingTest.cpp
  GUI
  PLUGINS score_plugin_engine score_plugin_scenario score_lib_process)

# Plug-ins added to a document while it plays.
if(TARGET score_plugin_lv2)
  score_add_test(test_integration_plugin_add_while_playing
    SOURCES PluginAddWhilePlayingTest.cpp
    APP
    PLUGINS score_plugin_engine score_plugin_scenario score_lib_process
            score_plugin_audio score_plugin_deviceexplorer score_plugin_dataflow
            score_plugin_lv2 score_plugin_fx score_plugin_avnd score_plugin_midi
    LIBS Lilv)
  target_include_directories(test_integration_plugin_add_while_playing PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-lv2"
    "${LV2_PATH}"
    $<TARGET_PROPERTY:Suil,INTERFACE_INCLUDE_DIRECTORIES>)
  add_dependencies(test_integration_plugin_add_while_playing score_test_gain_lv2)
  target_compile_definitions(test_integration_plugin_add_while_playing PRIVATE
    SCORE_TEST_LV2_BUNDLE="${SCORE_ROOT_BINARY_DIR}/tests/lv2/score-test-gain.lv2")
endif()

# The controls of the parameters an LV2 plug-in declares outside of its ports,
# and what a port says of its unit and its use.
if(TARGET score_plugin_lv2)
  score_add_test(test_integration_lv2_parameters
    SOURCES LV2ParametersTest.cpp
    GUI
    PLUGINS score_plugin_engine score_plugin_scenario score_lib_process
            score_plugin_audio score_plugin_deviceexplorer score_plugin_dataflow
            score_plugin_lv2
    LIBS Lilv)
  target_include_directories(test_integration_lv2_parameters PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-lv2"
    "${LV2_PATH}"
    $<TARGET_PROPERTY:Suil,INTERFACE_INCLUDE_DIRECTORIES>)
  add_dependencies(test_integration_lv2_parameters score_test_gain_lv2)
  if(TARGET score_test_x11ui_lv2)
    add_dependencies(test_integration_lv2_parameters score_test_x11ui_lv2)
  endif()
  target_compile_definitions(test_integration_lv2_parameters PRIVATE
    SCORE_TEST_LV2_BUNDLE="${SCORE_ROOT_BINARY_DIR}/tests/lv2/score-test-gain.lv2"
    SCORE_TEST_LV2_DOCUMENTS="${SCORE_ROOT_SOURCE_DIR}/tests/testdata/lv2")
endif()

# The window an LV2 X11 UI is embedded in takes the size of the UI.
if(TARGET score_test_x11ui_lv2)
  score_add_test(test_integration_lv2_editor_window
    SOURCES LV2EditorWindowTest.cpp
    GUI
    PLUGINS score_plugin_lv2 score_plugin_scenario score_lib_process
    LIBS Lilv)
  target_include_directories(test_integration_lv2_editor_window PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-lv2"
    "${LV2_PATH}"
    $<TARGET_PROPERTY:Suil,INTERFACE_INCLUDE_DIRECTORIES>)
  add_dependencies(test_integration_lv2_editor_window
    score_test_gain_lv2 score_test_x11ui_lv2)
  target_compile_definitions(test_integration_lv2_editor_window PRIVATE
    SCORE_TEST_LV2_BUNDLE="${SCORE_ROOT_BINARY_DIR}/tests/lv2/score-test-gain.lv2")
  if(TARGET Suil)
    get_target_property(_suil_imported Suil IMPORTED)
    if(NOT _suil_imported)
      set_property(TEST test_integration_lv2_editor_window APPEND PROPERTY
        ENVIRONMENT_MODIFICATION
          "LD_LIBRARY_PATH=path_list_prepend:$<TARGET_FILE_DIR:Suil>")
    endif()
  endif()
endif()

# A VST3 plug-in added, edited and removed while the document plays.
if(TARGET score_test_vst3_edited_gain)
  score_add_test(test_integration_vst3_add_while_playing
    SOURCES Vst3AddWhilePlayingTest.cpp
    APP
    PLUGINS score_plugin_vst3 score_plugin_engine score_plugin_scenario score_lib_process
            score_plugin_audio score_plugin_deviceexplorer score_plugin_dataflow
            score_plugin_media
    LIBS sdk_common sdk_hosting)
  target_include_directories(test_integration_vst3_add_while_playing PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-vst3")
  add_dependencies(test_integration_vst3_add_while_playing score_test_vst3_edited_gain)
  target_compile_definitions(test_integration_vst3_add_while_playing PRIVATE
    SCORE_VST3_EDITED_GAIN="${SCORE_ROOT_BINARY_DIR}/tests/unit/score-test-edited-gain.vst3")
endif()

# An older score puts each process in a temporal slot, time-independent
# plug-ins included: closing it while its interval is shown.
set(_eets_plugins score_plugin_scenario score_lib_process score_plugin_automation
    score_plugin_curve)
set(_eets_libs)
if(TARGET score_plugin_lv2 AND TARGET score_test_gain_lv2)
  list(APPEND _eets_plugins score_plugin_lv2)
  list(APPEND _eets_libs Lilv)
endif()
if(TARGET score_test_vst3_edited_gain)
  list(APPEND _eets_plugins score_plugin_vst3)
  list(APPEND _eets_libs sdk_common sdk_hosting)
endif()
if(TARGET score_plugin_lv2 OR TARGET score_test_vst3_edited_gain)
  score_add_test(test_integration_external_effect_temporal_slot
    SOURCES ExternalEffectTemporalSlotTest.cpp
    GUI
    PLUGINS ${_eets_plugins}
    LIBS ${_eets_libs})
  if(TARGET score_plugin_lv2 AND TARGET score_test_gain_lv2)
    target_include_directories(test_integration_external_effect_temporal_slot PRIVATE
      "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-lv2"
      "${LV2_PATH}"
      $<TARGET_PROPERTY:Suil,INTERFACE_INCLUDE_DIRECTORIES>)
    add_dependencies(test_integration_external_effect_temporal_slot score_test_gain_lv2)
    target_compile_definitions(test_integration_external_effect_temporal_slot PRIVATE
      SCORE_TEST_LV2_BUNDLE="${SCORE_ROOT_BINARY_DIR}/tests/lv2/score-test-gain.lv2")
  endif()
  if(TARGET score_test_vst3_edited_gain)
    target_include_directories(test_integration_external_effect_temporal_slot PRIVATE
      "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-vst3")
    add_dependencies(test_integration_external_effect_temporal_slot score_test_vst3_edited_gain)
    target_compile_definitions(test_integration_external_effect_temporal_slot PRIVATE
      SCORE_VST3_EDITED_GAIN="${SCORE_ROOT_BINARY_DIR}/tests/unit/score-test-edited-gain.vst3")
  endif()
endif()

# A box made by Score.createBox gets the trigger of a double-clicked one: it
# waits for it when played, and plays once triggered.
if(TARGET score AND TARGET score_plugin_js AND NOT EMSCRIPTEN)
  score_add_test(test_integration_scripted_box_trigger
    SOURCES ScriptedBoxTriggerTest.cpp
    GUI
    PLUGINS score_plugin_scenario score_lib_process score_plugin_js
    LIBS ${QT_PREFIX}::Network)
  target_compile_definitions(test_integration_scripted_box_trigger PRIVATE
    "SCORE_APP_BINARY=\"$<TARGET_FILE:score>\"")
endif()

# Triggers and conditions on an absent or disconnected device do not hold.
if(TARGET score AND NOT EMSCRIPTEN)
  score_add_test(test_integration_missing_device_trigger
    SOURCES MissingDeviceTriggerTest.cpp
    LIBS ${QT_PREFIX}::Network)
  target_compile_definitions(test_integration_missing_device_trigger PRIVATE
    "SCORE_APP_BINARY=\"$<TARGET_FILE:score>\"")
endif()

# Typing into a QML editor bound with Score.UI.PortSource while the executor
# republishes the port: real key events, real QtQuick focus. GUI, because
# QtQuick's focus chain needs the real platform rather than offscreen.
if(TARGET ${QT_PREFIX}::Quick AND TARGET score_plugin_js)
  score_add_test(test_integration_portsource_editing
    SOURCES PortSourceEditingTest.cpp
    GUI
    PLUGINS score_plugin_js score_lib_process
    LIBS ${QT_PREFIX}::Qml ${QT_PREFIX}::Quick)
  set_tests_properties(test_integration_portsource_editing PROPERTIES
    TIMEOUT 120 LABELS "integration;js;gui")
endif()

# A nodal round trip while the play bar is shown; where a paste goes when a
# nested process has the focus or the selection.
score_add_test(test_integration_nested_focus
  SOURCES NestedFocusTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_automation)

score_add_test(test_integration_remove_from_owner
  SOURCES RemoveFromOwnerTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_curve score_plugin_midi)

score_add_test(test_integration_layer_menu
  SOURCES LayerMenuTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_curve)

score_add_test(test_integration_crash_restore
  SOURCES CrashRestoreTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_plugin_deviceexplorer score_lib_process)

if(TARGET score_plugin_protocols)
  score_add_test(test_integration_missing_device
    SOURCES MissingDeviceTest.cpp
    GUI
    PLUGINS score_plugin_scenario score_plugin_engine score_plugin_deviceexplorer
            score_plugin_protocols score_lib_device score_lib_process)
endif()

# What uses a device follows it when it is renamed.
if(TARGET score_plugin_controlsurface
   AND TARGET score_plugin_automation)
  score_add_test(test_integration_device_rename
    SOURCES DeviceRenameTest.cpp
    APP
    PLUGINS score_plugin_controlsurface score_plugin_automation
      score_plugin_engine score_plugin_scenario score_lib_process
      score_plugin_deviceexplorer score_plugin_protocols)
  if(TARGET score_plugin_clips)
    target_link_libraries(test_integration_device_rename PRIVATE score_plugin_clips)
    target_compile_definitions(test_integration_device_rename PRIVATE SCORE_TEST_HAS_CLIPS)
  endif()
endif()

# Play from here while playing, and an interval's play button after it.
if(TARGET score AND NOT EMSCRIPTEN)
  score_add_test(test_integration_play_from_here
    SOURCES PlayFromHereTest.cpp
    LIBS ${QT_PREFIX}::Network)
  target_compile_definitions(test_integration_play_from_here PRIVATE
    "SCORE_APP_BINARY=\"$<TARGET_FILE:score>\"")
endif()

# Stepped execution clock: renderFrames runs the execution for exactly one
# step per frame, so an automation-driven frame is reproducible and a slow
# first tick adds no settling frames.
if(TARGET score AND TARGET score_plugin_gfx AND NOT EMSCRIPTEN)
  score_add_test(test_integration_gfx_stepped_execution
    SOURCES GfxSteppedExecutionTest.cpp
    GUI
    LIBS ${QT_PREFIX}::Gui)
  target_compile_definitions(test_integration_gfx_stepped_execution PRIVATE
    "SCORE_APP_BINARY=\"$<TARGET_FILE:score>\""
    "GFX_TEST_CORPUS_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/../gfx/corpus\"")
  set_tests_properties(test_integration_gfx_stepped_execution PROPERTIES
    TIMEOUT 900 RESOURCE_LOCK gpu LABELS "gui")
endif()

score_test_app_libpath(
  test_integration_script_exit_code
  test_integration_js_scripting_api
  test_integration_js_remove_cable
  test_integration_js_time_api
  test_integration_js_value_types
  test_integration_pipewire_video_input
  test_integration_pipewire_video_motion
  test_integration_js_texture_source_ui
  test_integration_pipewire_video_output
  test_integration_gfx_protocol_settings
  test_integration_frame_determinism
  test_integration_gfx_nested_interval
  test_integration_gfx_light_live
  test_integration_threedim_lit_scene
  test_integration_gfx_video_on_geometry
  test_integration_threedim_render
  test_regression_offscreen_teardown
  test_integration_js_setvalue_port_kinds
  test_integration_scriptable_script
  test_integration_gfx_step_clock
  test_integration_gfx_grab_slow_start
  test_integration_js_list_controls
  test_integration_js_gpu_script_api
  test_integration_gfx_stepped_execution)

# Tests that render through QRhi on a real device: "ctest -LE gpu" leaves them
# out on machines that must not create GPU contexts.
foreach(_t
    test_integration_gfx_step_clock
    test_integration_gfx_stepped_execution
    test_integration_gfx_grab_slow_start
    test_integration_gpu_javascript
    test_integration_js_quick3d_vulkan
    test_integration_js_texture_source_ui
    test_integration_texture_preview
    test_integration_pipewire_video_output
    test_integration_js_list_controls
    test_integration_js_gpu_script_api
    test_gfx_soak
    test_regression_offscreen_teardown
    test_frame_determinism
    test_text_render
    test_timeline_scenario_ramp
    test_integration_frame_determinism
    test_integration_gfx_nested_interval
    test_integration_gfx_light_live
    test_integration_threedim_lit_scene
    test_integration_gfx_video_on_geometry
    test_integration_threedim_render
    test_integration_encoder_matrix
    test_integration_texture_source_lifecycle
    test_integration_avnd_worker_lifecycle
    test_integration_shader_sweep_isf
    test_integration_shader_sweep_vsa
    test_integration_shader_sweep_csf
    test_integration_shader_sweep_raster
    test_integration_shader_sweep_csfgeometry
    test_integration_shader_sweep_wired
    test_integration_shader_sweep_scene
    test_integration_object_render_sweep
    test_integration_object_csf_sweep)
  if(TEST ${_t})
    set_property(TEST ${_t} APPEND PROPERTY LABELS gpu)
  endif()
endforeach()

# The app exports symbols for the JIT and Faust but not its static LLVM: a
# system libLLVM loaded by Mesa would bind to it and crash at exit.
if(TARGET score AND UNIX AND NOT APPLE AND NOT EMSCRIPTEN
   AND (TARGET score_plugin_jit OR TARGET score_plugin_faust))
  add_test(NAME test_app_hides_llvm_symbols
    COMMAND sh -c "n=$(nm -D --defined-only \"$1\" | awk '{print $NF}' | grep -cE 'N[rVKRO]{0,2}(4llvm|5clang|5polly|3isl|3lld|15LiveDebugValues)|^(LLVM|llvm_|clang_|isl_)'); echo \"exported llvm/clang/polly symbols: $n\"; test \"$n\" -eq 0" _ $<TARGET_FILE:score>)

  # A versioned malloc / operator new (named version script) is not what the
  # shared libraries' versioned references bind to: under ASan every
  # allocation made in a library is then freed by the sanitizer.
  if(NOT SCORE_LINKER_SCRIPT AND NOT CMAKE_EXE_LINKER_FLAGS MATCHES "version-script")
    add_test(NAME test_app_allocator_symbols_unversioned
      COMMAND sh -c "n=$(nm -D --defined-only --with-symbol-versions \"$1\" | grep -cE ' (malloc|calloc|realloc|free|_Znwm|_Znam|_ZdlPv|_ZdlPvm|_ZdaPv)@'); echo \"versioned allocator symbols: $n\"; test \"$n\" -eq 0" _ $<TARGET_FILE:score>)
  endif()
endif()

# Neither liblsl's C API nor its bundled Asio / pugixml / loguru (renamed lsl_asio / lsl_pugi / lsl_loguru) leave the app.
if(TARGET score AND TARGET score_addon_lsl AND UNIX AND NOT APPLE AND NOT EMSCRIPTEN)
  add_test(NAME test_app_hides_lsl_symbols
    COMMAND sh -c "n=$(nm -D --defined-only \"$1\" | awk '{print $NF}' | grep -cE '^(lsl_|liblsl_|asio_detail_posix_thread_function$|asio_signal_handler$)|N[rVKRO]{0,2}(3lsl|4asio|6loguru|8lsl_asio|8lsl_pugi|10lsl_loguru)'); echo \"exported liblsl symbols: $n\"; test \"$n\" -eq 0" _ $<TARGET_FILE:score>)
endif()

# Temporal -> nodal -> temporal: the interval keeps the zoom the view uses.
# The panel buttons along the window edges
score_add_test(test_integration_panel_strips
  SOURCES PanelStripsTest.cpp
  GUI
  PLUGINS score_plugin_deviceexplorer score_lib_device score_plugin_scenario score_lib_process)

# The shortcuts in the tooltips of the actions
score_add_test(test_integration_action_tooltips
  SOURCES ActionTooltipsTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process)

# The keys of the actions: conflicts, and where one types
score_add_test(test_integration_action_keys
  SOURCES ActionKeysTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_plugin_automation score_plugin_mapping
          score_plugin_curve score_lib_process)

# Timeline | Nodes in each document's header
score_add_test(test_integration_document_view_selector
  SOURCES DocumentViewSelectorTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process)

# The document toolbars, with the views they apply to

# The transport's clock whole in every skin
score_add_test(test_integration_transport_clock
  SOURCES TransportClockTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process)

# The canvas' items laid out again for the skin chosen while score runs
score_add_test(test_integration_skin_switch_canvas
  SOURCES SkinSwitchCanvasTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_avnd)

# The canvas' text keeps its spacing when it zooms
score_add_test(test_integration_canvas_fonts_zoom
  SOURCES CanvasFontsZoomTest.cpp
  GUI)

# The help panel shows a strategy when nothing has help to give. Its own
# program: the panel is made once per process.
score_add_test(test_integration_help_panel
  SOURCES HelpPanelTest.cpp
  GUI)

if(TARGET score_plugin_inspector AND TARGET score_plugin_dataflow)
  score_add_test(test_integration_cable_help
    SOURCES CableHelpTest.cpp
    GUI
    PLUGINS score_plugin_scenario score_lib_process score_plugin_inspector score_plugin_dataflow)
endif()

# A process's preset button: its presets in the library, ready to search
if(TARGET score_plugin_library AND TARGET score_plugin_avnd)
  score_add_test(test_integration_preset_search_focus
    SOURCES PresetSearchFocusTest.cpp
    GUI
    PLUGINS score_plugin_scenario score_lib_process score_plugin_avnd score_plugin_library)
endif()

# The side panels' lists in the skin chosen while score runs
score_add_test(test_integration_panel_lists_skin
  SOURCES PanelListsSkinTest.cpp
  GUI)

if(TARGET score_plugin_engine AND TARGET score_plugin_gfx AND TARGET score_plugin_recording
   AND TARGET score_plugin_audio)
  score_add_test(test_integration_document_tools
    SOURCES DocumentToolsTest.cpp
    GUI
    PLUGINS score_plugin_scenario score_lib_process score_plugin_engine score_plugin_gfx
            score_plugin_recording score_plugin_audio)
endif()

# The About window's tabs show their whole text
score_add_test(test_integration_about_tabs
  SOURCES AboutTabsTest.cpp
  GUI)

# The tabs of the open documents
score_add_test(test_integration_document_tabs
  SOURCES DocumentTabsTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process)

# The same documents in the window's own header
score_add_test(test_integration_header_bar
  SOURCES HeaderBarTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process)
target_include_directories(test_integration_header_bar PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/src/app")

# The cards in the corner of the main window, in place of message boxes
score_add_test(test_integration_notifications
  SOURCES NotificationsTest.cpp
  GUI
  PLUGINS score_plugin_audio score_plugin_scenario score_plugin_deviceexplorer
    score_lib_device score_lib_process)

score_add_test(test_integration_view_mode_switch_zoom
  SOURCES ViewModeSwitchZoomTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process)

# Long boxes and deep zooms keep every item of the scenario view within the
# int range of the coordinates Qt paints in.
score_add_test(test_integration_scene_coordinates_range
  SOURCES SceneCoordinatesRangeTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process)

# The scenario check around every command: linear in the size of the
# scenario, and still reaching the scenarios nested in any process.
score_add_test(test_integration_scenario_validity
  SOURCES ScenarioValidityTest.cpp
  APP
  PLUGINS score_plugin_scenario score_plugin_nodal score_lib_process)

# A warning does not stop a scripted run on a display: it is logged. The
# warning is the one of an audio engine that cannot start, a JACK one. The
# script that ends the run needs the JS plug-in.
if(TARGET score AND TARGET score_plugin_js AND NOT EMSCRIPTEN
   AND "jack" IN_LIST SCORE_FEATURES_LIST)
  score_add_test(test_integration_scripted_warning
    SOURCES ScriptedWarningTest.cpp
    GUI)
  target_compile_definitions(test_integration_scripted_warning PRIVATE
    "SCORE_APP_BINARY=\"$<TARGET_FILE:score>\"")
  set_tests_properties(test_integration_scripted_warning PROPERTIES
    TIMEOUT 300 RUN_SERIAL TRUE)
  score_test_app_libpath(test_integration_scripted_warning)
endif()

# Score.pushCommand(): script edits replayed exactly by their handler on undo
# and redo, whatever the JSON type of their payloads.
if(TARGET score AND NOT EMSCRIPTEN)
  score_add_test(test_integration_js_script_command_undo
    SOURCES JsScriptCommandUndoTest.cpp)
  target_compile_definitions(test_integration_js_script_command_undo PRIVATE
    "SCORE_APP_BINARY=\"$<TARGET_FILE:score>\"")
  set_tests_properties(test_integration_js_script_command_undo PROPERTIES
    TIMEOUT 900 RESOURCE_LOCK gpu)
  score_test_app_libpath(test_integration_js_script_command_undo)

  # The Editor scripts use from the console, --script and a ScriptUI: handles,
  # named ports, observation, tags, errors, macros, the scenario graph, object
  # lists, the thread guard of Editor and state origins.
  score_add_test(test_integration_js_editor_api
    SOURCES JsEditorApiTest.cpp)
  target_compile_definitions(test_integration_js_editor_api PRIVATE
    "SCORE_APP_BINARY=\"$<TARGET_FILE:score>\"")
  set_tests_properties(test_integration_js_editor_api PROPERTIES
    TIMEOUT 900 RUN_SERIAL TRUE)
  score_test_app_libpath(test_integration_js_editor_api)

  # What the Editor functions refuse, with objects and with handles.
  score_add_test(test_integration_js_editor_checks
    SOURCES JsEditorChecksTest.cpp
    GUI
    PLUGINS score_plugin_scenario score_plugin_curve score_plugin_js score_lib_process
    LIBS ${QT_PREFIX}::Qml)
  # Launches from scripts: launcher settings, Editor.launch / stop / cancel
  # and their options, fades, legato, launches asked while stopped,
  # score:/intervals and the cue list example.
  score_add_test(test_integration_js_launch_api
    SOURCES JsLaunchApiTest.cpp)
  target_compile_definitions(test_integration_js_launch_api PRIVATE
    "SCORE_APP_BINARY=\"$<TARGET_FILE:score>\""
    "SCORE_SOURCE_DIR=\"${SCORE_ROOT_SOURCE_DIR}\"")
  set_tests_properties(test_integration_js_launch_api PROPERTIES
    TIMEOUT 900 RUN_SERIAL TRUE)
  score_test_app_libpath(test_integration_js_launch_api)

  # Self, the document an execution script reads and drives: the tree, its
  # values and events, launches and triggers from it, the tree following
  # edits while playing, the length of sound and video files.
  score_add_test(test_integration_js_self_api
    SOURCES JsSelfApiTest.cpp)
  target_compile_definitions(test_integration_js_self_api PRIVATE
    "SCORE_APP_BINARY=\"$<TARGET_FILE:score>\"")
  set_tests_properties(test_integration_js_self_api PROPERTIES
    TIMEOUT 900 RUN_SERIAL TRUE)
  score_test_app_libpath(test_integration_js_self_api)
endif()

score_add_test(test_integration_messages_process
  SOURCES MessagesProcessTest.cpp
  GUI
  PLUGINS score_plugin_engine score_plugin_scenario score_plugin_automation
          score_plugin_curve score_lib_process)

# What it sends to every kind of address, at the receiver, against a State.
if(TARGET score_plugin_protocols AND TARGET score_plugin_fx)
  score_add_test(test_integration_messages_addresses
    SOURCES MessagesAddressesTest.cpp
    APP
    PLUGINS score_plugin_engine score_plugin_scenario score_plugin_automation
            score_plugin_protocols score_plugin_deviceexplorer score_lib_device
            score_plugin_audio score_plugin_curve score_lib_process)
  if(TARGET score_plugin_clips)
    target_link_libraries(test_integration_messages_addresses PRIVATE score_plugin_clips)
    target_compile_definitions(test_integration_messages_addresses PRIVATE SCORE_TEST_HAS_CLIPS)
  endif()
endif()

score_add_test(test_integration_messages_layer
  SOURCES MessagesLayerTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_plugin_automation score_lib_process
          score_plugin_deviceexplorer score_lib_inspector
          score_plugin_protocols)

# A state played by the execution leaves out the addresses a tween automation
# of the interval it starts takes over, with many automations too.
score_add_test(test_integration_state_taken_over
  SOURCES StateTakenOverTest.cpp
  APP
  PLUGINS score_plugin_scenario score_plugin_automation score_plugin_curve score_lib_process)

# Anchors of pasted states move to the copies of what they point into, with
# many copied objects.
score_add_test(test_integration_paste_anchors_remap
  SOURCES PasteAnchorsRemapTest.cpp
  APP
  PLUGINS score_plugin_scenario score_lib_process)

# Piano roll: selecting many notes makes one document selection; a transpose
# growing the range and a resize clamped at the minimum duration undo and
# replay from their saved form exactly.
score_add_test(test_integration_piano_roll_replay
  SOURCES PianoRollReplayTest.cpp
  APP
  PLUGINS score_plugin_scenario score_lib_process score_plugin_midi)

# Piano roll: selecting and deleting among 100k notes stays linear, through
# the document presenter and the command stack.
score_add_test(test_integration_piano_roll_selection_scale
  SOURCES PianoRollSelectionScaleTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_midi)

# They change the library's root in the test profile they share: one at a time
foreach(_t test_integration_faust_library_path_saving test_integration_consolidation)
  if(TEST ${_t})
    set_property(TEST ${_t} APPEND PROPERTY RESOURCE_LOCK score_library_root)
  endif()
endforeach()

score_add_test(test_integration_state_library_drop
  SOURCES StateLibraryDropTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_plugin_library score_lib_process
          score_plugin_automation)

# Editing a patch in a nodal slot: cables over nodes, highlighting, the
# background's process picker, cables dropped away, reconnecting removal, learn.
score_add_test(test_integration_nodal_editing
  SOURCES NodalEditingTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_dataflow
          score_plugin_deviceexplorer score_lib_device score_plugin_nodal
          score_plugin_ui)
if(TARGET score_plugin_js)
  target_link_libraries(test_integration_nodal_editing PRIVATE score_plugin_js)
  target_compile_definitions(test_integration_nodal_editing PRIVATE SCORE_TEST_HAS_JS)
endif()

# Cables between nodal slots of the timeline end on their ports whatever the
# scroll, zoom and slot heights; scrolling up or down never moves the nodes.
if(TARGET score_plugin_fx)
  score_add_test(test_integration_timeline_cable_endpoints
    SOURCES TimelineCableEndpointsTest.cpp
    GUI
    PLUGINS score_plugin_fx score_plugin_scenario score_lib_process
            score_plugin_dataflow score_plugin_midi)
endif()

# The Midi scaler retunes notes with the project's .scl and .kbm files: its frequency
# output, a Wavecycle's rendered pitch and its MTS data.
if(TARGET score_plugin_avnd)
  score_add_test(test_integration_midi_scaler_tuning
    SOURCES MidiScalerTuningTest.cpp
    APP
    PLUGINS score_plugin_avnd score_plugin_dataflow score_plugin_engine
            score_plugin_scenario score_lib_process)
endif()

if(TARGET score_plugin_clips)
  # The view of a track: what the mouse and the keyboard do to clips.
  score_add_test(test_integration_track_view
    SOURCES TrackViewTest.cpp
    APP
    PLUGINS score_plugin_clips score_plugin_gfx score_plugin_media score_plugin_midi score_plugin_nodal
      score_plugin_engine score_plugin_audio
      score_plugin_automation score_plugin_curve score_plugin_scenario score_lib_process
      score_lib_inspector)

  # The grid of a clip launcher.
  score_add_test(test_integration_launcher_view
    SOURCES LauncherViewTest.cpp
    APP
    PLUGINS score_plugin_clips score_plugin_media score_plugin_midi score_plugin_inspector score_plugin_library
      score_plugin_automation score_plugin_curve score_plugin_scenario score_lib_process
      score_plugin_deviceexplorer score_plugin_protocols)
  target_link_libraries(test_integration_launcher_view PRIVATE ${QT_PREFIX}::GuiPrivate)

  # What has a full view opens from its title.
  if(TARGET score_plugin_js AND TARGET score_plugin_nodal)
    score_add_test(test_integration_full_view_icon
      SOURCES FullViewIconTest.cpp
      GUI
      PLUGINS score_plugin_clips score_plugin_nodal score_plugin_js score_plugin_media
        score_plugin_automation score_plugin_curve score_plugin_engine
        score_plugin_scenario score_lib_process)
    # On a screen that has twice the pixels
    score_add_test(test_integration_full_view_icon_200
      SOURCES FullViewIconTest.cpp
      GUI
      PLUGINS score_plugin_clips score_plugin_nodal score_plugin_js score_plugin_media
        score_plugin_automation score_plugin_curve score_plugin_engine
        score_plugin_scenario score_lib_process)
    set_property(TEST test_integration_full_view_icon_200 APPEND PROPERTY
      ENVIRONMENT_MODIFICATION "QT_SCALE_FACTOR=set:2")
  endif()

  # The same launcher played with the scenes, the states and score:/.
  score_add_test(test_integration_launcher_playback
    SOURCES LauncherPlaybackTest.cpp
    APP
    PLUGINS score_plugin_clips score_plugin_automation score_plugin_curve score_plugin_midi score_plugin_fx score_plugin_engine
      score_plugin_scenario score_plugin_audio score_plugin_dataflow score_lib_process
      score_plugin_deviceexplorer score_plugin_protocols)
  target_compile_definitions(test_integration_launcher_playback PRIVATE
    SCORE_TEST_PATTERNS_39="${SCORE_ROOT_SOURCE_DIR}/tests/testdata/pattern-sequencers-3.9.score")

  # Presets of hosts which hold tracks, launchers and scenarios, while playing.
  if(TARGET score_plugin_js AND TARGET score_plugin_nodal)
    score_add_test(test_integration_preset_while_playing
      SOURCES PresetWhilePlayingTest.cpp
      APP
      PLUGINS score_plugin_nodal score_plugin_js score_plugin_clips score_plugin_midi score_plugin_fx
        score_plugin_engine score_plugin_scenario score_plugin_audio score_plugin_dataflow
        score_lib_process)
  endif()

  # Tracks and clips made and edited by scripts.
  if(TARGET score_plugin_js)
    if(TARGET score_plugin_midi AND TARGET score_plugin_media)
      score_add_test(test_integration_speeds
        SOURCES SpeedPlaybackTest.cpp
        APP
        PLUGINS score_plugin_js score_plugin_clips score_plugin_scenario
          score_plugin_midi score_plugin_media score_plugin_audio
          score_plugin_engine score_lib_process)
    endif()
    score_add_test(test_integration_js_clips_api
      SOURCES JsClipsApiTest.cpp
      APP
      PLUGINS score_plugin_js score_plugin_clips score_plugin_scenario score_plugin_media
        score_plugin_engine score_lib_process)
    # The sounds of clips, pads and lanes, in the presets of what has them.
    if(TARGET score_plugin_nodal AND TARGET score_plugin_media)
      score_add_test(test_integration_container_preset_files
        SOURCES ContainerPresetFilesTest.cpp
        APP
        PLUGINS score_plugin_js score_plugin_clips score_plugin_nodal
          score_plugin_library score_plugin_media score_plugin_scenario
          score_lib_process)
    endif()
  endif()
endif()

# Real-time dummy output and what the clip's full view actually presents.
if(TARGET score_plugin_clips AND TARGET score_plugin_media AND TARGET score_plugin_engine
   AND TARGET score_plugin_audio)
  score_add_test(test_integration_launcher_progress
    SOURCES LauncherProgressTest.cpp
    GUI
    PLUGINS score_plugin_clips score_plugin_media score_plugin_engine
      score_plugin_audio score_plugin_scenario score_lib_process)
  set_tests_properties(test_integration_launcher_progress PROPERTIES TIMEOUT 90)
endif()

# A recording session on a document that plays: a port of a box recorded to a
# take in Takes, placed in the box as one undoable step.
if(TARGET score_plugin_recording AND TARGET score_plugin_media)
  # A document closed or saved elsewhere while it records: the takes are placed
  # before the question about unsaved changes, and before the project's files
  # are gathered.
  score_add_test(test_integration_record_close
    SOURCES RecordCloseTest.cpp
    GUI
    PLUGINS score_plugin_recording score_plugin_media score_plugin_audio
      score_plugin_engine score_plugin_scenario score_lib_process
      score_plugin_dataflow score_plugin_deviceexplorer score_plugin_midi
      score_plugin_automation score_plugin_curve)

  score_add_test(test_integration_record_session
    SOURCES RecordSessionTest.cpp
    APP
    PLUGINS score_plugin_recording score_plugin_media score_plugin_audio
      score_plugin_engine score_plugin_scenario score_lib_process
      score_plugin_dataflow score_plugin_deviceexplorer score_plugin_midi
      score_plugin_automation score_plugin_curve)
  # Where a take goes, from the menu of a scenario, and what is there stays.
  score_add_test(test_integration_record_placement
    SOURCES RecordPlacementTest.cpp
    APP
    PLUGINS score_plugin_recording score_plugin_media score_plugin_audio
      score_plugin_engine score_plugin_scenario score_lib_process
      score_plugin_dataflow score_plugin_deviceexplorer score_plugin_midi
      score_plugin_automation score_plugin_curve)
  set_tests_properties(test_integration_record_placement PROPERTIES TIMEOUT 600)
  # Every way to stop a recording keeps it.
  score_add_test(test_integration_record_stop
    SOURCES RecordStopTest.cpp
    APP
    PLUGINS score_plugin_recording score_plugin_media score_plugin_audio
      score_plugin_engine score_plugin_scenario score_lib_process
      score_plugin_dataflow score_plugin_deviceexplorer score_plugin_midi
      score_plugin_automation score_plugin_curve)
  set_tests_properties(test_integration_record_stop PROPERTIES TIMEOUT 1800)
  if(TARGET score_plugin_clips)
    target_link_libraries(test_integration_record_session PRIVATE score_plugin_clips)
    target_compile_definitions(test_integration_record_session PRIVATE SCORE_TEST_HAS_CLIPS)
  endif()

  # What the menu of a track records goes into a clip of it.
  if(TARGET score_plugin_clips AND TARGET score_plugin_recording
     AND TARGET score_plugin_automation)
    score_add_test(test_integration_record_in_track
      SOURCES RecordInTrackTest.cpp
      APP
      PLUGINS score_plugin_clips score_plugin_recording score_plugin_automation
        score_plugin_engine score_plugin_scenario score_lib_process
        score_plugin_deviceexplorer score_plugin_media score_plugin_midi)
  endif()

  score_add_test(test_integration_live_take_overlay
    SOURCES LiveTakeOverlayTest.cpp
    GUI
    PLUGINS score_plugin_recording score_plugin_media score_plugin_audio
      score_plugin_engine score_plugin_scenario score_lib_process
      score_plugin_dataflow score_plugin_deviceexplorer score_plugin_midi
      score_plugin_automation score_plugin_curve)
endif()

# What a synth hears around a MIDI recording of its inlet: no note stuck when
# the take is placed, the take heard from its first loop.
if(TARGET score_plugin_recording AND TARGET score_plugin_fx)
  score_add_test(test_integration_record_midi_flow
    SOURCES RecordMidiFlowTest.cpp
    APP
    PLUGINS score_plugin_recording score_plugin_media score_plugin_audio
      score_plugin_engine score_plugin_scenario score_lib_process
      score_plugin_dataflow score_plugin_deviceexplorer score_plugin_midi
      score_plugin_fx score_plugin_avnd)
  # The stress test stops 32 recordings, about 4 minutes
  set_tests_properties(test_integration_record_midi_flow PROPERTIES TIMEOUT 600)
endif()

# A texture outlet recorded to a video take through the preview path.
if(TARGET score_plugin_recording AND TARGET score_plugin_gfx)
  score_add_test(test_integration_record_texture
    SOURCES RecordTextureTest.cpp
    GUI
    PLUGINS score_plugin_recording score_plugin_gfx score_plugin_engine
      score_plugin_scenario score_lib_process score_plugin_js
      score_plugin_deviceexplorer)
  target_compile_definitions(test_integration_record_texture PRIVATE
    "GFX_TEST_CORPUS_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/../gfx/corpus\"")
  set_tests_properties(test_integration_record_texture PROPERTIES TIMEOUT 120)
  # It renders through QRhi, as the tests listed with the gpu label above
  set_property(TEST test_integration_record_texture APPEND PROPERTY LABELS gpu)
endif()

# "Record automations / messages from here": the explorer's addresses,
# recorded by the engine from a point and placed in a new box, undoable.
if(TARGET score_plugin_recording AND TARGET score_plugin_automation)
  score_add_test(test_integration_record_addresses
    SOURCES RecordAddressesTest.cpp
    APP
    PLUGINS score_plugin_recording score_plugin_automation score_plugin_curve
      score_plugin_engine score_plugin_scenario score_lib_process
      score_plugin_deviceexplorer score_plugin_protocols score_plugin_media score_plugin_midi)
  # About seventeen minutes of playback in all
  set_tests_properties(test_integration_record_addresses PROPERTIES TIMEOUT 1800)

  # Every address of a device streaming a blob tracker's values, recorded
  # with the window shown: the takes are placed quickly, the view keeps up
  score_add_test(test_integration_record_many_addresses
    SOURCES RecordManyAddressesTest.cpp
    GUI
    PLUGINS score_plugin_recording score_plugin_automation score_plugin_curve
      score_plugin_engine score_plugin_scenario score_lib_process
      score_plugin_deviceexplorer score_plugin_protocols score_plugin_media score_plugin_midi)
  set_tests_properties(test_integration_record_many_addresses PROPERTIES TIMEOUT 600)

  # Messages converted to automations and back
  score_add_test(test_integration_messages_conversion
    SOURCES MessagesConversionTest.cpp
    GUI
    PLUGINS score_plugin_recording score_plugin_automation score_plugin_curve
      score_plugin_scenario score_lib_process)

  # The values a session records from addresses: the memory their queues
  # share, and what reaches them as recording starts
  score_add_test(test_integration_record_session_values
    SOURCES RecordSessionValuesTest.cpp
    APP
    PLUGINS score_plugin_recording score_plugin_automation score_plugin_curve
      score_plugin_engine score_plugin_scenario score_lib_process
      score_plugin_deviceexplorer score_plugin_audio)
endif()

# The full view adds and removes one slot at a time: the others are kept
score_add_test(test_integration_fullview_slots
  SOURCES FullViewSlotsTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_automation
    score_plugin_curve)

if(TARGET score_plugin_midi)
  # The layers of the processes that have a start offset
  score_add_test(test_integration_layer_start_offset
    SOURCES LayerStartOffsetTest.cpp
    GUI
    PLUGINS score_plugin_scenario score_lib_process score_plugin_automation
      score_plugin_curve score_plugin_midi)
endif()

# Many processes added to a box in one step: laid out and played as when
# they are added one at a time
score_add_test(test_integration_many_layers
  SOURCES ManyLayersTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_automation
    score_plugin_curve score_plugin_engine score_plugin_deviceexplorer
    score_plugin_protocols)

# States added and removed while playing, on an event that has others
score_add_test(test_integration_state_while_playing
  SOURCES StateWhilePlayingTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_engine score_plugin_automation
    score_plugin_deviceexplorer score_plugin_protocols)

score_add_test(test_integration_note_drag_zoom
  SOURCES NoteDragZoomTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_midi)

score_add_test(test_integration_audio_tempo_preference
  SOURCES AudioTempoPreferenceTest.cpp
  GUI
  PLUGINS score_plugin_audio score_plugin_engine)

# The File control of a sound process: one undoable step with what the file brings.
score_add_test(test_integration_sound_file_control
  SOURCES SoundFileControlTest.cpp AudioImportDropTest.cpp
  APP
  PLUGINS score_plugin_media score_plugin_scenario score_lib_process)
if(TARGET test_integration_sound_file_control AND TARGET score_plugin_engine)
  if(TARGET score_plugin_nodal)
    target_link_libraries(test_integration_sound_file_control PRIVATE score_plugin_nodal)
    target_compile_definitions(test_integration_sound_file_control PRIVATE SCORE_TEST_NODAL_SOUND=1)
  endif()
  target_sources(test_integration_sound_file_control PRIVATE NodalSoundImportTest.cpp)
  target_link_libraries(test_integration_sound_file_control PRIVATE score_plugin_engine score_plugin_audio)
  target_compile_definitions(test_integration_sound_file_control PRIVATE SCORE_TEST_AUDIO_IMPORT_ENGINE=1)
endif()

if(TARGET score_plugin_engine)
  score_add_test(test_integration_restartable_sound
    SOURCES RestartableSoundTest.cpp
    LIBS ${_sound_rate_libs}
    APP
    PLUGINS score_plugin_media score_plugin_scenario score_plugin_engine score_plugin_audio score_lib_process)
endif()

# They measure time, or place a take by the time they wait: nothing runs beside
# them, or a loaded machine moves their bars
foreach(_t
    test_integration_signal_display_large_array
    test_integration_record_addresses
    test_integration_record_many_addresses
    test_integration_record_session_values
    test_integration_record_close
    test_integration_record_midi_flow
    test_integration_record_session
    test_integration_record_texture
    test_integration_record_while_playing
    test_integration_play_from_here)
  if(TEST ${_t})
    set_tests_properties(${_t} PROPERTIES RUN_SERIAL TRUE)
    set_property(TEST ${_t} APPEND PROPERTY LABELS timing)
  endif()
endforeach()

# Where the start marker is, playback starts there, whatever started it; and
# navigating while it plays keeps it the playback of what was started.
score_add_test(test_integration_start_marker_play
  SOURCES StartMarkerPlayTest.cpp
  GUI
  PLUGINS score_plugin_engine score_plugin_scenario score_lib_process
          score_plugin_audio score_plugin_deviceexplorer score_plugin_dataflow)
