# Unit tests: pure logic, no application context. Fast to build and run.

score_add_test(test_unit_uuid_key_stream
  SOURCES UuidKeyStreamTest.cpp)

score_add_test(test_unit_uuid_key_hash
  SOURCES UuidKeyHashTest.cpp)

score_add_test(test_unit_timeval_stream
  SOURCES TimeValStreamTest.cpp
  PLUGINS score_lib_process)

# A TimeVal as text counts hours past a day.
score_add_test(test_unit_timeval_text
  SOURCES TimeValTextTest.cpp
  PLUGINS score_lib_process)

score_add_test(test_unit_address
  SOURCES AddressParseTest.cpp
  PLUGINS score_lib_state)

# The stepped clock's gate leaves the audio thread when the tick is replaced.
if(TARGET score_plugin_engine)
  score_add_test(test_unit_step_gate_release
    SOURCES StepGateReleaseTest.cpp
    PLUGINS score_plugin_engine)
endif()

# A blacklisted add-on, listed without a plug-in, is left out of the order in
# which the plug-ins are loaded.
score_add_test(test_unit_plugin_dependency_graph
  SOURCES PluginDependencyGraphTest.cpp)

# --- project archives (zip) -------------------------------------------------
score_add_test(test_unit_zip_tools
  SOURCES ZipToolsTest.cpp
  PLUGINS score_lib_base)

# An async RecursiveWatch scan stops before its owner is destroyed.
score_add_test(test_unit_recursive_watch_cancel
  SOURCES RecursiveWatchCancelTest.cpp
  PLUGINS score_lib_base)

# A FileWatch's poll timer stays on the thread that armed it, so ~FileWatch
# can kill it. Armed on one thread and destroyed from another, the timer was
# left registered in a pool thread's dispatcher pointing at freed memory --
# an access violation on exit (0xC0000005 on Windows).
score_add_test(test_unit_file_watch_thread_affinity
  SOURCES FileWatchThreadAffinityTest.cpp
  PLUGINS score_lib_base)

# --- project consolidation primitives (score_lib_base) ---------------------
# Path math against explicit roots, file-name sanitizing, destination
# placement. No document, no app: this is the layer everything else builds on.
score_add_test(test_unit_project_files
  SOURCES ProjectFilesTest.cpp)

# The document-free score::locateFilePath(QString) overload: <LIBRARY>: out of
# QSettings, with no roots. A different function from the ProjectFiles.hpp one
# above despite the shared name.
score_add_test(test_unit_locate_file_path
  SOURCES LocateFilePathTest.cpp)

# Zip writing (miniz, vendored in 3rdparty/zipdownloader) behind score's API.
score_add_test(test_unit_zip
  SOURCES ZipTest.cpp)
target_compile_definitions(test_unit_zip PRIVATE
  "SCORE_TEST_ZIP_DIR=\"${SCORE_ROOT_SOURCE_DIR}/tests/testdata/zip-links\"")

# The folder index relinking searches with.
score_add_test(test_unit_file_index
  SOURCES FileIndexTest.cpp
  PLUGINS score_lib_process)

# What the file traversal of the project file operations hands them.
score_add_test(test_unit_external_file_map
  SOURCES ExternalFileMapTest.cpp
  PLUGINS score_lib_process)

# --- regression: per-app interface-list lookup in port deserialization -----
# Boots two headless apps in one process and round-trips ControlInlet /
# ControlOutlet through Process::load_inlet / load_outlet in each: a stale
# function-local static cache of the first app's PortFactoryList would be a
# heap-use-after-free in the second round. Needs the full app (APP) so the
# dynamic plugins that register the port factories (score_plugin_dataflow)
# are loaded from <build>/plugins.
score_add_test(test_unit_port_factory_reuse
  SOURCES PortFactoryListReuseTest.cpp
  APP
  PLUGINS score_lib_process)

# --- a saved port whose type is not registered loads as a generic port --
# APP: the known port types of the same list come from score_plugin_dataflow.
score_add_test(test_unit_unknown_port_type
  SOURCES UnknownPortTypeTest.cpp
  APP
  PLUGINS score_lib_process)

# --- the file-chooser ports round-trip their "Filters" setting -----------
# APP for the same reason as the test above: the FileChooser factory lives in
# score_plugin_dataflow and the AudioFileChooser one in score_plugin_media,
# both of which are discovered from <build>/plugins.
score_add_test(test_unit_filechooser_filters
  SOURCES FileChooserFiltersRoundtripTest.cpp
  APP
  PLUGINS score_lib_process)

# The knob's needle stays inside the dial at every zoom.
score_add_test(test_unit_knob_geometry
  SOURCES KnobGeometryTest.cpp
  APP)

# Graphics-view combo box: drop-down editor and free-value entry.
# The window's surface levels and the checked tool buttons' tile
score_add_test(test_unit_application_style_surfaces
  SOURCES ApplicationStyleSurfacesTest.cpp
  LIBS phantomstyle
  GUI)
target_compile_definitions(test_unit_application_style_surfaces PRIVATE
  "SCORE_TEST_SKIN_DIR=\"${SCORE_ROOT_SOURCE_DIR}/src/lib/resources/skin\"")

score_add_test(test_unit_graphics_combo
  SOURCES GraphicsComboTest.cpp
  LIBS phantomstyle
  APP)

# Return in a focused field ends the edit and does not reach the transport's
# shortcut. Real key events, through the platform and the shortcut map.
score_add_test(test_unit_single_line_editor_keys
  SOURCES SingleLineEditorKeysTest.cpp
  GUI
  PLUGINS score_plugin_scenario)
target_link_libraries(test_unit_single_line_editor_keys PRIVATE ${QT_PREFIX}::GuiPrivate)

score_add_test(test_unit_graphics_int_spinbox_stepper
  SOURCES GraphicsIntSpinboxStepperTest.cpp
  APP)

# A combo box port takes an entry's label for that entry's value.
score_add_test(test_unit_combobox_label
  SOURCES ComboBoxLabelTest.cpp
  PLUGINS score_lib_process
  APP)

# The list, note matrix and channel mask widgets of the MIDI objects.
score_add_test(test_unit_graphics_list_widgets
  SOURCES GraphicsListWidgetsTest.cpp
  APP)

# Double-click on a control puts it back to the default the process declared.
score_add_test(test_unit_slider_defaults
  SOURCES SliderDefaultsTest.cpp
  APP)

score_add_test(test_unit_tree_node SOURCES TreeNodeTest.cpp)

# Editing the messages of a state: one balanced reset per edit, so that the
# execution component hears about it exactly once.
score_add_test(test_unit_state_message_edit
  SOURCES StateMessageEditTest.cpp
  APP
  PLUGINS score_plugin_scenario)

# Addresses naming a document object carry an anchor to that object.
if(TARGET score_plugin_fx)
  score_add_test(test_unit_address_anchor
    SOURCES AddressAnchorTest.cpp
    APP
    PLUGINS score_plugin_fx score_plugin_scenario)
endif()

# The scenes of an interval in the document: commands and files.
score_add_test(test_unit_scene_model
  SOURCES SceneModelTest.cpp
  APP
  PLUGINS score_plugin_scenario score_plugin_engine score_lib_process)
target_compile_definitions(test_unit_scene_model PRIVATE
  "SCORE_SOURCE_DIR=\"${SCORE_ROOT_SOURCE_DIR}\"")

# A value on the clipboard: as score data and as text, and fitted to its target.
score_add_test(test_unit_value_clipboard
  SOURCES ValueClipboardTest.cpp
  APP
  PLUGINS score_lib_state)

# "Copy value" / "Paste value" on a control, and the undo of a paste.
if(TARGET score_plugin_fx)
  score_add_test(test_unit_control_clipboard
    SOURCES ControlClipboardTest.cpp
    APP
    PLUGINS score_plugin_fx score_lib_process score_plugin_scenario)
endif()

# Scriptable namespace of the local device.
if(TARGET score_plugin_fx)
  score_add_test(test_unit_scriptable_controls
    SOURCES ScriptableControlsTest.cpp
    APP
    PLUGINS score_plugin_fx score_plugin_automation score_plugin_js score_plugin_engine
            score_plugin_deviceexplorer score_plugin_scenario)
endif()

# The PipeWire video input panel: a picker over the live nodes.
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_pipewire_settings_widget
    SOURCES PipewireSettingsWidgetTest.cpp
    APP
    PLUGINS score_plugin_gfx score_lib_device)
endif()

# Sample-rate conversion in the sound nodes: a file whose rate differs from the
# graph's must keep its pitch and its speed. The stretchers are header-only and
# instantiated here, so the test links what they call into directly.
score_add_test(test_unit_sound_rate_conversion
  SOURCES SoundRateConversionTest.cpp
  LIBS ${_sound_rate_libs})

# --- clips on a track: the engine's own test, run here too -------------------
score_add_test(test_unit_track
  SOURCES "${SCORE_ROOT_SOURCE_DIR}/3rdparty/libossia/tests/Editor/TrackTest.cpp"
  LIBS ${_sound_rate_libs})
# Clips bring nodes in and out of the graph while it plays.
score_add_test(test_unit_dataflow_graph
  SOURCES "${SCORE_ROOT_SOURCE_DIR}/3rdparty/libossia/tests/Dataflow/DataflowTest.cpp"
  LIBS ${_sound_rate_libs})
target_include_directories(test_unit_dataflow_graph PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/libossia/tests/catch")

score_add_test(test_unit_short_loops
  SOURCES "${SCORE_ROOT_SOURCE_DIR}/3rdparty/libossia/tests/Editor/ShortLoopTest.cpp"
  LIBS ${_sound_rate_libs})
target_include_directories(test_unit_short_loops PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")

score_add_test(test_unit_launcher
  SOURCES "${SCORE_ROOT_SOURCE_DIR}/3rdparty/libossia/tests/Editor/LauncherTest.cpp"
  LIBS ${_sound_rate_libs})
target_include_directories(test_unit_launcher PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")

# What plays in an interval whose speed is anything.
score_add_test(test_unit_speeds
  SOURCES "${SCORE_ROOT_SOURCE_DIR}/3rdparty/libossia/tests/Editor/SpeedTest.cpp"
  LIBS ${_sound_rate_libs})

score_add_test(test_unit_interval_ramps
  SOURCES "${SCORE_ROOT_SOURCE_DIR}/3rdparty/libossia/tests/Editor/ScenarioLaunchTest.cpp"
  LIBS ${_sound_rate_libs})
target_include_directories(test_unit_interval_ramps PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}" "${SCORE_ROOT_SOURCE_DIR}/3rdparty/libossia/tests/catch")

# Tracks in a document: saving, commands and undo, playback of the whole.
if(TARGET score_plugin_clips AND TARGET score_plugin_media)
  score_add_test(test_unit_clips
    SOURCES ClipsTest.cpp
    LIBS ${_sound_rate_libs}
    APP
    PLUGINS score_plugin_clips score_plugin_media score_plugin_engine score_plugin_scenario
            score_plugin_audio score_plugin_curve score_lib_process)
  if(TARGET score_plugin_nodal)
    score_add_test(test_unit_clip_inputs
      SOURCES ClipInputsTest.cpp
      APP
      PLUGINS score_plugin_clips score_plugin_nodal score_plugin_media score_plugin_engine
              score_plugin_scenario score_plugin_audio score_plugin_curve score_lib_process)
  endif()
  if(TARGET score_plugin_nodal AND TARGET score_plugin_gfx)
    score_add_test(test_unit_clip_ports
      SOURCES ClipPortsTest.cpp
      APP
      PLUGINS score_plugin_clips score_plugin_nodal score_plugin_media score_plugin_engine
              score_plugin_scenario score_plugin_audio score_plugin_automation score_plugin_curve
              score_plugin_gfx
              score_lib_process)
    score_add_test(test_unit_outputs
      SOURCES OutputsTest.cpp
      APP
      PLUGINS score_plugin_clips score_plugin_nodal score_plugin_media score_plugin_engine
              score_plugin_scenario score_plugin_audio score_plugin_automation score_plugin_curve
              score_plugin_gfx
              score_lib_process)
  endif()
  if(TARGET score_plugin_nodal)
    score_add_test(test_unit_clip_seek
      SOURCES ClipSeekTest.cpp
      APP
      PLUGINS score_plugin_clips score_plugin_media score_plugin_engine score_plugin_scenario
              score_plugin_audio score_plugin_curve score_plugin_nodal
              score_lib_process)
    if(TARGET score_plugin_js)
      target_link_libraries(test_unit_clip_seek PRIVATE score_plugin_js)
      target_compile_definitions(test_unit_clip_seek PRIVATE SCORE_TEST_HAS_JS)
    endif()
  endif()
  score_add_test(test_unit_clip_launcher
    SOURCES ClipLauncherTest.cpp
    LIBS ${_sound_rate_libs}
    APP
    PLUGINS score_plugin_clips score_plugin_media score_plugin_midi score_plugin_engine score_plugin_scenario
            score_plugin_audio score_plugin_curve score_lib_process)
endif()
# What enters and leaves clips: notes, scenes, states.
if(TARGET score_plugin_clips AND TARGET score_plugin_fx)
  score_add_test(test_unit_clips_forwarding
    SOURCES ClipsForwardingTest.cpp
    APP
    PLUGINS score_plugin_clips score_plugin_midi score_plugin_automation score_plugin_curve
            score_plugin_fx score_plugin_engine score_plugin_scenario score_plugin_audio
            score_plugin_dataflow score_lib_process)
endif()

# The waveform a soundfile control draws for a file that is already decoded.
if(TARGET score_plugin_media)
  score_add_test(test_unit_waveform_button
    SOURCES WaveformButtonTest.cpp
    APP
    PLUGINS score_plugin_media score_lib_process)

  # The waveform renderer the soundfile control and custom items draw with.
  score_add_test(test_unit_waveform_renderer
    SOURCES WaveformRendererTest.cpp
    APP
    PLUGINS score_plugin_media score_lib_process)

  # The folders of sound files halp::sound_set ports name.
  if(TARGET score_plugin_avnd)
    score_add_test(test_unit_sound_set
      SOURCES SoundSetTest.cpp
      APP
      PLUGINS score_plugin_avnd score_plugin_media score_lib_process)
  endif()

  # Which decoding backend a file lands on, and that each one either hands back
  # a usable handle or fails without leaving a half-built one behind.
  score_add_test(test_unit_audio_file_backend
    SOURCES AudioFileBackendTest.cpp WavMetadataTest.cpp AudioImportPolicyTest.cpp
    APP
    PLUGINS score_plugin_media score_lib_process)

  # Exercise the actual writers even in an audio-import-only developer build.
  score_add_test(test_unit_audio_writer_round_trip
    SOURCES AudioWriterRoundTripTest.cpp
    APP
    PLUGINS score_plugin_media score_lib_process)

  target_include_directories(test_unit_audio_writer_round_trip PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-fx"
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-recording"
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include")

  if(TARGET score_plugin_recording)
    target_link_libraries(test_unit_audio_writer_round_trip
      PRIVATE score_plugin_recording)
  else()
    set(_writer_headers "${CMAKE_CURRENT_BINARY_DIR}/audio_writer_headers")
    file(MAKE_DIRECTORY "${_writer_headers}")
    file(WRITE "${_writer_headers}/score_plugin_recording_export.h"
      "#pragma once\n#define SCORE_PLUGIN_RECORDING_EXPORT\n")
    target_include_directories(test_unit_audio_writer_round_trip
      PRIVATE "${_writer_headers}")
    target_sources(test_unit_audio_writer_round_trip PRIVATE
      "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-recording/Recording/Takes/WavStreamWriter.cpp")
  endif()

  # A sound file rewritten on disk (a new take to the same path) is loaded
  # again rather than served from the cache.
  score_add_test(test_unit_audio_file_cache
    SOURCES AudioFileCacheTest.cpp
    APP
    PLUGINS score_plugin_media score_lib_process)

  # Positioning the libav streaming node: seeks have to land where they are
  # asked to, and fetch_audio() has to honour its start argument.
  score_add_test(test_unit_sound_libav_seek
    SOURCES SoundLibavSeekTest.cpp
    PLUGINS score_plugin_media
    LIBS ${_sound_rate_libs})

  # A negative start offset delays a process's content: ticks are clipped to
  # date 0, and the file-reading sound nodes read silence before the file.
  # The libav streaming node on compressed files (FLAC, MP3, AAC, Opus,
  # Vorbis encoded by the test): start offsets, loops, and where reads land.
  score_add_test(test_unit_sound_libav_compressed
    SOURCES SoundLibavCompressedTest.cpp
    PLUGINS score_plugin_media
    LIBS ${_sound_rate_libs})

  score_add_test(test_unit_negative_start_offset
    SOURCES NegativeStartOffsetTest.cpp
    PLUGINS score_plugin_media
    LIBS ${_sound_rate_libs})

  # The min/max summary behind zoomed-out waveform drawing: it must give exactly
  # what a plain scan over every sample gives.
  score_add_test(test_unit_waveform_summary
    SOURCES WaveformSummaryTest.cpp
    APP
    PLUGINS score_plugin_media score_lib_process)
endif()

# Where a node draws its outlets when it has no inlets to balance them.
score_add_test(test_unit_outlet_layout
  SOURCES OutletLayoutTest.cpp
  APP)

# The preview widget the library shows beside a preset: only the handler that
# owns the process answers.
score_add_test(test_unit_library_preset_preview
  SOURCES LibraryPresetPreviewTest.cpp
  APP
  PLUGINS score_plugin_library score_lib_process)

# The preset tree the library shows and Forward / Back walk: folders from the
# categories, a plug-in's own presets last.
score_add_test(test_unit_preset_tree
  SOURCES PresetTreeTest.cpp
  PLUGINS score_lib_process)

# Exported classes that the MSVC ABI defines in full in their DLL: no member
# they cannot define.
score_add_test(test_unit_dll_exported_classes
  SOURCES DllExportedClassesTest.cpp
  PLUGINS score_plugin_scenario score_plugin_gfx score_lib_process)

# The preset button's Forward / Back buttons: the menu's order, from the
# preset loaded last.
score_add_test(test_unit_preset_step
  SOURCES PresetStepTest.cpp
  APP
  PLUGINS score_plugin_fx score_plugin_scenario score_lib_process)

# The runs of an Avendish device, from several threads, are published in
# order with all their outputs.
score_add_test(test_unit_avnd_run_publisher
  SOURCES AvndRunPublisherTest.cpp)
target_include_directories(test_unit_avnd_run_publisher PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-avnd")

# <PRESET>: paths: a preset saved next to its sound by the library stores it
# relative to the preset file, and the library finds it again wherever the
# folder has been moved or copied.
if(TARGET score_plugin_fx AND TARGET score_plugin_library AND TARGET score_plugin_avnd)
  score_add_test(test_unit_preset_relative_paths
    SOURCES PresetRelativePathsTest.cpp
    APP
    PLUGINS score_plugin_library score_plugin_avnd score_plugin_fx score_plugin_scenario
            score_lib_process)
  target_include_directories(test_unit_preset_relative_paths PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish"
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-avnd")
endif()

# Where a downloaded package lands: unwrapping the folder archives are built
# with, over a previous install and over entries a listing does not show.
if(TARGET score_plugin_packagemanager)
  score_add_test(test_unit_package_install
    SOURCES PackageInstallTest.cpp
    PLUGINS score_plugin_packagemanager)
endif()

# The side panes' tab buttons: which ones fold their pane, which keep a tab checked.
score_add_test(test_unit_fixed_tab_widget
  SOURCES FixedTabWidgetTest.cpp
  LIBS ${QT_PREFIX}::Widgets)

# The online examples' manifest, downloads and replaced copies, through file:// URLs.
score_add_test(test_unit_online_examples
  SOURCES OnlineExamplesTest.cpp
  LIBS ${QT_PREFIX}::Network)

# Which support package folders get loaded, and package folders removed while in use.
score_add_test(test_unit_support_packages
  SOURCES SupportPackagesTest.cpp
  PLUGINS score_plugin_library)

# The LED View's decoding: orders, ranges, gamma, wiring and universes.
if(EXISTS "${SCORE_AVND_SOURCE_DIR}/../../../3rdparty/avendish/examples/Advanced/UI/LEDView.hpp")
  score_add_test(test_unit_led_view
    SOURCES LEDViewTest.cpp
    APP
    PLUGINS score_lib_process)
  target_include_directories(test_unit_led_view
    PRIVATE "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples/Advanced")
endif()

# The Point2D View's axis mapping: an inverted range is a range.
if(EXISTS "${SCORE_AVND_SOURCE_DIR}/../../../3rdparty/avendish/examples/Advanced/UI/2DView.hpp")
  score_add_test(test_unit_point2d_view
    SOURCES Point2DViewTest.cpp
    APP
    PLUGINS score_lib_process)
  target_include_directories(test_unit_point2d_view
    PRIVATE "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples/Advanced")
endif()

# MIDI display: the window is a time chooser, sent in seconds by the node.
score_add_test(test_unit_midi_display_window
  SOURCES MidiDisplayWindowTest.cpp
  APP
  PLUGINS score_plugin_ui score_lib_process)

# Monitoring views: the mode switch's stepping, the node resize corner.
score_add_test(test_unit_monitor_interaction
  SOURCES MonitorInteractionTest.cpp
  GUI
  PLUGINS score_plugin_scenario score_lib_process score_plugin_fx score_plugin_avnd)

# Gains: position on a scale in decibels, text.
score_add_test(test_unit_gain_scale
  SOURCES GainScaleTest.cpp)

# Audio meter: ballistics per standard, scales, no allocation while running.
score_add_test(test_unit_audio_meter
  SOURCES AudioMeterTest.cpp
  PLUGINS score_plugin_ui score_lib_process)

# Monitoring rings: one continuous stream, events counted when dropped,
# taps ticked without piling up tokens.
score_add_test(test_unit_monitoring_rings
  SOURCES MonitoringRingsTest.cpp
  PLUGINS score_lib_process)

# Signal display: a fixed range for its rows.
score_add_test(test_unit_signal_display_range
  SOURCES SignalDisplayRangeTest.cpp
  APP
  PLUGINS score_plugin_ui score_lib_process)

# Signal display: every value of a tick reaches its view at its own time,
# through the Avendish binding and a cable; its timeline stays bounded.
score_add_test(test_unit_signal_display_every_value
  SOURCES SignalDisplayEveryValueTest.cpp
  GUI
  PLUGINS score_plugin_ui score_plugin_scenario score_lib_process)

# Buffer view: bytes read as elements, by type, components, stride and offset.
score_add_test(test_unit_buffer_decode
  SOURCES BufferDecodeTest.cpp
  PLUGINS score_plugin_ui)

# The comment box: trailing spaces and reflow, both QTextDocument behaviour.
score_add_test(test_unit_textbox_layout
  SOURCES TextBoxLayoutTest.cpp
  APP
  PLUGINS score_plugin_ui score_lib_process)

# Text drawn by hand in a box: in the middle of it, by what is seen.
score_add_test(test_unit_text_in_box
  SOURCES TextInBoxTest.cpp
  GUI
  PLUGINS score_lib_process)

# The border of what is selected, everywhere: a pixel of the screen.
score_add_test(test_unit_selection_border
  SOURCES SelectionBorderTest.cpp
  GUI
  PLUGINS score_lib_process)

# A name that is typed: drawn by its item, where the name is.
score_add_test(test_unit_text_editor
  SOURCES TextEditorTest.cpp
  GUI
  PLUGINS score_lib_process)

# A colour control fed from an address whose unit is not rgba.
score_add_test(test_unit_color_control_unit
  SOURCES ColorControlUnitTest.cpp
  PLUGINS score_lib_process)

# A file control clicked twice used to open two dialogs, one after the other.
score_add_test(test_unit_file_picker_reentrancy
  SOURCES FilePickerReentrancyTest.cpp)

# The one right-click type-in box: two of them used to stay up, and taking one
# down twice was a double free.
score_add_test(test_unit_right_click_widget
  SOURCES RightClickWidgetTest.cpp
  APP)

# The multi-field type-in box: clicking its second field used to take it down,
# so every coordinate but the first was unreachable.
score_add_test(test_unit_graphics_typein
  SOURCES GraphicsTypeInTest.cpp
  APP)

if(TARGET Qt6::Quick AND TARGET score_plugin_js)
  score_add_test(test_unit_imported_ui
    SOURCES ImportedUiTest.cpp
    APP
    PLUGINS score_plugin_js
    LIBS Qt6::Quick)
  # The test imports QtQuick from QML, and is not a GUI test: with a static Qt
  # nothing else links the module's plug-in.
  if(TARGET Qt6::qtquick2plugin)
    get_target_property(_quick_plugin_type Qt6::qtquick2plugin TYPE)
    if(_quick_plugin_type STREQUAL "STATIC_LIBRARY")
      target_link_libraries(test_unit_imported_ui PRIVATE Qt6::qtquick2plugin)
    endif()
  endif()

  score_add_test(test_unit_js_image
    SOURCES JsImageTest.cpp
    APP
    PLUGINS score_plugin_js)

  score_add_test(test_unit_js_variant_to_js
    SOURCES JsVariantToJsTest.cpp
    PLUGINS score_plugin_js
    LIBS ${QT_PREFIX}::Qml)
  # The controls that a script sets with Self.set, on their way to the interface.
  score_add_test(test_unit_js_control_writes
    SOURCES JsControlWritesTest.cpp
    PLUGINS score_plugin_js score_lib_process
    LIBS ${QT_PREFIX}::Qml)
  score_add_test(test_unit_js_parse_duration
    SOURCES JsParseDurationTest.cpp
    PLUGINS score_plugin_js)
endif()

if(TARGET score_plugin_controlsurface)
  # Control choice for a device parameter dropped on a Control surface.
  score_add_test(test_unit_controlsurface_control
    SOURCES ControlSurfaceControlTest.cpp
    APP
    PLUGINS score_plugin_controlsurface score_lib_process score_lib_device)
  target_include_directories(test_unit_controlsurface_control PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-controlsurface")
endif()

# Coverage of the add / edit address dialog's per-type forms.
score_add_test(test_unit_address_settings_widgets
  SOURCES AddressSettingsWidgetsTest.cpp
  APP
  PLUGINS score_plugin_deviceexplorer score_lib_device score_lib_state)

# The textual form of a value: printed by the editors, read back by the parser.
score_add_test(test_unit_value_text
  SOURCES ValueTextRoundTripTest.cpp
  APP
  PLUGINS score_lib_state)

# The shared per-type value editors used by the tree, the address panel and the
# address dialog.
score_add_test(test_unit_value_editors
  SOURCES ValueEditorsTest.cpp
  APP
  PLUGINS score_plugin_deviceexplorer score_lib_device score_lib_state)

# Device explorer tree conversion: which ossia parameters become editable
# Device::Node values (regression #2204: audio gains).
score_add_test(test_unit_device_explorer_node
  SOURCES DeviceExplorerNodeTest.cpp
  PLUGINS score_lib_device)

# Add-device dialog: switching protocol must not leave an enumerator signal in
# flight pointing at a QTreeWidgetItem the switch deleted (use-after-free in
# QTreeWidgetItem::setExpanded reported from a release build).
score_add_test(test_unit_device_edit_dialog
  SOURCES DeviceEditDialogTest.cpp
  APP
  PLUGINS score_plugin_deviceexplorer score_lib_device score_lib_state)

# The MIDI Controller's settings dialog: the picker, and the preview that has
# to follow it. Needs the full app (APP) for the library settings the device
# map index reads its packages path from.
if(TARGET score_plugin_protocols AND TARGET score_plugin_library)
  score_add_test(test_unit_midi_device_picker
    APP
    SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/MidiDevicePickerTest.cpp"
    PLUGINS score_plugin_protocols score_plugin_library score_lib_device)
  target_include_directories(test_unit_midi_device_picker PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-protocols")
endif()

# The MIDI device protocol's dispatch: the table from a channel message to the
# controls it reaches, and a description driven through a virtual MIDI port.
if(TARGET score_plugin_protocols AND OSSIA_PROTOCOL_MIDI)
  score_add_test(test_unit_midi_message_index
    SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/MidiMessageIndexTest.cpp"
    LIBS ossia)
  target_include_directories(test_unit_midi_message_index PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-protocols")
  score_add_test(test_unit_midi_device_dispatch
    SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/MidiDeviceDispatchTest.cpp"
    PLUGINS score_plugin_protocols)
  target_include_directories(test_unit_midi_device_dispatch PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-protocols")
endif()

# The DMX device's settings: the universes each transport can output.
if(TARGET score_plugin_protocols AND OSSIA_PROTOCOL_ARTNET)
  score_add_test(test_unit_artnet_settings_widget
    APP
    SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/ArtnetSettingsWidgetTest.cpp"
    PLUGINS score_plugin_protocols score_lib_device)
  target_include_directories(test_unit_artnet_settings_widget PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-protocols")
endif()

# The WebSocket device's settings: the script's host fills the address.
if(TARGET score_plugin_protocols AND OSSIA_PROTOCOL_WEBSOCKETS)
  score_add_test(test_unit_ws_protocol_settings_widget
    APP
    SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/WSProtocolSettingsWidgetTest.cpp"
    PLUGINS score_plugin_protocols score_lib_device)
endif()

# The CAN protocol's device browser entry: the .dbc databases of the user
# library, plus the default interface against an independent walk of
# /sys/class/net.
# LINUX-only: the CAN protocol is SocketCAN, and OSSIA_PROTOCOL_CAN is what
# makes Protocols::CANSpecificSettings exist. Built anywhere else the target has
# no cases at all, and a Catch2 binary that runs none of them reports failure.
if(LINUX AND TARGET score_plugin_protocols AND TARGET score_plugin_library)
  score_add_test(test_unit_can_enumerator
    SOURCES CANEnumeratorTest.cpp
    APP
    PLUGINS score_plugin_protocols score_plugin_library score_lib_device)
  target_include_directories(test_unit_can_enumerator PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-protocols")
  target_compile_definitions(test_unit_can_enumerator PRIVATE OSSIA_PROTOCOL_CAN)
endif()

# The HID protocol's device browser entry: on Linux against the /dev/hidraw
# nodes the user can open, elsewhere it must at least list one device.
if(TARGET score_plugin_protocols AND OSSIA_PROTOCOL_HID)
  score_add_test(test_unit_hid_enumerator
    SOURCES HIDEnumeratorTest.cpp
    APP
    PLUGINS score_plugin_protocols score_lib_device)
  target_include_directories(test_unit_hid_enumerator PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-protocols")
  target_compile_definitions(test_unit_hid_enumerator PRIVATE OSSIA_PROTOCOL_HID)

  # Every HID device the browser lists, added as the Device Explorer adds it:
  # connected, or not with the reason why; and input reports reaching the tree.
  score_add_test(test_unit_hid_connect
    SOURCES HIDConnectTest.cpp
    APP
    PLUGINS score_plugin_protocols score_plugin_deviceexplorer score_lib_device)
  target_include_directories(test_unit_hid_connect PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-protocols")
  target_compile_definitions(test_unit_hid_connect PRIVATE OSSIA_PROTOCOL_HID)

  # The usage page and usage a HID device is saved with, and the collection it
  # reconnects to when its path changed.
  score_add_test(test_unit_hid_settings
    SOURCES HIDSettingsTest.cpp
    APP
    PLUGINS score_plugin_protocols score_lib_device)
  target_include_directories(test_unit_hid_settings PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-protocols")

  # Raw Input mouse events written as the device's own input reports: every
  # wheel lands in the usage the report descriptor declares for it.
  score_add_test(test_unit_hid_rawinput
    SOURCES HIDRawInputReportTest.cpp)

  # Keyboard input reports as the names of the keys going down and up.
  score_add_test(test_unit_hid_key_events
    SOURCES HIDKeyEventsTest.cpp)

  # The default keyboard and mouse: every keyboard or mouse merged into the
  # parameters of one.
  score_add_test(test_unit_hid_default_input
    SOURCES HIDDefaultInputTest.cpp)
endif()

# End-to-end CAN, driven through score's JavaScript scripting API (the `Score`
# object of the console panel): a device created from a script, real frames on
# vcan0, and the resulting node tree read back through iterateDevice.
# Skips itself when vcan0 is absent.
if(LINUX AND TARGET score_plugin_protocols AND TARGET score_plugin_js)
  score_add_test(test_unit_can_scripting
    SOURCES CANScriptingTest.cpp
    APP
    PLUGINS score_plugin_js score_plugin_protocols score_lib_device
    LIBS ossia ${QT_PREFIX}::Qml)
  target_include_directories(test_unit_can_scripting PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-js"
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-protocols")
  target_compile_definitions(test_unit_can_scripting PRIVATE
    OSSIA_PROTOCOL_CAN
    SCORE_CAN_TEST_DATA="${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-protocols/Tests/data")
endif()

# The Mapper device driving libossia's QML protocol bindings: `Protocols` is a
# context property of the mapper's engine, and that engine runs on its own
# thread -- neither of which libossia's own QJSEngine-level tests can cover.
if(LINUX AND TARGET score_plugin_protocols AND TARGET score_plugin_js)
  score_add_test(test_unit_mapper_protocols
    SOURCES MapperProtocolsTest.cpp
    APP
    PLUGINS score_plugin_js score_plugin_protocols score_lib_device
    LIBS ossia ${QT_PREFIX}::Qml)
  target_include_directories(test_unit_mapper_protocols PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-js"
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-protocols")
  target_compile_definitions(test_unit_mapper_protocols PRIVATE
    "SCORE_TEST_QML_PROTOCOL_DIR=\"${SCORE_ROOT_SOURCE_DIR}/tests/testdata/protocols-qml\"")
endif()

# --- core data model (score-lib-state / score-lib-process) -----------------
score_add_test(test_unit_state_serialization
  SOURCES StateSerializationTest.cpp
  PLUGINS score_lib_state)

# Port / Cable / ProcessModel object graph + DataStream & JSON round-trips.
# What the command line means, for the flags that decide whether a dialog can
# appear before a script gets its document.
score_add_test(test_unit_application_settings
  SOURCES ApplicationSettingsTest.cpp)

# The colours a skin file does not name, and the ones a run with the colours
# switched off starts from.
score_add_test(test_unit_skin_defaults
  SOURCES SkinDefaultsTest.cpp)

# The size and hotspot of score's cursors on each platform, against what Qt's
# platform plug-ins do with a pixmap cursor.
score_add_test(test_unit_cursor_geometry
  SOURCES CursorGeometryTest.cpp)

# Each widget and window gets the cursors of its screen, on screens of
# different scales (Qt's offscreen platform with several screens).
score_add_test(test_unit_cursor_screens
  SOURCES CursorScreensTest.cpp)

score_add_test(test_unit_process_model
  SOURCES ProcessModelTest.cpp
  PLUGINS score_lib_process score_lib_state score_lib_device)

# Which ports a nodal-view node shows, and how it paginates its controls.
score_add_test(test_unit_port_visibility
  SOURCES PortVisibilityTest.cpp
  PLUGINS score_lib_process score_lib_state score_lib_device)

# Runtime-populated combobox items: what happens to the selection when the list
# changes under it, folder listing, and loading documents written before it.
score_add_test(test_unit_combobox_alternatives
  SOURCES ComboBoxAlternativesTest.cpp
  APP
  PLUGINS score_lib_process score_lib_state score_lib_device)

# Resolving an incoming value to one of a combobox's or an enum's entries:
# by value, or by position when the entries are names.
score_add_test(test_unit_control_entry_index
  SOURCES ControlEntryIndexTest.cpp
  PLUGINS score_lib_process score_lib_state score_lib_device)

score_add_test(test_unit_wavetable
  SOURCES WavetableTest.cpp
  PLUGINS score_lib_process)

score_add_test(test_unit_waveform_inlet
  SOURCES WaveformInletTest.cpp
  APP
  PLUGINS score_plugin_dataflow score_plugin_scenario score_lib_process)

score_add_test(test_unit_curve_inlet
  SOURCES CurveInletTest.cpp
  APP
  PLUGINS score_plugin_dataflow score_plugin_curve score_plugin_avnd score_plugin_scenario
          score_lib_process)

score_add_test(test_unit_curve_sample
  SOURCES CurveSampleTest.cpp
  PLUGINS score_plugin_curve)

score_add_test(test_unit_curve_roundtrip
  SOURCES CurveRoundtripTest.cpp
  APP
  PLUGINS score_plugin_curve score_lib_process)

score_add_test(test_unit_curve_edition
  SOURCES CurveEditionTest.cpp
  APP
  PLUGINS score_plugin_curve score_plugin_automation score_plugin_scenario
          score_plugin_engine score_lib_process)

# Hidden benchmark of curve edition on large automations; see the file header.
# NO_CTEST: its only case is a hidden [.tag] that prints timings.
score_add_test(test_unit_curve_bench
  SOURCES CurveBenchmark.cpp
  APP
  PLUGINS score_plugin_curve score_plugin_automation score_plugin_scenario
          score_lib_process
  NO_CTEST)

score_add_test(test_unit_automation_values
  SOURCES AutomationValueTest.cpp
  APP
  PLUGINS score_plugin_automation score_plugin_curve score_lib_process)

score_add_test(test_unit_json_double_roundtrip
  SOURCES JsonDoubleRoundtripTest.cpp
  APP
  PLUGINS score_plugin_automation score_plugin_curve score_plugin_scenario score_lib_process)

score_add_test(test_unit_point_array_serialization
  SOURCES PointArraySerializationTest.cpp
  APP
  PLUGINS score_plugin_automation score_plugin_curve score_plugin_scenario score_lib_process)

if(TARGET score_plugin_mapping)
  score_add_test(test_unit_mapping_values
    SOURCES MappingTest.cpp
    APP
    PLUGINS score_plugin_mapping score_plugin_curve score_lib_process)
endif()

if(TARGET score_plugin_mapping AND TARGET score_plugin_automation)
  score_add_test(test_unit_resize_undo
    SOURCES ResizeUndoTest.cpp
    APP
    PLUGINS score_plugin_scenario score_plugin_automation score_plugin_mapping
            score_plugin_curve score_plugin_engine score_lib_process)
endif()

score_add_test(test_unit_spline_values
  SOURCES SplineValueTest.cpp
  PLUGINS score_plugin_spline)

# --- score-plugin-midi + score-plugin-dataflow value tests -----------------
if(TARGET score_plugin_midi)
score_add_test(test_unit_midi_message
    SOURCES
      MidiMessageTest.cpp
    PLUGINS score_plugin_midi score_lib_process
    LIBS ${QT_PREFIX}::Gui)

  # Patternist's step engine, driven directly through pattern_node.
  score_add_test(test_unit_patternist_node
    SOURCES PatternistNodeTest.cpp
    PLUGINS score_plugin_midi score_lib_process
    LIBS ${QT_PREFIX}::Gui)

  # Where in the tick the pattern changes, and the patterns' names.
  score_add_test(test_unit_patternist_switch
    SOURCES PatternistSwitchTest.cpp
    APP
    PLUGINS score_plugin_midi score_lib_process score_plugin_scenario)

  score_add_test(test_unit_patternist_port
    SOURCES PatternistPortTest.cpp
    APP
    PLUGINS score_plugin_midi score_lib_process)

  # Patternist's pattern operations and the timeline layout of its steps.
  score_add_test(test_unit_patternist_edit
    SOURCES PatternistEditTest.cpp
    PLUGINS score_plugin_midi score_lib_process
    LIBS ${QT_PREFIX}::Gui)

  # Patternist under stress: real-time safety, stuck notes, hostile documents
  score_add_test(test_unit_patternist_robustness
    SOURCES PatternistRobustnessTest.cpp
    APP
    PLUGINS score_plugin_midi score_lib_process score_plugin_scenario)

  # Piano roll rows: skin tints, and the cached rows redrawn on a skin change.
  score_add_test(test_unit_midi_row_tints
    SOURCES MidiRowTintsTest.cpp
    APP
    PLUGINS score_plugin_midi score_lib_process)

  # The piano roll draws the score's bar lines in musical mode.
  score_add_test(test_unit_midi_bar_grid
    SOURCES MidiBarGridTest.cpp
    GUI
    APP
    PLUGINS score_plugin_midi score_plugin_scenario score_lib_process)

  # A MIDI file is placed by its quarters whatever its tempo, and a looper's
  # take keeps the tempo it was played at.
  if(TARGET score_plugin_fx)
    score_add_test(test_unit_midi_file_tempo
      SOURCES MidiFileTempoTest.cpp
      APP
      PLUGINS score_plugin_midi score_plugin_fx score_plugin_scenario score_lib_process)

    # Notes edited in the piano roll while the score plays are played, for a
    # MIDI process made by hand, from a file or from a looper's take, before
    # or during playback.
    score_add_test(test_unit_midi_edit_while_playing
      SOURCES MidiEditWhilePlayingTest.cpp
      APP
      PLUGINS score_plugin_midi score_plugin_fx score_plugin_dataflow score_plugin_engine score_plugin_scenario score_lib_process)
  endif()
endif()

if(TARGET score_plugin_media)
  # The step sequencer: its engine driven directly, and its model.
  score_add_test(test_unit_step_node
    SOURCES StepNodeTest.cpp
    PLUGINS score_plugin_media score_lib_process)
  score_add_test(test_unit_step_model
    SOURCES StepModelTest.cpp
    APP
    PLUGINS score_plugin_media score_plugin_audio score_lib_process)

  # The metronome: its engine driven directly, then its model, the documents
  # saved before it had controls, and the node of a playing document.
  score_add_test(test_unit_metronome_node
    SOURCES MetronomeNodeTest.cpp
    PLUGINS score_plugin_media score_lib_process)
  if(TARGET score_plugin_engine AND TARGET score_plugin_scenario)
    score_add_test(test_unit_metronome_model
      SOURCES MetronomeModelTest.cpp
      APP
      PLUGINS score_plugin_media score_plugin_audio score_plugin_library
              score_plugin_engine score_plugin_scenario score_lib_process)
  endif()
endif()

score_add_test(test_unit_path_generator_handle
  SOURCES PathGeneratorHandleTest.cpp
  APP
  PLUGINS score_lib_process)

if(TARGET score_plugin_dataflow)
  score_add_test(test_unit_dataflow_value
    SOURCES DataflowValueTest.cpp
    PLUGINS score_plugin_dataflow score_lib_process)

endif()


# --- analysis DSP ------------------------------------------------------------
if(TARGET score_plugin_analysis)
  set(_gist_dir "${3RDPARTY_FOLDER}/Gist/src")
  score_plugin_hidden_sources(_gist_hidden
      "${_gist_dir}/CoreFrequencyDomainFeatures.cpp"
      "${_gist_dir}/CoreTimeDomainFeatures.cpp"
      "${_gist_dir}/Gist.cpp"
      "${_gist_dir}/MFCC.cpp"
      "${_gist_dir}/OnsetDetectionFunction.cpp"
      "${_gist_dir}/WindowFunctions.cpp"
      "${_gist_dir}/Yin.cpp")
score_add_test(test_unit_analysis_gist
    SOURCES
      AnalysisGistTest.cpp
      ${_gist_hidden}
    PLUGINS score_plugin_analysis score_plugin_avnd)
  target_compile_definitions(test_unit_analysis_gist PRIVATE USE_OSSIA_FFT=1)
  target_include_directories(test_unit_analysis_gist SYSTEM PRIVATE "${_gist_dir}")
  target_include_directories(test_unit_analysis_gist PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-analysis")
endif()

# --- faust JIT DSP -----------------------------------------------------------
if(TARGET score_plugin_faust)
  score_add_test(test_unit_faust_dsp
    SOURCES FaustDspTest.cpp
    PLUGINS score_plugin_faust)
  target_include_directories(test_unit_faust_dsp PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-faust")
  # score_plugin_faust keeps FAUST_INCLUDE_DIR PRIVATE, so linking it does not
  # bring the faust headers along; FaustDspTest.cpp reaches libossia headers
  # that include <faust/gui/UI.h> directly. The find_package branch below
  # already does this.
  target_include_directories(test_unit_faust_dsp SYSTEM PRIVATE
    ${FAUST_INCLUDE_DIR})
else()
  find_package(Faust QUIET)
  if(FAUST_FOUND AND TARGET score_lib_process)
    score_add_test(test_unit_faust_dsp
      SOURCES FaustDspTest.cpp
      PLUGINS score_lib_process
      LIBS ${FAUST_LIBRARIES})
    target_compile_definitions(test_unit_faust_dsp PRIVATE FAUSTFLOAT=double)
    target_include_directories(test_unit_faust_dsp PRIVATE
      "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-faust")
    target_include_directories(test_unit_faust_dsp SYSTEM PRIVATE
      ${FAUST_INCLUDE_DIR})
  endif()
endif()

# A Faust DSP's library entry: declared author, copyright and license.
if(TARGET score_plugin_faust)
  score_add_test(test_unit_faust_credits
    SOURCES FaustCreditsTest.cpp
    APP
    PLUGINS score_plugin_faust)
  target_include_directories(test_unit_faust_credits PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-faust")
  target_include_directories(test_unit_faust_credits SYSTEM PRIVATE
    ${FAUST_INCLUDE_DIR})
endif()

# A JSFX's library entry: the desc, author, tags and notices of its header.
if(TARGET score_plugin_ysfx)
  score_add_test(test_unit_ysfx_credits
    SOURCES YsfxCreditsTest.cpp
    APP
    PLUGINS score_plugin_ysfx)
  target_include_directories(test_unit_ysfx_credits PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-ysfx")

  # The JSFX library takes effects with or without the .jsfx extension.
  score_add_test(test_unit_ysfx_library_scan
    SOURCES YsfxLibraryScanTest.cpp
    APP
    PLUGINS score_plugin_ysfx score_plugin_library score_plugin_scenario score_lib_process)
  target_include_directories(test_unit_ysfx_library_scan PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-ysfx")
endif()

# --- cross-implementation quantification grid parity ------------------------
# ossia::token_request vs halp::tick_musical: a native node and an avendish
# plug-in on the same score must snap to the same samples.
score_add_test(test_unit_quantification_parity
  SOURCES QuantificationParityTest.cpp
  PLUGINS score_lib_process)

# A tick split at a date keeps the musical positions of its dates, wherever
# the item ticked starts.
score_add_test(test_unit_token_request_split
  SOURCES TokenRequestSplitTest.cpp
  PLUGINS score_lib_process)
target_include_directories(test_unit_quantification_parity SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include")

# halp::next_grid_point: the next point of a grid chooser's grid in a buffer,
# for bars, note values, periods, free times and none.
score_add_test(test_unit_halp_grid
  SOURCES HalpGridTest.cpp
  PLUGINS score_lib_process)
target_include_directories(test_unit_halp_grid SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include")
# --- where launches, triggers and syncs fall in a tick of an ossia::scenario -
score_add_test(test_unit_scenario_tick_timing
  SOURCES ScenarioTickTimingTest.cpp
  PLUGINS score_lib_process)

# --- exclusive groups, dated launches, stop modes, fades and events ---------
score_add_test(test_unit_scenario_launch
  SOURCES ScenarioLaunchTest.cpp
  PLUGINS score_lib_process)

# --- the step grid the sequencers share --------------------------------------
score_add_test(test_unit_step_grid
  SOURCES
    StepGridModelTest.cpp
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/libossia/tests/Dataflow/StepGridTest.cpp"
  APP
  PLUGINS score_lib_process)

# --- effect sequencers -----------------------------------------------------
score_add_test(test_unit_effect_lanes
  SOURCES
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/libossia/tests/Dataflow/EffectLanesTest.cpp"
    EffectLanesAllocTest.cpp
  PLUGINS score_lib_process)
target_include_directories(test_unit_effect_lanes PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/libossia/tests"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/libossia/tests/catch")

score_add_test(test_unit_sequencer_speeds
  SOURCES
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/libossia/tests/Dataflow/SequencerSpeedTest.cpp"
  PLUGINS score_lib_process)
target_include_directories(test_unit_sequencer_speeds PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/libossia/tests"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/libossia/tests/catch")

# --- note rack ---------------------------------------------------------------
score_add_test(test_unit_note_rack_engine
  SOURCES
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/libossia/tests/Dataflow/NoteRackTest.cpp"
    NoteRackAllocTest.cpp
  PLUGINS score_lib_process)
target_include_directories(test_unit_note_rack_engine PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/libossia/tests"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/libossia/tests/catch")

# Its pads: commands, files, presets, and played in a document.
score_add_test(test_unit_note_rack
  SOURCES NoteRackTest.cpp
  APP
  PLUGINS score_plugin_nodal score_plugin_engine score_plugin_scenario score_plugin_js score_lib_process)
if(TARGET score_plugin_fx AND TARGET score_plugin_avnd)
  target_link_libraries(test_unit_note_rack PRIVATE score_plugin_fx score_plugin_avnd)
  target_compile_definitions(test_unit_note_rack PRIVATE SCORE_TEST_FX=1)
endif()

# --- what several cables bring to an inlet, and what leaves an interval -------
score_add_test(test_unit_forward_node
  SOURCES ForwardNodeAllocTest.cpp
          "${SCORE_ROOT_SOURCE_DIR}/3rdparty/libossia/tests/Dataflow/ForwardNodeTest.cpp"
  PLUGINS score_lib_process)
target_include_directories(test_unit_forward_node PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/libossia/tests/catch")

# --- the scenes of an interval, in the engine -------------------------------
score_add_test(test_unit_scene_clock
  SOURCES "${SCORE_ROOT_SOURCE_DIR}/3rdparty/libossia/tests/Editor/SceneClockTest.cpp"
          SceneClockAllocTest.cpp
  PLUGINS score_lib_process)
target_include_directories(test_unit_scene_clock PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/libossia/tests/catch")

# --- what feeds an inlet, in the engine -------------------------------------
score_add_test(test_unit_inlet_sources
  SOURCES "${SCORE_ROOT_SOURCE_DIR}/3rdparty/libossia/tests/Dataflow/InletSourcesTest.cpp"
          InletSourcesAllocTest.cpp
  PLUGINS score_lib_process)
target_include_directories(test_unit_inlet_sources PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/libossia/tests/catch")

# --- clips started again inside a buffer: libossia's own test, run here -----
score_add_test(test_unit_clip_restart
  SOURCES "${SCORE_ROOT_SOURCE_DIR}/3rdparty/libossia/tests/Dataflow/RestartTest.cpp"
  PLUGINS score_lib_process
  LIBS ${_sound_rate_libs})
target_include_directories(test_unit_clip_restart PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/libossia/tests/catch")
score_add_test(test_unit_clip_restart_alloc
  SOURCES ClipRestartAllocTest.cpp
  PLUGINS score_lib_process
  LIBS ${_sound_rate_libs})
target_include_directories(test_unit_clip_restart_alloc PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/libossia/tests"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/libossia/tests/catch")

# --- a bypassed node gives its input, without a jump nor an allocation ------
score_add_test(test_unit_node_bypass
  SOURCES NodeBypassTest.cpp
  PLUGINS score_lib_process)
target_include_directories(test_unit_node_bypass PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/libossia/tests"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/libossia/tests/catch")

# --- loops and jumps through graphal intervals ------------------------------
score_add_test(test_unit_scenario_graphal_loop
  SOURCES ScenarioGraphalLoopTest.cpp
  PLUGINS score_lib_process)

# --- audio DSP value-asserting tests ---------------------------------------
score_add_test(test_unit_avnd_audio_effects
  SOURCES AvndAudioEffectsTest.cpp)
target_include_directories(test_unit_avnd_audio_effects SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")

score_add_test(test_unit_avnd_midi_envelope
  SOURCES AvndMidiEnvelopeTest.cpp)
target_include_directories(test_unit_avnd_midi_envelope SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")

score_add_test(test_unit_avnd_wavecycle
  SOURCES AvndWavecycleTest.cpp)
target_include_directories(test_unit_avnd_wavecycle SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")

score_add_test(test_unit_avnd_midi_humanizer
  SOURCES AvndMidiHumanizerTest.cpp)
target_include_directories(test_unit_avnd_midi_humanizer SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")

score_add_test(test_unit_avnd_midi_delay
  SOURCES AvndMidiDelayTest.cpp)
target_include_directories(test_unit_avnd_midi_delay SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")

score_add_test(test_unit_avnd_midi_delay_presets
  SOURCES AvndMidiDelayPresetsTest.cpp)
target_include_directories(test_unit_avnd_midi_delay_presets SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")

score_add_test(test_unit_avnd_midi_life
  SOURCES AvndMidiLifeTest.cpp)
target_include_directories(test_unit_avnd_midi_life SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")

score_add_test(test_unit_avnd_midi_life_presets
  SOURCES AvndMidiLifePresetsTest.cpp)
target_include_directories(test_unit_avnd_midi_life_presets SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")

score_add_test(test_unit_avnd_midi_value_shaper
  SOURCES AvndMidiValueShaperTest.cpp)
target_include_directories(test_unit_avnd_midi_value_shaper SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")

score_add_test(test_unit_avnd_midi_humanizer_presets
  SOURCES AvndMidiHumanizerPresetsTest.cpp)
target_include_directories(test_unit_avnd_midi_humanizer_presets SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")

score_add_test(test_unit_avnd_midi_sustain_presets
  SOURCES AvndMidiSustainPresetsTest.cpp)
target_include_directories(test_unit_avnd_midi_sustain_presets SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")

score_add_test(test_unit_avnd_midi_scaler_presets
  SOURCES AvndMidiScalerPresetsTest.cpp)
target_include_directories(test_unit_avnd_midi_scaler_presets SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")

score_add_test(test_unit_avnd_midi_dispatcher_presets
  SOURCES AvndMidiDispatcherPresetsTest.cpp)
target_include_directories(test_unit_avnd_midi_dispatcher_presets SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")

score_add_test(test_unit_avnd_midi_mpe_presets
  SOURCES AvndMidiMpePresetsTest.cpp)
target_include_directories(test_unit_avnd_midi_mpe_presets SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")

score_add_test(test_unit_avnd_midi_random_sequencer
  SOURCES AvndMidiRandomSequencerTest.cpp)
target_include_directories(test_unit_avnd_midi_random_sequencer SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")

score_add_test(test_unit_avnd_midi_random_sequencer_presets
  SOURCES AvndMidiRandomSequencerPresetsTest.cpp)
target_include_directories(test_unit_avnd_midi_random_sequencer_presets SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")

score_add_test(test_unit_avnd_midi_common
  SOURCES AvndMidiCommonTest.cpp)
target_include_directories(test_unit_avnd_midi_common SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")

score_add_test(test_unit_avnd_midi_filter
  SOURCES AvndMidiFilterTest.cpp)
target_include_directories(test_unit_avnd_midi_filter SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")

score_add_test(test_unit_avnd_midi_transform
  SOURCES AvndMidiTransformTest.cpp)
target_include_directories(test_unit_avnd_midi_transform SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")

score_add_test(test_unit_avnd_midi_filter_presets
  SOURCES AvndMidiFilterPresetsTest.cpp)
target_include_directories(test_unit_avnd_midi_filter_presets SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")

score_add_test(test_unit_avnd_midi_transform_presets
  SOURCES AvndMidiTransformPresetsTest.cpp)
target_include_directories(test_unit_avnd_midi_transform_presets SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")

score_add_test(test_unit_avnd_midi_value_shaper_presets
  SOURCES AvndMidiValueShaperPresetsTest.cpp)
target_include_directories(test_unit_avnd_midi_value_shaper_presets SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")

score_add_test(test_unit_avnd_midi_sustain
  SOURCES AvndMidiSustainTest.cpp)
target_include_directories(test_unit_avnd_midi_sustain SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")

score_add_test(test_unit_avnd_midi_glide
  SOURCES AvndMidiGlideTest.cpp)
target_include_directories(test_unit_avnd_midi_glide SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")

score_add_test(test_unit_avnd_midi_scaler
  SOURCES AvndMidiScalerTest.cpp)
target_include_directories(test_unit_avnd_midi_scaler SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")

score_add_test(test_unit_avnd_midi_dispatcher
  SOURCES AvndMidiDispatcherTest.cpp)
target_include_directories(test_unit_avnd_midi_dispatcher SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")

score_add_test(test_unit_avnd_midi_mpe
  SOURCES AvndMidiMpeTest.cpp)
target_include_directories(test_unit_avnd_midi_mpe SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")

score_add_test(test_unit_avnd_midi_sync_out
  SOURCES AvndMidiSyncOutTest.cpp)
target_include_directories(test_unit_avnd_midi_sync_out SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-avnd")

# An FFT following the tick size gets back the plans of the sizes it had.
score_add_test(test_unit_fft_plan_cache
  SOURCES FftPlanCacheTest.cpp)

# Ticks smaller or larger than the block size the nodes were prepared with.
score_add_test(test_unit_audio_tick_size_change
  SOURCES AudioTickSizeChangeTest.cpp)
target_include_directories(test_unit_audio_tick_size_change SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")

score_add_test(test_unit_avnd_midi_sync_in
  SOURCES AvndMidiSyncInTest.cpp)
target_include_directories(test_unit_avnd_midi_sync_in SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")

score_add_test(test_unit_avnd_midi_sync_in_presets
  SOURCES AvndMidiSyncInPresetsTest.cpp)
target_include_directories(test_unit_avnd_midi_sync_in_presets SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")

score_add_test(test_unit_avnd_midi_sync_out_presets
  SOURCES AvndMidiSyncOutPresetsTest.cpp
  PLUGINS score_plugin_avnd)
target_include_directories(test_unit_avnd_midi_sync_out_presets SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-avnd"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include")

score_add_test(test_unit_avnd_midi_progressions
  SOURCES AvndMidiProgressionsTest.cpp)
target_include_directories(test_unit_avnd_midi_progressions SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")

score_add_test(test_unit_avnd_midi_progression_player
  SOURCES AvndMidiProgressionPlayerTest.cpp)
target_include_directories(test_unit_avnd_midi_progression_player SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")

score_add_test(test_unit_avnd_midi_progression_player_presets
  SOURCES AvndMidiProgressionPlayerPresetsTest.cpp)
target_include_directories(test_unit_avnd_midi_progression_player_presets SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")

if(TARGET gamma)
  score_add_test(test_unit_avnd_compressor_limiter_flanger
    SOURCES AvndCompressorLimiterFlangerTest.cpp)
  target_include_directories(test_unit_avnd_compressor_limiter_flanger SYSTEM PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include"
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")
  target_link_libraries(test_unit_avnd_compressor_limiter_flanger PRIVATE gamma)
endif()

score_add_test(test_unit_avnd_utilities_input_guards
  SOURCES AvndUtilitiesInputGuardsTest.cpp)
target_include_directories(test_unit_avnd_utilities_input_guards SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include"
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")

if(TARGET score_plugin_fx)
  score_add_test(test_unit_fx_audio_dsp
    SOURCES FxAudioDspTest.cpp
    PLUGINS score_plugin_fx)

  # Free metronome v2 and Rate Limiter v2: a time chooser for their period.
  score_add_test(test_unit_fx_timing
    SOURCES FxTimingTest.cpp
    PLUGINS score_plugin_fx)

  # Midi scale: every note it starts, it stops, on its own channel.
  score_add_test(test_unit_fx_midi_scale
    SOURCES FxMidiScaleTest.cpp
    PLUGINS score_plugin_fx)

  # Arpeggiator v2: the old patterns unchanged, gate, swing, accents, latch,
  # pressure, and every note it starts, it stops.
  score_add_test(test_unit_fx_arpeggiator
    SOURCES FxArpeggiatorTest.cpp
    PLUGINS score_plugin_fx)

  # Midi quantify v2: gate, trigger on release, decay, release velocity.
  score_add_test(test_unit_fx_quantifier
    SOURCES FxQuantifierTest.cpp
    PLUGINS score_plugin_fx)

  # The Arpeggiator and Midi quantify presets of the default package.
  score_add_test(test_unit_fx_arpeggiator_presets
    SOURCES FxArpeggiatorPresetsTest.cpp
    PLUGINS score_plugin_fx)
  score_add_test(test_unit_fx_quantifier_presets
    SOURCES FxQuantifierPresetsTest.cpp
    PLUGINS score_plugin_fx)

  # Chord: table, harmonizer, chance, strum, memory, MPE.
  score_add_test(test_unit_fx_chord
    SOURCES FxChordTest.cpp
    PLUGINS score_plugin_fx)

  # The Chord and Midi scale presets of the default package.
  score_add_test(test_unit_fx_chord_presets
    SOURCES FxChordPresetsTest.cpp
    PLUGINS score_plugin_fx)
  score_add_test(test_unit_fx_midi_scale_presets
    SOURCES FxMidiScalePresetsTest.cpp
    PLUGINS score_plugin_fx)

  # The value-domain ExprTK processes (Micromap, Expression Value Filter /
  # Generator, Arraymap, Arraygen) driven through GenericMathMapping, with the
  # expressions that actually ship in packages/default/Presets.
  score_add_test(test_unit_fx_expression
    SOURCES FxExpressionTest.cpp
    PLUGINS score_plugin_fx)

  # Conformance sweep over every ExprTK preset shipped in the score user
  # library: each one must compile, keep the shape its node promises, and never
  # produce a NaN or an infinity. The corpus header is generated from the .scp
  # files by tools/gen-expression-preset-corpus.js.
  score_add_test(test_unit_expression_presets
    SOURCES ExpressionPresetsTest.cpp
    PLUGINS score_plugin_fx)

  # The audio Looper, driven the way avnd's ossia binding drives it: sample
  # pointers already offset by the tick's start sample.
  score_add_test(test_unit_fx_looper
    SOURCES FxLooperTest.cpp
    PLUGINS score_plugin_fx)

  # The MIDI looper on the same transport: passes, replace and merge,
  # controllers, held notes, grace, quantize, and its takes as MIDI files.
  score_add_test(test_unit_fx_midi_looper
    SOURCES FxMidiLooperTest.cpp
    PLUGINS score_plugin_fx)

  # The value looper on the same transport: held values and impulses, layers
  # that hold a value from their first new one, chasing, and its takes.
  score_add_test(test_unit_fx_value_looper
    SOURCES FxValueLooperTest.cpp
    PLUGINS score_plugin_fx)

  # The looper presets of the default package.
  score_add_test(test_unit_fx_looper_presets
    SOURCES FxLooperPresetsTest.cpp
    PLUGINS score_plugin_fx)

endif()

# --- ExprTK wrapper ----------------------------------------------------------
# ossia::math_expression itself: the `return [...]` results protocol, the
# lexical has_variable() query the nodes switch on, ExprTK vector views and the
# score-specific function library.
score_add_test(test_unit_math_expression
  SOURCES MathExpressionTest.cpp
  LIBS ossia)

score_add_test(test_unit_audio_gain_pan
  SOURCES AudioGainPanTest.cpp)

# --- graphics control dragging (pointer lock / infinite scroller) -----------
# Drives InfiniteScroller against a fake score::PointerLock. InfiniteScroller.cpp
# is compiled into the test so that its calls bind to the fake rather than to the
# platform backend in score_lib_base.
score_add_test(test_unit_infinite_scroller
  STANDALONE
  SOURCES
    InfiniteScrollerTest.cpp
    "${SCORE_ROOT_SOURCE_DIR}/src/lib/score/graphics/InfiniteScroller.cpp"
  LIBS
    ${QT_PREFIX}::Gui
    ${QT_PREFIX}::GuiPrivate
    ${QT_PREFIX}::Widgets)
target_compile_definitions(test_unit_infinite_scroller
  PRIVATE SCORE_LIB_BASE_STATIC_DEFINE)

# Drives the note chooser through its own mouse handlers with the real
# InfiniteScroller: on the offscreen platform no pointer lock is granted, so the
# drag goes through the pointer positions.
score_add_test(test_unit_note_chooser
  SOURCES NoteChooserTest.cpp
  APP)

# Execution feedback of the time chooser: the arc must use the same mapping as
# the knob itself.
score_add_test(test_unit_time_chooser_feedback
  SOURCES TimeChooserFeedbackTest.cpp
  APP)

# The time chooser's free mode tapers through halp::time_chooser_mapper.
score_add_test(test_unit_time_chooser_taper
  SOURCES TimeChooserTaperTest.cpp
  APP
  PLUGINS score_lib_process)

# The spinbox maps the drag itself instead of going through
# InfiniteScroller::move(); APP because its header pulls in the skin.
score_add_test(test_unit_spinbox_drag
  SOURCES SpinboxDragTest.cpp
  APP)

# A digit's shortcut shown as the keyboard types it, with a French keyboard's
# locale: digits with Shift
score_add_test(test_unit_action_digit_shortcuts
  SOURCES ActionDigitShortcutTest.cpp
  APP)
set_property(TEST test_unit_action_digit_shortcuts APPEND PROPERTY
  ENVIRONMENT_MODIFICATION "LANG=set:fr_FR.UTF-8" "LC_ALL=set:fr_FR.UTF-8"
  "SCORE_TEST_EXPECT_AZERTY=set:1")

# The time spin box's minimum, negative times (start offsets), and times of
# a day or more in seconds.
score_add_test(test_unit_time_spinbox
  SOURCES TimeSpinBoxTest.cpp
  APP)

score_add_test(test_unit_avnd_audio_roundtrip
  SOURCES AvndAudioRoundtripTest.cpp
  PLUGINS score_lib_process
  APP)

# --- LV2 loading & processing, against the fixture bundle -------------------
if(TARGET score_plugin_lv2)
  score_add_test(test_unit_lv2_loading
    SOURCES LV2LoadingTest.cpp
    APP
    PLUGINS score_plugin_lv2 score_lib_process
    LIBS Lilv)
  add_dependencies(test_unit_lv2_loading score_test_gain_lv2)
  target_compile_definitions(test_unit_lv2_loading PRIVATE
    SCORE_TEST_LV2_BUNDLE="${SCORE_ROOT_BINARY_DIR}/tests/lv2/score-test-gain.lv2"
    SCORE_TEST_QT6_ELF="$<TARGET_FILE:score_plugin_lv2>")
  target_include_directories(test_unit_lv2_loading PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-lv2"
    "${LV2_PATH}"
    $<TARGET_PROPERTY:Suil,INTERFACE_INCLUDE_DIRECTORIES>
    "${OSSIA_3RDPARTY_FOLDER}/readerwriterqueue")
endif()

# An item deleted from inside its own event delivery corrupts QGraphicsScene's
# mouse-grabber stack; deleteGraphicsItem/Object defer past the delivery.
score_add_test(test_unit_graphics_item_delete
  SOURCES GraphicsItemDeleteTest.cpp
  APP)

# The bar lines and sub-divisions of the full view reach the right edge of
# what it shows, however far in it is zoomed.
score_add_test(test_unit_musical_grid
  SOURCES MusicalGridTest.cpp
  APP
  PLUGINS score_plugin_scenario)

# Nodes of a Nodal process copy and paste with their cables.
score_add_test(test_unit_nodal_copy_paste
  SOURCES NodalCopyPasteTest.cpp
  GUI
  APP
  PLUGINS score_plugin_nodal score_plugin_scenario score_plugin_automation score_plugin_media)

# The effect sequencers: commands, files, presets, and their lanes played.
if(TARGET score_plugin_fx)
  score_add_test(test_unit_effect_sequencer
    SOURCES EffectSequencerTest.cpp
    APP
    PLUGINS score_plugin_nodal score_plugin_engine score_plugin_scenario score_plugin_fx score_plugin_avnd score_lib_process)
  if(TARGET score_plugin_js)
    target_link_libraries(test_unit_effect_sequencer PRIVATE score_plugin_js)
    target_compile_definitions(test_unit_effect_sequencer PRIVATE SCORE_TEST_HAS_JS)
  endif()
  target_compile_definitions(test_unit_effect_sequencer PRIVATE
    SCORE_TEST_EFFECT_SEQUENCER_SCORE="${SCORE_ROOT_SOURCE_DIR}/tests/testdata/effect-sequencer-mute-key.score")
endif()

# What the views of the effect and of the pattern sequencers have in common.
if(TARGET score_plugin_midi)
  score_add_test(test_unit_step_views
    SOURCES StepViewsTest.cpp
    APP
    PLUGINS score_plugin_nodal score_plugin_midi score_plugin_engine score_plugin_scenario score_lib_process)
endif()

# Undo and redo against the file of the document.
if(TARGET score_plugin_fx AND TARGET score_plugin_js AND TARGET score_plugin_clips)
  score_add_test(test_unit_document_undo
    SOURCES DocumentUndoTest.cpp
    APP
    PLUGINS score_plugin_nodal score_plugin_clips score_plugin_engine score_plugin_scenario
            score_plugin_fx score_plugin_avnd score_plugin_js score_plugin_media
            score_lib_process)
endif()

# Lanes of several types at once.
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_effect_sequencer_types
    SOURCES EffectSequencerTypesTest.cpp
    APP
    PLUGINS score_plugin_nodal score_plugin_engine score_plugin_scenario score_plugin_gfx score_lib_process)
  score_add_test(test_unit_effect_lane_plays
    SOURCES EffectLanePlaysTest.cpp
    APP
    PLUGINS score_plugin_nodal score_plugin_engine score_plugin_scenario score_plugin_gfx score_lib_process)
endif()

# The process picker: search, keyboard navigation, presets.
score_add_test(test_unit_process_picker
  SOURCES ProcessPickerTest.cpp
  APP
  PLUGINS score_plugin_library score_plugin_automation)
if(TARGET score_plugin_clips)
  target_link_libraries(test_unit_process_picker PRIVATE score_plugin_clips)
  target_compile_definitions(test_unit_process_picker PRIVATE SCORE_TEST_HAS_CLIPS)
endif()

# Snippets: timeline content saved in the library and listed with the processes.
score_add_test(test_unit_snippet_library
  SOURCES SnippetLibraryTest.cpp
  APP
  PLUGINS score_plugin_scenario score_plugin_library score_plugin_automation score_plugin_media)

# The time ruler's ticks are a few pixels apart and labelled with their time at
# every zoom, on its graduation thresholds too.
score_add_test(test_unit_time_ruler
  SOURCES TimeRulerTest.cpp
  PLUGINS score_plugin_scenario)

# The transport's bar readout in every time signature, and the grid its pulse
# indicator lays the pulses of a bar on.
score_add_test(test_unit_musical_position
  SOURCES MusicalPositionTest.cpp
  PLUGINS score_plugin_scenario)

# --- PipeWire quantum handling ---------------------------------------------
# Only built where pipewire headers are available (pipewire::pipewire is
# created by libossia's deps when they are found).
if(TARGET pipewire::pipewire)
  # The graph quantum is a global negotiation the engine does not control
  # (competing node.force-quantum clients, global clock.force-quantum,
  # quantum-floor/limit clamping). Pure cycle policy: chunk splitting,
  # once-per-reconfiguration logging, scratch-pointer assembly.
  score_add_test(test_unit_pipewire_quantum
    SOURCES PipewireQuantumTest.cpp)

  # End-to-end against a private pipewire daemon spawned in a scratch
  # PIPEWIRE_RUNTIME_DIR (skips when no daemon can be started): the graph
  # is pinned to a quantum the engine did not ask for and the engine must
  # keep ticking in slices of its configured block size instead of going
  # silent.
  score_add_test(test_unit_pipewire_protocol_quantum
    SOURCES PipewireProtocolQuantumTest.cpp)
  get_target_property(_pw_includes pipewire::pipewire INTERFACE_INCLUDE_DIRECTORIES)
  if(_pw_includes)
    target_include_directories(test_unit_pipewire_protocol_quantum SYSTEM PRIVATE ${_pw_includes})
  endif()
endif()

# --- Plug-in scanner ("puppet") protocol helpers ----------------------------
# Unescaped plug-in metadata used to break entire scan replies; the request
# id / port / token argv protocol routes replies to the right scan session.
score_add_test(test_unit_puppet_json
  SOURCES PuppetJsonTest.cpp)

# Versioned scan-cache blob + healing of caches polluted by the fixed-port
# cross-instance duplication bug (200+ copies per plug-in were observed).
score_add_test(test_unit_audio_plugin_cache
  SOURCES AudioPluginCacheTest.cpp
  PLUGINS score_plugin_media)

# --- optional dynamic dependencies ------------------------------------------
# A library that is not installed must leave its loader unavailable instead of
# throwing out of instance().
score_add_test(test_unit_dynamic_library
  SOURCES DynamicLibraryTest.cpp)

# --- video input timeouts ---------------------------------------------------
# Blocking libav I/O on a device or stream that stops answering: the deadline
# libav polls, and the abort that lets close_file() join its buffer thread.
# The two end-to-end cases drive CameraInput / LibavStreamInput against a local
# server that accepts and then stays silent, which used to block forever.
if(TARGET score_plugin_media)
  score_add_test(test_unit_libav_interrupt
    SOURCES LibavInterruptTest.cpp
    PLUGINS score_plugin_media
    LIBS ${QT_PREFIX}::Network)
  target_include_directories(test_unit_libav_interrupt PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-media")
endif()

# The shared scan state machine, end-to-end against a scriptable fake puppet:
# session-token isolation, crash/timeout single-failure, reply-vs-exit races,
# clean cancellation of a scan in progress.
if(SCORE_HAS_FAKE_PUPPET)
  score_add_test(test_unit_plugin_scanner
    SOURCES PluginScannerTest.cpp
    PLUGINS score_plugin_media)
  add_dependencies(test_unit_plugin_scanner score_test_fake_puppet)
  target_compile_definitions(test_unit_plugin_scanner PRIVATE
    SCORE_FAKE_PUPPET="$<TARGET_FILE:score_test_fake_puppet>")
endif()

# Per-backend scan-reply parsing + cache healing.
if(TARGET score_plugin_vst)
  score_add_test(test_unit_vst_scan_reply
    SOURCES VstScanReplyTest.cpp
    PLUGINS score_plugin_vst)
  target_include_directories(test_unit_vst_scan_reply PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-vst")

  # The controls of a VST that is not installed still get a slider.
  score_add_test(test_unit_vst_missing_plugin_control
    SOURCES VstMissingPluginControlTest.cpp
    GUI
    PLUGINS score_plugin_scenario score_plugin_automation score_plugin_dataflow
            score_lib_process score_plugin_media score_plugin_vst)
  target_include_directories(test_unit_vst_missing_plugin_control PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-vst")

  # A tick longer than a VST 2 plug-in's block size reaches it in blocks.
  score_add_test(test_unit_vst_node_blocks
    SOURCES VstNodeBlocksTest.cpp
    PLUGINS score_lib_process score_plugin_vst)
  target_include_directories(test_unit_vst_node_blocks PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-vst")

  # The time info a VST 2 plug-in reads is a stopped transport until it plays.
  score_add_test(test_unit_vst_time_info
    SOURCES VstTimeInfoTest.cpp
    PLUGINS score_lib_process score_plugin_vst)
  target_include_directories(test_unit_vst_time_info PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-vst")

  # The scan puppet on a VST 2 shell, several plug-ins in one file as
  # lsp-plugins.so, and on a plain plug-in that asks for its ID in the same way.
  if(TARGET ossia-score-vstpuppet)
    foreach(fixture shell plain)
      add_library(score_test_vst_${fixture} MODULE vst-fixtures/ShellPlugin.cpp)
      target_include_directories(score_test_vst_${fixture} PRIVATE
        "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-vst")
      if(APPLE)
        # A VST 2 plug-in is a bundle on macOS
        set_target_properties(score_test_vst_${fixture} PROPERTIES
          BUNDLE TRUE BUNDLE_EXTENSION vst)
        set(score_test_vst_${fixture}_path "$<TARGET_BUNDLE_DIR:score_test_vst_${fixture}>")
      else()
        set(score_test_vst_${fixture}_path "$<TARGET_FILE:score_test_vst_${fixture}>")
      endif()
    endforeach()
    target_compile_definitions(score_test_vst_plain PRIVATE SCORE_TEST_VST_NOT_A_SHELL)
    score_add_test(test_unit_vst_puppet_shell
      SOURCES VstPuppetShellTest.cpp
      GUI
      PLUGINS score_plugin_media score_plugin_vst)
    target_include_directories(test_unit_vst_puppet_shell PRIVATE
      "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-vst")
    add_dependencies(test_unit_vst_puppet_shell
      ossia-score-vstpuppet score_test_vst_shell score_test_vst_plain)
    target_compile_definitions(test_unit_vst_puppet_shell PRIVATE
      SCORE_VST_PUPPET="$<TARGET_FILE:ossia-score-vstpuppet>"
      SCORE_VST_SHELL="${score_test_vst_shell_path}"
      SCORE_VST_PLAIN="${score_test_vst_plain_path}")

    # The plug-ins of a shell are created, saved and opened again on their own
    score_add_test(test_unit_vst_shell_plugins
      SOURCES VstShellPluginTest.cpp
      APP
      PLUGINS score_lib_process score_plugin_vst)
    target_include_directories(test_unit_vst_shell_plugins PRIVATE
      "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-vst")
    add_dependencies(test_unit_vst_shell_plugins score_test_vst_shell)
    target_compile_definitions(test_unit_vst_shell_plugins PRIVATE
      SCORE_VST_SHELL="${score_test_vst_shell_path}")
  endif()

  # A VST 2 plug-in that receives MIDI events gets a MIDI input, synth or not.
  if(UNIX AND NOT APPLE)
    add_library(score_test_vst_unflagged_instrument MODULE
      vst-fixtures/UnflaggedInstrument.cpp)
    target_include_directories(score_test_vst_unflagged_instrument PRIVATE
      "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-vst")

    # A VST 2 effect whose simulated editor sends audioMasterAutomate in the
    # parameter's own unit, as some DPF builds do.
    add_library(score_test_vst_edited_effect MODULE
      vst-fixtures/EditedEffect.cpp)
    target_include_directories(score_test_vst_edited_effect PRIVATE
      "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-vst")
    score_add_test(test_unit_vst_midi_input
      SOURCES VstMidiInputTest.cpp
      APP
      PLUGINS score_lib_process score_plugin_vst)
    target_include_directories(test_unit_vst_midi_input PRIVATE
      "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-vst")
    add_dependencies(test_unit_vst_midi_input score_test_vst_unflagged_instrument)
    target_compile_definitions(test_unit_vst_midi_input PRIVATE
      SCORE_VST_UNFLAGGED_INSTRUMENT="$<TARGET_FILE:score_test_vst_unflagged_instrument>")

    # A new VST 2 process is on the program the plug-in opens on, or on its
    # first when it opens on none.
    add_library(score_test_vst_unprogrammed_instrument MODULE
      vst-fixtures/UnflaggedInstrument.cpp)
    target_include_directories(score_test_vst_unprogrammed_instrument PRIVATE
      "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-vst")
    target_compile_definitions(score_test_vst_unprogrammed_instrument PRIVATE
      SCORE_TEST_VST_NO_INITIAL_PROGRAM)
    score_add_test(test_unit_vst_fresh_state
      SOURCES VstFreshStateTest.cpp
      APP
      PLUGINS score_lib_process score_plugin_vst)
    target_include_directories(test_unit_vst_fresh_state PRIVATE
      "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-vst")
    add_dependencies(test_unit_vst_fresh_state
      score_test_vst_unflagged_instrument score_test_vst_unprogrammed_instrument)
    target_compile_definitions(test_unit_vst_fresh_state PRIVATE
      SCORE_VST_UNFLAGGED_INSTRUMENT="$<TARGET_FILE:score_test_vst_unflagged_instrument>"
      SCORE_VST_UNPROGRAMMED_INSTRUMENT="$<TARGET_FILE:score_test_vst_unprogrammed_instrument>")

    # A VST 2 process saves the program its plug-in is on and restores it
    # before its state, parameters or chunk.
    add_library(score_test_vst_chunk_instrument MODULE
      vst-fixtures/UnflaggedInstrument.cpp)
    target_include_directories(score_test_vst_chunk_instrument PRIVATE
      "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-vst")
    target_compile_definitions(score_test_vst_chunk_instrument PRIVATE
      SCORE_TEST_VST_CHUNKS)
    score_add_test(test_unit_vst_program_state
      SOURCES VstProgramStateTest.cpp
      GUI
      APP
      PLUGINS score_lib_process score_plugin_vst)
    target_include_directories(test_unit_vst_program_state PRIVATE
      "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-vst")
    add_dependencies(test_unit_vst_program_state
      score_test_vst_unflagged_instrument score_test_vst_chunk_instrument)
    target_compile_definitions(test_unit_vst_program_state PRIVATE
      SCORE_VST_UNFLAGGED_INSTRUMENT="$<TARGET_FILE:score_test_vst_unflagged_instrument>"
      SCORE_VST_CHUNK_INSTRUMENT="$<TARGET_FILE:score_test_vst_chunk_instrument>"
      SCORE_VST2_DOCUMENTS_DIR="${SCORE_ROOT_SOURCE_DIR}/tests/testdata/vst2")
  endif()

  # A system-exclusive message reaches a VST 2 synth as one VstMidiSysexEvent.
  score_add_test(test_unit_vst_midi_events
    SOURCES VstMidiEventsTest.cpp
    PLUGINS score_lib_process)
  target_include_directories(test_unit_vst_midi_events PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-vst")
endif()

if(TARGET score_plugin_vst3)
  # The controls and the state of a VST3 that is not installed.
  score_add_test(test_unit_vst3_missing_plugin
    SOURCES Vst3MissingPluginTest.cpp
    APP
    PLUGINS score_plugin_vst3 score_plugin_scenario score_lib_process
    LIBS sdk_common sdk_hosting)
  target_include_directories(test_unit_vst3_missing_plugin PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-vst3")

  score_add_test(test_unit_vst3_scan_reply
    SOURCES Vst3ScanReplyTest.cpp
    PLUGINS score_plugin_vst3
    LIBS sdk_common sdk_hosting)
  target_include_directories(test_unit_vst3_scan_reply PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-vst3")

  # A resizable editor follows its window, at a size it takes.
  score_add_test(test_unit_vst3_window_resize
    SOURCES Vst3WindowResizeTest.cpp
    LIBS sdk_common ${QT_PREFIX}::Widgets)
  target_include_directories(test_unit_vst3_window_resize PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-vst3")

  # A system-exclusive message reaches a VST 3 plug-in as one kMidiSysEx event.
  score_add_test(test_unit_vst3_midi_events
    SOURCES Vst3MidiEventsTest.cpp
    PLUGINS score_lib_process
    LIBS sdk_common)
  target_include_directories(test_unit_vst3_midi_events PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-vst3")

  # The parameter changes the node gives a plug-in reach it in one block, and
  # the ones the plug-in gives back do not pile up.
  score_add_test(test_unit_vst3_node_parameter_changes
    SOURCES Vst3NodeParameterChangesTest.cpp
    PLUGINS score_plugin_vst3 score_lib_process
    LIBS sdk_common sdk_hosting)
  target_include_directories(test_unit_vst3_node_parameter_changes PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-vst3")
endif()

if(TARGET score_plugin_clap)
  # The state of a CLAP plug-in that is not installed.
  score_add_test(test_unit_clap_missing_plugin
    SOURCES ClapMissingPluginTest.cpp
    APP
    PLUGINS score_plugin_clap score_plugin_scenario score_lib_process)

  # The healing case boots the app: a legacy cache polluted with hundreds of
  # cross-instance duplicates must come out deduplicated and migrated to the
  # versioned format.
  score_add_test(test_unit_clap_scan
    SOURCES ClapScanTest.cpp
    APP
    PLUGINS score_plugin_clap)
  target_include_directories(test_unit_clap_scan PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-clap")

  # The tick -> clap_event_transport_t conversion (fixed-point song positions;
  # transport-following plug-ins froze at position 0 when this was wrong).
  score_add_test(test_unit_clap_transport
    SOURCES ClapTransportTest.cpp
    PLUGINS score_lib_process)
  target_include_directories(test_unit_clap_transport PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-clap"
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/clap/include")

  # A system-exclusive message reaches a CLAP plug-in taking the MIDI dialect
  # as one CLAP_EVENT_MIDI_SYSEX.
  score_add_test(test_unit_clap_midi_events
    SOURCES ClapMidiEventsTest.cpp
    PLUGINS score_lib_process)
  target_include_directories(test_unit_clap_midi_events PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-clap"
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/clap/include")
endif()

# Per-format plug-in path settings; VST3 must react to Vst3Paths, not VstPaths.
if(TARGET score_plugin_vst3 AND TARGET score_plugin_clap)
  score_add_test(test_unit_plugin_path_settings
    SOURCES PluginPathSettingsTest.cpp
    APP
    PLUGINS score_plugin_vst3 score_plugin_clap
    LIBS sdk_common sdk_hosting)
  target_include_directories(test_unit_plugin_path_settings PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-vst3"
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-clap")
  if(TARGET score_plugin_lv2)
    target_compile_definitions(test_unit_plugin_path_settings PRIVATE SCORE_TEST_HAS_LV2)
  endif()
endif()

# --- beat tracker DSP -------------------------------------------------------
# The ODF's fixed internal hop (independence from the host block size), onset
# timing, tempo lock, the DLL's convergence/monotonicity/continuity contract,
# the error pre-filter, hold/re-lock across silence, and tap tempo semantics.
score_add_test(test_unit_beat_tracker
  SOURCES BeatTrackerTest.cpp
  LIBS ossia)
target_include_directories(test_unit_beat_tracker SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include")
target_include_directories(test_unit_beat_tracker PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-avnd")

# Dragging a cable against the edge of the view scrolls it.
score_add_test(test_unit_cable_drag_autoscroll
  SOURCES CableDragAutoScrollTest.cpp
  APP
  PLUGINS score_lib_process)

# Multi-line "pretty" rendering of nested values (Value display process).
score_add_test(test_unit_value_pretty_print
  SOURCES ValuePrettyPrintTest.cpp
  PLUGINS score_lib_state)

# When the explorer re-explores a device's namespace (add, edit, undo of a
# removal), and which nodes survive it.
score_add_test(test_unit_device_tree_reload
  SOURCES DeviceTreeReloadTest.cpp
  APP
  PLUGINS score_plugin_deviceexplorer score_lib_device score_lib_state)

# A value reported for an address reaches the node it names, and only it
score_add_test(test_unit_explorer_value_lookup
  SOURCES ExplorerValueLookupTest.cpp
  APP
  PLUGINS score_plugin_deviceexplorer score_lib_device score_lib_state)

# Cancelling a Learn takes back what it added without taking the device down.
score_add_test(test_unit_learn_rollback
  SOURCES LearnRollbackTest.cpp
  APP
  PLUGINS score_plugin_deviceexplorer score_lib_device score_lib_state)

# A port's Learn dialog returns the address picked, the first one listed if
# none is clicked.
score_add_test(test_unit_learn_address_dialog
  SOURCES LearnAddressDialogTest.cpp
  APP
  PLUGINS score_plugin_deviceexplorer score_lib_process score_lib_device score_lib_state)

# Two processes that a user can add must not carry the same label.
score_add_test(test_unit_process_name_uniqueness
  SOURCES ProcessNameUniquenessTest.cpp
  APP
  PLUGINS score_lib_process)

# A MIDI device naming a backend this build does not have (an ALSA sequencer
# port on a machine whose libremidi was built without ALSA) must refuse to load,
# visibly, rather than assert on external state.
score_add_test(test_unit_midi_missing_api
  SOURCES MidiMissingApiTest.cpp
  APP
  PLUGINS score_plugin_protocols score_plugin_deviceexplorer score_lib_device score_lib_state)

# What the device browser lists under a MIDI protocol is of that protocol.
score_add_test(test_unit_midi_listed_devices
  SOURCES MidiListedDevicesTest.cpp
  APP
  PLUGINS score_plugin_protocols score_plugin_deviceexplorer score_lib_device score_lib_state)

# The MIDI device browser on Windows Multimedia: every port the OS lists, once,
# under the OS's name for it.
if(WIN32)
  score_add_test(test_unit_midi_winmm_enumeration
    SOURCES MidiWinmmEnumerationTest.cpp
    APP
    PLUGINS score_plugin_protocols score_plugin_deviceexplorer score_lib_device score_lib_state)
  target_link_libraries(test_unit_midi_winmm_enumeration PRIVATE winmm)
endif()

# MIDI data bytes come from the wire: notes, controllers and program numbers
# above 127, and messages shorter than their status byte implies, must be
# dropped instead of indexing the protocol's 128-element channel tables.
score_add_test(test_unit_midi_malformed_message
  SOURCES MidiMalformedMessageTest.cpp)

# System-exclusive from a MIDI input: asked of the backend, carried as every
# SysEx7 packet it is made of, kept away from ports bound to a channel.
score_add_test(test_unit_midi_sysex_input
  SOURCES MidiSysexInputTest.cpp)

# Bank select, data entry and RPN / NRPN controllers from a MIDI input: either
# forwarded as they are or combined into MIDI 2 messages, by a setting of the
# device, and in neither case able to stop what the device sends afterwards.
if(TARGET score_plugin_protocols)
  score_add_test(test_unit_midi_controller_translation
    APP
    SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/MidiControllerTranslationTest.cpp"
    PLUGINS score_plugin_protocols score_lib_device score_lib_state)
  target_include_directories(test_unit_midi_controller_translation PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-protocols")
endif()

# System-exclusive to a MIDI 1 destination: the SysEx7 packets a graph port
# carries, sent one per call, leave a MIDI device output and reach an LV2
# plug-in as one F0 ... F7 message.
score_add_test(test_unit_midi_sysex_output
  SOURCES MidiSysexOutputTest.cpp)

# The tracking protocols addon as devices: every protocol can be added to a
# document and coexists with the others (what the "Add device" dialog checks).
if(TARGET score_addon_trackingprotocols)
  score_add_test(test_tracking_devices
    SOURCES TrackingDevicesTest.cpp
    APP
    PLUGINS score_plugin_deviceexplorer score_lib_device score_lib_state)
endif()

# The audio settings' channel names: a smaller count is saved like a larger
# one, or the engine kept the channels the list no longer showed.
score_add_test(test_unit_add_remove_list
  SOURCES AddRemoveListTest.cpp
  GUI)

# The foldable section of the Multi-Window settings and the process inspectors.
score_add_test(test_unit_collapsible_section
  SOURCES CollapsibleSectionTest.cpp
  GUI)

# The JACK and PipeWire ports are named from 1, and the names saved by older
# versions are renamed when the settings load.
if(TARGET score_plugin_audio)
  score_add_test(test_unit_audio_port_names
    SOURCES AudioPortNamesTest.cpp
    APP
    PLUGINS score_plugin_audio)
endif()

# The explorer listens to exactly what it shows, across device tree swaps and
# settings edits. GUI: needs the device explorer panel and its view.
score_add_test(test_unit_device_listening
  SOURCES DeviceListeningTest.cpp
  GUI
  PLUGINS score_plugin_deviceexplorer score_lib_device score_lib_state)

# A device's value listeners are called from its threads and the audio thread
# without waiting, while the GUI connects, disconnects and destroys them.
score_add_test(test_unit_device_listener_list
  SOURCES ListenerListTest.cpp
  PLUGINS score_lib_device)

# The audio engine across documents being opened, switched and closed: it
# lives as long as a document does, whichever document closes.
if(TARGET score_plugin_audio)
  score_add_test(test_unit_audio_engine_documents
    SOURCES AudioEngineDocumentsTest.cpp
    APP
    PLUGINS score_plugin_audio score_plugin_deviceexplorer score_lib_device)

  # The tests do not lock the memory of their process, whatever the settings.
  score_add_test(test_unit_tests_memory_not_locked
    SOURCES TestsMemoryNotLockedTest.cpp
    APP
    PLUGINS score_plugin_audio)

  # SCORE_AUDIO_NO_INPUT defaults the input card to none unless one is stored.
  score_add_test(test_unit_audio_settings_no_input
    SOURCES AudioSettingsNoInputTest.cpp
    APP
    PLUGINS score_plugin_audio)
endif()

# The delayed reset after a stop acts on the interval it was armed for, not
# on whatever document is current (or closing) when its timer fires.
if(TARGET score_plugin_engine)
  score_add_test(test_unit_execution_reset_after_close
    SOURCES ExecutionResetAfterCloseTest.cpp
    APP
    PLUGINS score_plugin_engine score_plugin_scenario)

  # The callbacks queued by the audio thread for the UI thread: one that throws
  # does not take the application down, and an interval's callback survives
  # the interval's removal.
  score_add_test(test_unit_execution_edit_commands
    SOURCES ExecutionEditCommandsTest.cpp
    APP
    PLUGINS score_plugin_engine score_plugin_scenario)

  # A removed device's addresses are dropped out of the execution graph by a
  # queued command, so it runs after that device - and any other removed
  # since - may already be gone. Matching has to be pointer identity against a
  # snapshot taken while the device was alive: asking a port's stored address
  # which device it belongs to faults on exactly the stale addresses the
  # cleanup exists to drop.
  score_add_test(test_unit_device_address_cleanup
    SOURCES DeviceAddressCleanupTest.cpp
    PLUGINS score_plugin_engine)

  # A MIDI device destroyed before the execution is done with it: unregistering
  # its ports and the next tick never read it again.
  score_add_test(test_unit_execution_state_stale_midi
    SOURCES ExecutionStateStaleMidiTest.cpp
    LIBS ossia)

  # What a state pushes to an address reaches the event inlets reading it in
  # the tick the state runs, once; what reaches it from elsewhere too.
  score_add_test(test_unit_execution_state_state_tick
    SOURCES ExecutionStateStateTickTest.cpp
    LIBS ossia)

  # Messages at their dates: seeks, loops and windows (libossia's own test),
  # and what they allocate.
  score_add_test(test_unit_timed_messages
    SOURCES TimedMessagesAllocTest.cpp
            "${SCORE_ROOT_SOURCE_DIR}/3rdparty/libossia/tests/Editor/TimedMessagesTest.cpp"
    LIBS ossia)
  target_include_directories(test_unit_timed_messages PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/libossia/tests/catch")

  # A seek against playing up to there (libossia's own test).
  score_add_test(test_unit_seek
    SOURCES "${SCORE_ROOT_SOURCE_DIR}/3rdparty/libossia/tests/Editor/SeekTest.cpp"
    LIBS ossia)
  target_include_directories(test_unit_seek PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/libossia/tests/catch")

  # The base scenario is released after the audio thread's cleanup of its time
  # syncs, never concurrently with it.
  score_add_test(test_unit_base_scenario_cleanup
    SOURCES BaseScenarioCleanupTest.cpp
    GUI
    PLUGINS score_plugin_engine score_plugin_scenario score_lib_process)
endif()
# The addresses a port's combo box lists: which devices are walked (their
# declared node kinds) and which nodes qualify for each port type / direction.
score_add_test(test_unit_port_address_list
  SOURCES PortAddressListTest.cpp
  PLUGINS score_lib_process score_lib_device score_lib_state)

# What dropping device explorer nodes (a parameter, a device root) on a port
# or an address field resolves to.
score_add_test(test_unit_port_drop
  SOURCES PortDropTest.cpp
  PLUGINS score_lib_device score_lib_state)

# A device's node callbacks across disconnect / reconnect: disconnecting must
# not report the nodes as removed, reconnecting must watch the new tree.
score_add_test(test_unit_device_disconnect_callbacks
  SOURCES DeviceDisconnectCallbacksTest.cpp
  PLUGINS score_lib_device score_lib_state)

  # Where the file / folder pickers open: next to the current file, else the
# project, the library, the user's documents, the working directory.
score_add_test(test_unit_picker_start_folder
  SOURCES PickerStartFolderTest.cpp)



# The GStreamer input device's two pieces of pure logic: appsink classification
# from the pipeline string (no negotiated caps on a live source) and the audio
# ring buffer whose per-tick resize must re-point the engine's spans. Neither
# needs a GStreamer library.
if(TARGET score_plugin_gfx AND TARGET score_plugin_media)
  score_add_test(test_unit_gstreamer_pipeline_parse
    SOURCES GStreamerPipelineParseTest.cpp
    PLUGINS score_plugin_gfx score_plugin_media
    LIBS avutil)

  score_add_test(test_unit_gstreamer_audio_buffer
    SOURCES GStreamerAudioBufferTest.cpp
    PLUGINS score_plugin_gfx)
endif()

# The library credits a shader file to its own CREDIT, not to the process.
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_shader_credits
    SOURCES ShaderCreditsTest.cpp
    APP
    PLUGINS score_plugin_gfx)
endif()

# Which window or screen a capture device opens from its stored id and title.
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_window_capture_resolve
    SOURCES WindowCaptureResolveTest.cpp
    PLUGINS score_plugin_gfx)
endif()

# Which capture backend Linux tries first: X11, or the screen sharing portal.
if(TARGET score_plugin_gfx AND UNIX AND NOT APPLE)
  score_add_test(test_unit_window_capture_backend_choice
    SOURCES WindowCaptureBackendChoiceTest.cpp
    PLUGINS score_plugin_gfx)
endif()

# Where a package keeps the GStreamer it ships, and the environment that keeps
# a GStreamer installed on the computer out of it.
if(TARGET score_plugin_gfx AND NOT EMSCRIPTEN)
  score_add_test(test_unit_gstreamer_bundle
    SOURCES GStreamerBundleTest.cpp
    PLUGINS score_plugin_gfx)
endif()

# What the X11 capture backend hands out when a capture fails after a resize.
# The backend is built into the test: the plug-in does not export it.
if(TARGET score_plugin_gfx AND "window_capture_x11" IN_LIST SCORE_FEATURES_LIST)
  find_package(X11 QUIET)
  if(TARGET X11::X11)
    score_add_test(test_unit_window_capture_x11
      SOURCES
        WindowCaptureX11Test.cpp
        "${CMAKE_SOURCE_DIR}/src/plugins/score-plugin-gfx/Gfx/WindowCapture/WindowCapture_x11.cpp"
      PLUGINS score_plugin_gfx
      LIBS X11::X11)
  endif()
endif()

# Video::gstreamerToLibav(): the gst-name -> AVPixelFormat table feeding the
# GStreamer, Sh4lt and Shmdata inputs. Header-only and self-contained, so the
# test needs the plug-in only for its libav include paths and SCORE_HAS_LIBAV.
if(TARGET score_plugin_media)
  score_add_test(test_unit_gstreamer_compat
    SOURCES GStreamerCompatibilityTest.cpp
    PLUGINS score_plugin_media
    LIBS avutil)

  # LibAVDecoder::enqueue_frame(): the avcodec_send_packet /
  # avcodec_receive_frame loop behind every video decode path. Synthesizes
  # encoded streams in-process, drives the codec into the send-EAGAIN
  # backpressure state, and asserts the N-in / N-out / in-order invariant —
  # including the EOF reorder-buffer flush through the full VideoDecoder.
  score_add_test(test_unit_video_decoder
    SOURCES VideoDecoderTest.cpp
    PLUGINS score_plugin_media
    LIBS avutil avcodec avformat)

  # score::gfx::VideoFrameReader::nextFrame(): the queued frame the frame-queue
  # renderer shows at a time, the last one starting at or before it, also when
  # a rounded time base ends a frame's duration before the next frame starts.
  if(TARGET score_plugin_gfx)
    score_add_test(test_unit_video_frame_reader
      SOURCES VideoFrameReaderTest.cpp
      PLUGINS score_plugin_gfx score_plugin_media
      LIBS avutil avcodec avformat)
  endif()

  # Video::chooseDecoderThreading(): frame vs slice threads vs the codec's own
  # pool, per consumer, checked against the linked libavcodec's real decoders.
  score_add_test(test_unit_decoder_threading
    SOURCES DecoderThreadingTest.cpp
    PLUGINS score_plugin_media
    LIBS avutil avcodec)

  # Video::classifyFrameAccess(): every frame a keyframe, short GOP, long GOP,
  # from the descriptor, a complete container index or the packet probe, over
  # clips encoded in-process into mp4, mpegts, matroska and image sequences.
  score_add_test(test_unit_frame_access
    SOURCES FrameAccessTest.cpp
    PLUGINS score_plugin_media
    LIBS avutil avcodec avformat)

  # Video::initFrameFromRawData(): the plane layout every stride-less input
  # (GStreamer appsink, Sh4lt, Shmdata, Kinect2) applies to a flat pixel buffer.
  # libav is the oracle -- av_image_get_linesize for the minimum row width,
  # av_image_fill_plane_sizes to turn the strides the subject chose into the
  # bytes each plane then needs -- so nothing here re-derives a subsampling
  # factor the code under test could agree with for the same wrong reason.
  score_add_test(test_unit_video_frame_layout
    SOURCES VideoFrameLayoutTest.cpp
    PLUGINS score_plugin_media
    LIBS avutil)
endif()

# The video pixel-format vocabulary and its libav bridge. Lives with the
# vocabulary rather than with its consumers, so the PR that introduces a format
# is the one whose CI proves it is described and sized correctly.
score_add_test(test_unit_video_pixel_format
  SOURCES VideoPixelFormatTest.cpp
  PLUGINS score_plugin_gfx score_plugin_media
  LIBS avutil)

# The YCbCr->RGB matrices and the bit-depth normalisation constants in
# ColorSpace.hpp. Half of it derives every coefficient from Kr/Kb and needs
# nothing; the other half generates clips with ffmpeg and replays the shader
# arithmetic on them, and skips when ffmpeg is not on PATH.
if(TARGET score_plugin_media)
  score_add_test(test_unit_video_colorspace
    SOURCES VideoColorSpaceTest.cpp
    PLUGINS score_plugin_gfx score_plugin_media
    LIBS avutil)
endif()

# The DirectShow enumeration decision -- subtype -> fourcc -> layout -> codec.
# Deliberately NOT WIN32-guarded: the whole point of DirectShowSubtype.hpp is
# that the decision is checkable on hosts where CameraDevice.win32.cpp cannot
# be compiled at all.
# avformat: the compressed half of the decision comes from FFmpeg's RIFF
# video-tag table (avformat_get_riff_video_tags).
score_add_test(test_unit_dshow_subtype
  SOURCES DirectShowSubtypeResolveTest.cpp
  PLUGINS score_plugin_gfx score_plugin_media
  LIBS avutil avcodec avformat)

# The framerate reduction applied to every camera enumeration. The env-var
# escape hatch is read once per process, so the bypass gets its own executable
# rather than depending on the order Catch2 happens to run the cases in.
score_add_test(test_unit_camera_framerates
  SOURCES CameraFrameratesTest.cpp
  PLUGINS score_plugin_gfx
  LIBS avutil avcodec)

score_add_test(test_unit_camera_framerates_all
  SOURCES CameraFrameratesTest.cpp
  PLUGINS score_plugin_gfx
  LIBS avutil avcodec)
target_compile_definitions(test_unit_camera_framerates_all
  PRIVATE SCORE_TEST_CAMERA_ALL_FRAMERATES=1)

# --- avendish dynamic ports --------------------------------------------------
# A controller control resizes the ports of its process from inside its own
# setValue(). Model side: port lists, save / load, SetControllerControlValue
# (cables and values on undo), the controller widgets' deferred submit.
if(TARGET score_plugin_avnd)
  score_add_test(test_unit_avnd_dynamic_ports
    SOURCES AvndDynamicPortsTest.cpp
      "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-avnd/Tests/Switch_UI_Test.cpp"
      "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-avnd/Tests/Regex_UI_Test.cpp"
      "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-avnd/Tests/ValueSerialization_UI_Test.cpp"
    APP
    PLUGINS score_plugin_avnd score_plugin_scenario score_lib_process)
  target_include_directories(test_unit_avnd_dynamic_ports PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")
endif()

# The order a folder's files are indexed in, shared by the sound sets and the
# folder comboboxes, and the index a number sent to such a combobox picks
score_add_test(test_unit_folder_files
  SOURCES FolderFilesTest.cpp)
target_include_directories(test_unit_folder_files SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include")

# ossia's and halp's NaN and infinity tests, in a file built with -ffast-math
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
  score_add_test(test_unit_safe_math
    SOURCES SafeMathTest.cpp)
  target_compile_options(test_unit_safe_math PRIVATE -ffast-math)
  target_include_directories(test_unit_safe_math SYSTEM PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include")
endif()

# A custom ui's edits through set: one undo step per gesture, none from a
# reaction to a change
if(TARGET score_plugin_avnd)
  score_add_test(test_unit_avnd_ui_edits
    SOURCES AvndUiEditsTest.cpp
    APP
    PLUGINS score_plugin_avnd score_plugin_scenario score_lib_process)
  target_link_libraries(test_unit_avnd_ui_edits PRIVATE ${QT_PREFIX}::GuiPrivate)
endif()

# The wheel over the inspector's fields scrolls it: they take the wheel only
# once they have the focus. Real wheel events, through the platform.
score_add_test(test_unit_wheel_needs_focus
  SOURCES WheelNeedsFocusTest.cpp
  GUI)
target_link_libraries(test_unit_wheel_needs_focus PRIVATE ${QT_PREFIX}::GuiPrivate)

# Execution side: the exec node is rebuilt in place, the setup context maps
# every model port to its exec port, cables are re-made, and values set on
# ports that appeared reach the object. Pulls in the avendish binding headers
# and two example objects.
if(TARGET score_plugin_avnd AND TARGET score_plugin_engine)
  score_add_test(test_unit_avnd_dynamic_ports_exec
    SOURCES AvndDynamicPortsExecTest.cpp
    APP
    PLUGINS score_plugin_avnd score_plugin_dataflow score_plugin_engine score_plugin_scenario score_lib_process)
  target_include_directories(test_unit_avnd_dynamic_ports_exec PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish")

  # A process muted on its own: an undoable, saved edit that reaches the
  # running process, and that muting / unmuting its containers keeps.
  score_add_test(test_unit_process_mute
    SOURCES ProcessMuteTest.cpp
    APP
    PLUGINS score_plugin_automation score_plugin_engine score_plugin_scenario score_lib_process)

  # A modulation source cabled into a control whose range is much wider than
  # its own: the value has to reach the control rescaled.
  if(TARGET score_plugin_fx AND TARGET score_plugin_threedim)
    score_add_test(test_unit_lfo_into_rotation
      SOURCES LfoIntoRotationTest.cpp
      APP
      PLUGINS score_plugin_avnd score_plugin_dataflow score_plugin_engine
              score_plugin_scenario score_lib_process score_plugin_fx
              score_plugin_threedim score_plugin_gfx)
    target_include_directories(test_unit_lfo_into_rotation PRIVATE
      "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish")
  endif()

  # The UI path of a control: the inspector widgets act on the model inlet,
  # never on the execution port. ao::ADSR is the case where that matters.
  score_add_test(test_unit_avnd_adsr_exec
    SOURCES AvndAdsrExecTest.cpp
    APP
    PLUGINS score_plugin_avnd score_plugin_dataflow score_plugin_engine score_plugin_scenario score_lib_process)
  target_include_directories(test_unit_avnd_adsr_exec PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish")
  # Processor to UI: the edition queue, the message ring and the control
  # mailbox, then Chord learning and Midi life through the binding.
  if(TARGET score_plugin_fx)
    score_add_test(test_unit_avnd_processor_to_ui
      SOURCES AvndProcessorToUiTest.cpp
      APP
      PLUGINS score_plugin_avnd score_plugin_dataflow score_plugin_engine
              score_plugin_scenario score_lib_process score_plugin_fx)
    target_include_directories(test_unit_avnd_processor_to_ui PRIVATE
      "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish"
      "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")
  endif()
  if(TARGET score_plugin_fx)
    # A process stopped inside a buffer: notes started in its last tick end in
    # the extra tick.
    score_add_test(test_unit_avnd_stop_tick_exec
      SOURCES AvndStopTickExecTest.cpp
      APP
      PLUGINS score_plugin_avnd score_plugin_fx score_plugin_dataflow score_plugin_engine score_plugin_scenario score_lib_process)
    target_include_directories(test_unit_avnd_stop_tick_exec PRIVATE
      "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish"
      "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")

    # A MIDI process deleted, unplugged, stopped, moved, muted or paused while
    # it holds a note: nothing is left sounding after it or on its device.
    score_add_test(test_unit_midi_note_release_exec
      SOURCES MidiNoteReleaseExecTest.cpp
      APP
      PLUGINS score_plugin_avnd score_plugin_fx score_plugin_dataflow score_plugin_engine score_plugin_scenario score_lib_process score_plugin_nodal score_plugin_js)
    target_include_directories(test_unit_midi_note_release_exec PRIVATE
      "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish"
      "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")

    # What leaves nested intervals, and the ports of Nodal processes.
    score_add_test(test_unit_forwarding_exec
      SOURCES ForwardingExecTest.cpp
      APP
      PLUGINS score_plugin_nodal score_plugin_midi score_plugin_avnd score_plugin_fx score_plugin_dataflow score_plugin_engine score_plugin_scenario score_lib_process)
    if(TARGET score_plugin_js)
      target_link_libraries(test_unit_forwarding_exec PRIVATE score_plugin_js)
      target_compile_definitions(test_unit_forwarding_exec PRIVATE SCORE_TEST_HAS_JS)
    endif()

    # A document closed while it plays: its processes' MIDI inlets are
    # unregistered before the device explorer destroys the MIDI device.
    score_add_test(test_unit_execution_close_while_playing
      SOURCES ExecutionCloseWhilePlayingTest.cpp
      APP
      PLUGINS score_plugin_avnd score_plugin_fx score_plugin_audio score_plugin_deviceexplorer
              score_plugin_engine score_plugin_scenario score_lib_process score_lib_device)

    # A looper's take sent to the timeline: a box of the looper's scenario at
    # the take's date, a looping sound, a MIDI clip or automations of the take's
    # length, one undoable command.
    if(TARGET score_plugin_media AND TARGET score_plugin_midi)
      score_add_test(test_unit_looper_timeline
        SOURCES LooperTimelineTest.cpp
        APP
        PLUGINS score_plugin_avnd score_plugin_fx score_plugin_media score_plugin_midi score_plugin_automation score_plugin_curve score_plugin_engine score_plugin_scenario score_lib_process)
      target_include_directories(test_unit_looper_timeline PRIVATE
        "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish"
        "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")

      # A state on a bar line asking a bar-synced looper to record starts the
      # recording on that bar line, not on the next one.
      score_add_test(test_unit_looper_state_sync
        SOURCES LooperStateSyncTest.cpp
        APP
        PLUGINS score_plugin_avnd score_plugin_fx score_plugin_engine score_plugin_scenario score_lib_process score_lib_localtree)
      target_include_directories(test_unit_looper_state_sync PRIVATE
        "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish"
        "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")
    endif()
  endif()

  # Why /dev/input and /dev/hidraw nodes cannot be opened, in words.
  if(TARGET score_plugin_protocols AND UNIX AND NOT APPLE)
    score_add_test(test_unit_device_node_access
      SOURCES DeviceNodeAccessTest.cpp
      PLUGINS score_plugin_protocols)
  endif()

  # Control to CV and CV to control through the binding: timestamps, channel
  # counts, smoothing, measures and intervals.
  score_add_test(test_unit_avnd_cv_control
    SOURCES AvndCvControlTest.cpp
    APP
    PLUGINS score_plugin_avnd score_plugin_dataflow score_plugin_engine score_plugin_scenario score_lib_process)
  target_include_directories(test_unit_avnd_cv_control PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish"
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/Gamma")

  # The ports a processor says go through when it is bypassed.
  score_add_test(test_unit_avnd_bypass
    SOURCES AvndBypassTest.cpp
    APP
    PLUGINS score_plugin_avnd score_plugin_dataflow score_plugin_engine score_plugin_scenario score_lib_process)
  target_include_directories(test_unit_avnd_bypass PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish"
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/Gamma")

  # Enumerator, Counter, Value Delay through the binding: port and inspector.
  score_add_test(test_unit_avnd_utilities_exec
    SOURCES AvndUtilitiesExecTest.cpp
    APP
    PLUGINS score_plugin_avnd score_plugin_dataflow score_plugin_engine score_plugin_scenario score_lib_process)
  target_include_directories(test_unit_avnd_utilities_exec PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish"
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/Gamma")
  target_compile_definitions(test_unit_avnd_utilities_exec PRIVATE
    SCORE_TEST_DATA_DIR="${SCORE_ROOT_SOURCE_DIR}/tests/testdata")
endif()
# AssetTable is pure CPU logic; TextureLoader upload paths run on QRhi's Null
# backend (score_plugin_gfx links Qt::GuiPrivate PUBLIC, providing qrhi_p.h).
score_add_test(test_unit_gfx_assettable
  SOURCES AssetTableTest.cpp
  PLUGINS score_plugin_gfx
  LIBS ${QT_PREFIX}::Gui)
# libisf importer branches (shadertoy / shadertoy-json / glsl-sandbox /
# write_isf / float-input min-max inference). isf::parser is exported from
# score_plugin_gfx, whose PUBLIC include dirs provide <isf.hpp>.
score_add_test(test_unit_isf_importers
  SOURCES IsfImportersTest.cpp
  PLUGINS score_plugin_gfx)


# --- CPU scene flattener + camera math (score-plugin-gfx, pland/scene) ------
# flattenScene / packMaterial / primitiveToGeometry / packCameraUBO are not
# exported from the dynamic score_plugin_gfx (hidden visibility), so the two
# translation units are compiled straight into the tests -- the same workaround
# tests/gfx/CMakeLists.txt applies to ISFNode.cpp et al. Pure CPU: no QRhi, no
# display, no document.
if(TARGET score_plugin_gfx)
  set(_gfx_scene_src "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-gfx/Gfx/Graph")

score_add_test(test_unit_isf_event_impulse
    SOURCES IsfEventImpulseTest.cpp
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui)

score_add_test(test_unit_csf_storage_size_port
    SOURCES CsfStorageSizePortTest.cpp
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui)

score_add_test(test_unit_scene_flatten
    SOURCES
      SceneFlattenTest.cpp
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui)

score_add_test(test_unit_camera_math
    SOURCES
      CameraMathTest.cpp
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui)

  # ISOLATED, EXPECTED-RED (#163): the Camera auxiliary declares one 240-byte
  # entry however many cameras the flattener packed into the buffer. Its own
  # target, like test_gfx_isf_findings, so the attributable failure cannot take
  # down the flattener suite.
score_add_test(test_unit_scene_camera_aux
    SOURCES
      SceneCameraAuxTest.cpp
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui)

  # ISOLATED, EXPECTED-RED (#172). PipelineStateHelpers is
  # exported, so only the test TU is built here; it needs qrhi_p.h, which
  # score_plugin_gfx provides through its PUBLIC Qt::GuiPrivate link.
  score_add_test(test_unit_depth_clear_compare
    SOURCES DepthClearCompareTest.cpp
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui)

  # bindUpstreamBuffers' uniform_input usage check. bindUpstreamBuffers and
  # RenderList are exported, so only the test TU is built; the QRhi it needs
  # comes from score_plugin_gfx's PUBLIC Qt::GuiPrivate link. Runs on the Null
  # backend on purpose -- the assertion is a CPU binding decision.
  score_add_test(test_unit_isf_uniform_input_usage
    SOURCES IsfUniformInputUsageTest.cpp
    PLUGINS score_plugin_gfx score_lib_process
    LIBS ${QT_PREFIX}::Gui)

  # bindableRange / blockRefusal: the range a borrowed buffer is bound with and
  # whether it backs a block (U42). Null QRhi backend, like the test above.
  score_add_test(test_unit_gfx_buffer_range
    SOURCES GfxBufferRangeTest.cpp
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui)

  # RhiClearBuffer's batch path holds a bounded zero block.
  score_add_test(test_unit_rhi_clear_buffer
    SOURCES RhiClearBufferTest.cpp
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui)

  # The draw-count clamp as a unit: one run per frame, consistent bindings.
  score_add_test(test_unit_indirect_count_clamp
    SOURCES IndirectCountClampTest.cpp
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui)

  # AUXILIARY blocks must be generated from the shader's declared kind, not the
  # producer's buffer type. Pure CPU: the libisf parser and its GLSL emission,
  # no QRhi.
  score_add_test(test_unit_isf_auxiliary_block_kind
    SOURCES IsfAuxiliaryBlockKindTest.cpp
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui)

  score_add_test(test_unit_glsl_parser_malformed
    SOURCES GlslParserMalformedTest.cpp
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui)

  # The output renderers' null-pipeline guard. Do not compile
  # InvertYRenderer.cpp in: it is exported, and a second copy is an ODR
  # violation. ISOLATED: the defect aborts the process rather than failing an
  # assertion, which would take any co-located test case down with it.
  score_add_test(test_unit_output_null_pipeline
    SOURCES
      OutputNullPipelineTest.cpp
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui)
endif()

# The DRM fourcc <-> AVPixelFormat bridge layered on the vocabulary
# (Gfx/Graph/interop/DrmFourcc.hpp), which is a different header from the
# DrmPixelFormat.hpp that VideoPixelFormatTest sweeps.
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_drm_fourcc
    SOURCES DrmFourccTest.cpp
    PLUGINS score_plugin_gfx score_plugin_media
    LIBS avutil)

  # The capture-side mirror of the WireEncoderFactory sweep in
  # tests/integration/EncoderMatrixTest.cpp. Constructs decoders only: no QRhi.
  score_add_test(test_unit_wire_decoder_factory
    SOURCES WireDecoderFactoryTest.cpp
    PLUGINS score_plugin_gfx score_plugin_media
    LIBS ${QT_PREFIX}::Gui)

  # PipeWire's own format table, and the SPA half of DrmFourcc.hpp, which only
  # compiles where the SPA headers are.
  if(TARGET pipewire::pipewire)
    score_add_test(test_unit_pipewire_formats
      SOURCES PipewireFormatsTest.cpp
      PLUGINS score_plugin_gfx score_plugin_media
      LIBS avutil ${QT_PREFIX}::Gui)
    get_target_property(_pw_fmt_includes pipewire::pipewire INTERFACE_INCLUDE_DIRECTORIES)
    if(_pw_fmt_includes)
      target_include_directories(test_unit_pipewire_formats SYSTEM PRIVATE ${_pw_fmt_includes})
    endif()

    # The process-wide libremidi pipewire connection is shared by the gfx
    # output producer, the gfx input consumer, the audio engine and the MIDI
    # backends. Reconnecting it destroys the pw_core / pw_thread_loop every
    # other holder's pw_stream was built on. Drives a private daemon.
    score_add_test(test_unit_pipewire_shared_context
      SOURCES PipewireSharedContextTest.cpp
      PLUGINS score_plugin_gfx
      LIBS ${QT_PREFIX}::Gui)
    get_target_property(_pw_ctx_includes pipewire::pipewire INTERFACE_INCLUDE_DIRECTORIES)
    if(_pw_ctx_includes)
      target_include_directories(test_unit_pipewire_shared_context SYSTEM PRIVATE ${_pw_ctx_includes})
    endif()
  endif()
endif()

# --- image loaders (gfx TextureLoader decode + threedim LDR ImageLoader /
# ArrayToTexture) ----------------------------------------------------------
# All entry points are either SCORE_PLUGIN_GFX_EXPORTed (decodeImageFrom*)
# or header-inline (Threedim::ImageLoader::ins::image_t::process,
# ArrayToTexture::recreate), so no plugin .cpp needs to be recompiled here.
if(TARGET score_plugin_threedim)
  score_add_test(test_unit_image_loader
    SOURCES ImageLoaderTest.cpp
    PLUGINS score_plugin_threedim score_plugin_gfx score_plugin_avnd
    LIBS ${QT_PREFIX}::Gui)
endif()

# --- RDMA playout probe (score-plugin-gfx) ----------------------------------
# The gate that decides whether a GPU-direct output rung may engage. The vendor
# DMA calls are injected, so the whole decision table -- including the peer that
# returns a constant while every return code says success -- runs with no card
# and no CUDA driver.
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_rdma_playout_probe
    SOURCES RdmaPlayoutProbeTest.cpp
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui)
endif()
# --- threedim asset loaders ------------------------------------------------
# Dynamic plugins hide the loader entry points, so those builds compile the
# loader layer into the tests. Static plugins already contain the same objects;
# recompiling them would duplicate ufbx and the loader symbols at link time.
if(TARGET score_plugin_threedim)
  set(_threedim_src "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-threedim/Threedim")
  set(_threedim_test_libs fastgltf spz)
  get_target_property(_threedim_plugin_type score_plugin_threedim TYPE)

  if(NOT _threedim_plugin_type STREQUAL "STATIC_LIBRARY")
    # C sources go in a separate static lib: mixing C into the test target
    # breaks the score_lib_pch REUSE_FROM (PCH is C++-only).
    add_library(test_unit_threedim_3rdparty STATIC
      "${SCORE_ROOT_SOURCE_DIR}/3rdparty/miniply/miniply.cpp"
      "${SCORE_ROOT_SOURCE_DIR}/3rdparty/mikktspace/mikktspace.c"
      "${SCORE_ROOT_SOURCE_DIR}/3rdparty/ufbx/ufbx.c")
    target_include_directories(test_unit_threedim_3rdparty SYSTEM PUBLIC
      "${SCORE_ROOT_SOURCE_DIR}/3rdparty/miniply"
      "${SCORE_ROOT_SOURCE_DIR}/3rdparty/mikktspace"
      "${SCORE_ROOT_SOURCE_DIR}/3rdparty/ufbx")
    set_target_properties(test_unit_threedim_3rdparty
      PROPERTIES FOLDER "Tests" POSITION_INDEPENDENT_CODE ON)
    list(PREPEND _threedim_test_libs test_unit_threedim_3rdparty)

    score_plugin_hidden_sources(_threedim_hidden
        "${_threedim_src}/AssetLoader.cpp"
        "${_threedim_src}/GltfParser.cpp" "${_threedim_src}/MorphTargets.cpp"
        "${_threedim_src}/FbxParser.cpp"
        "${_threedim_src}/TinyObj.cpp"
        "${_threedim_src}/Ply.cpp"
        "${_threedim_src}/VcgImporters.cpp"
        "${_threedim_src}/SceneFromMeshes.cpp"
        "${_threedim_src}/PrimitiveCloud/PlyParser.cpp"
        "${_threedim_src}/PrimitiveCloud/SplatBinary.cpp"
        "${_threedim_src}/PrimitiveCloud/SpzCodec.cpp"
        "${_threedim_src}/PrimitiveCloud/SceneFromCloud.cpp"
        "${_threedim_src}/PrimitiveCloud/FormatOverride.cpp")
  endif()
score_add_test(test_unit_threedim_loaders
    SOURCES
      ThreedimLoaderTest.cpp
      ${_threedim_hidden}
    PLUGINS score_plugin_threedim score_plugin_gfx score_plugin_avnd
    LIBS ${_threedim_test_libs} "${QT_PREFIX}::Gui")
  target_include_directories(test_unit_threedim_loaders SYSTEM PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/vcglib"
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/eigen")

  # The AssetLoader failure contract (empty / missing / corrupt /
  # unknown-extension / truncated files publish nullptr + dirty 0, a failed
  # REPLACEMENT load keeps the previous scene), plus "a failed asset load is
  # diagnosable" -- the dispatch warns by name; see
  # tests/integration/AvndFilePortDiagnostic.cpp for the missing-file half,
  # which the node itself cannot observe.
  # Same engine sources / libs as test_unit_threedim_loaders above.
  score_add_test(test_unit_threedim_asset_loader_failure
    SOURCES
      AssetLoaderFailure.cpp
      ${_threedim_hidden}
    PLUGINS score_plugin_threedim score_plugin_gfx score_plugin_avnd
    LIBS ${_threedim_test_libs} "${QT_PREFIX}::Gui")
  target_include_directories(test_unit_threedim_asset_loader_failure SYSTEM PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/vcglib"
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/eigen")

  # First glTF/GLB coverage at any level. Khronos Box.glb /
  # BoxVertexColors.glb closed forms (SKIP with the fetch command when the
  # fetched assets are absent), synthesized minimal GLB truncation matrix
  # (ForkProbe), and a synthesized .gltf + external .bin relative-resolution
  # case. Same wiring as the loaders target above.
  score_add_test(test_unit_threedim_gltf_loader
    SOURCES
      GltfLoaderTest.cpp
      ${_threedim_hidden}
    PLUGINS score_plugin_threedim score_plugin_gfx score_plugin_avnd
    LIBS ${_threedim_test_libs} "${QT_PREFIX}::Gui")
  target_include_directories(test_unit_threedim_gltf_loader SYSTEM PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/vcglib"
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/eigen")

  # glTF Live Link: wire protocol, streamed-transform overrides and their seq
  # ordering, and a .glb sent over loopback TCP coming out parsed. Same wiring
  # as the loaders target above, plus the node and its server.
  score_plugin_hidden_sources(_livelink_hidden
      "${_threedim_src}/GltfLiveLink.cpp"
      "${_threedim_src}/LiveLink/Server.cpp"
      "${_threedim_src}/LiveLink/NativeScene.cpp")
  score_add_test(test_unit_threedim_gltf_live_link
    SOURCES
      GltfLiveLinkTest.cpp
      ${_threedim_hidden}
      ${_livelink_hidden}
    PLUGINS score_plugin_threedim score_plugin_gfx score_plugin_avnd
    LIBS ${_threedim_test_libs} "${QT_PREFIX}::Gui")
  target_include_directories(test_unit_threedim_gltf_live_link SYSTEM PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/vcglib"
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/eigen")

  # The ufbx FBX path yields position / normal / UV streams with the
  # expected counts, plus a fork-isolated truncation matrix. Same wiring as
  # the loaders target above.
  score_add_test(test_unit_threedim_fbx_loader
    SOURCES
      FbxLoaderTest.cpp
      ${_threedim_hidden}
    PLUGINS score_plugin_threedim score_plugin_gfx score_plugin_avnd
    LIBS ${_threedim_test_libs} "${QT_PREFIX}::Gui")
  target_include_directories(test_unit_threedim_fbx_loader SYSTEM PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/vcglib"
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/eigen")
endif()

# PrimitiveCloud parsers (PLY / .splat / .spz + scene helpers). The parser
# entry points are not exported from the dynamic score_plugin_threedim
# (hidden visibility), so compile the parser translation units directly
# into the test.
set(_pc_dir "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-threedim/Threedim/PrimitiveCloud")
score_add_test(test_unit_primitivecloud
  SOURCES
    PrimitiveCloudTest.cpp
    "${_pc_dir}/PlyParser.cpp"
    "${_pc_dir}/SplatBinary.cpp"
    "${_pc_dir}/SpzCodec.cpp"
    "${_pc_dir}/SceneFromCloud.cpp"
    "${_pc_dir}/FormatOverride.cpp"
    "${3RDPARTY_FOLDER}/miniply/miniply.cpp"
  LIBS spz)
target_include_directories(test_unit_primitivecloud SYSTEM PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-threedim"
  "${3RDPARTY_FOLDER}/miniply")

# --- multi-window output mapping serialization (score-plugin-gfx) -----------
# JSON/DataStream of Gfx::OutputMapping. The specializations live in
# OutputMapping.cpp and are not exported from the dynamic score_plugin_gfx
# (hidden visibility), so the translation unit is compiled straight into the
# test -- the same workaround tests/gfx/CMakeLists.txt applies to ISFNode.cpp.
# It drags in QGraphicsView, hence the Widgets link; no widget is instantiated.
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_output_mapping_serialization
    SOURCES
      OutputMappingSerializationTest.cpp
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui ${QT_PREFIX}::Widgets)
endif()

# --- shared-memory device settings serialization (score-plugin-gfx) ---------
# Gfx::SharedInputSettings / Gfx::SharedOutputSettings are the device-specific
# settings of Spout, Syphon, Sh4lt, Shmdata and Pipewire in and out: ten
# protocols, one pair of JSON parsers. Both are exported from the plugin, so
# nothing has to be recompiled into the test.
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_gfx_shared_settings
    SOURCES
      GfxSharedSettingsSerializationTest.cpp
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui ${QT_PREFIX}::Widgets)
endif()

# --- video colour-space / tone-mapping GLSL generation (score-plugin-gfx) ---
# ColorSpace.hpp and Tonemap.hpp are header-only families of pure functions of a
# Video::ImageFormat, so the whole H.273 decision tree is checkable with no GPU,
# no decoder and no video file. Its consumers (the decoders/*.hpp samplers) are
# GPU-bound; the decision itself is not.
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_colorspace_shader
    SOURCES ColorSpaceShaderTest.cpp
    PLUGINS score_plugin_gfx score_plugin_media
    LIBS avutil avcodec ${QT_PREFIX}::Gui)
endif()

# --- Libav audio sample-format encoders (score-plugin-gfx) ------------------
# Gfx/Libav/AudioFrameEncoder.hpp is the conversion between the engine's planar
# float buffers and the sample layout the opened AVCodecContext wants. It is
# pure arithmetic over an AVFrame whose buffers came from av_frame_get_buffer,
# so interleave order, plane routing (including the extended_data branch past
# AV_NUM_DATA_POINTERS), the writable() length clamp and the quantiser endpoints
# are all checkable with no codec, no muxer and no device.
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_audio_frame_encoder
    SOURCES AudioFrameEncoderTest.cpp
    PLUGINS score_plugin_gfx score_plugin_media
    LIBS avutil ${QT_PREFIX}::Gui)
endif()

# --- GPU interop capability ladder (score-plugin-gfx) -----------------------
# The rung-selection predicates every vendor video strategy consults. The probe
# needs a driver; the decisions taken on its result are constexpr predicates
# over a plain struct and are checkable anywhere. Exported from the plugin, so
# nothing has to be recompiled into the test.
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_gpu_capabilities
    SOURCES GpuCapabilitiesTest.cpp
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui)
endif()

# --- GPU video decoder selection matrix (score-plugin-gfx) ------------------
# createGPUVideoDecoder() takes only a Video::ImageFormat, so the whole
# pixel-format -> decoder-class switch (and the parameterisation of the two
# generic Packed/Planar decoders) is checkable with no QRhi and no frame. Only
# init() needs a render list, and the L3 GPU suites cover that end.
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_video_decoder_factory
    SOURCES VideoDecoderFactoryTest.cpp
    PLUGINS score_plugin_gfx score_plugin_media
    LIBS avutil avcodec avformat ${QT_PREFIX}::Gui)
endif()

# --- hardware-decoding vocabulary + the CPU-rescale gate (score-plugin-media)
# Video/GpuFormats.hpp is pure functions of an AVPixelFormat / AVCodecID. The
# sweep that matters crosses it with score::gfx::createGPUVideoDecoder(): the
# two tables independently decide "no rescale needed" and "here is your GPU
# decoder", and a format only one of them knows renders nothing.
if(TARGET score_plugin_gfx AND TARGET score_plugin_media)
  score_add_test(test_unit_gpu_formats
    SOURCES GpuFormatsTest.cpp
    PLUGINS score_plugin_gfx score_plugin_media
    LIBS avutil avcodec ${QT_PREFIX}::Gui)
endif()

# --- the decoder <-> renderer frame queue (score-plugin-media) --------------
# Video::FrameQueue is the ownership boundary between the decode thread and the
# render thread: a pool, a "latest frame wins" dequeue, and a discard marker
# published on seek. All of it is pure CPU over AVFrame pointers.
if(TARGET score_plugin_media)
  score_add_test(test_unit_video_frame_queue
    SOURCES VideoFrameQueueTest.cpp
    PLUGINS score_plugin_media
    LIBS avutil avcodec)
endif()

# The first-run "download the user library?" question. It is a modal
# QDialog::exec() posted by a 1s timer, so a headless process that pumps events
# gets it and never comes back. Registered without SCORE_SANITIZE_SKIP_CHECKS
# on purpose: the dialog must stay shut without that variable.
if(TARGET score_plugin_packagemanager AND TARGET score_plugin_library)
  score_add_test(test_unit_packagemanager_firstrun
    SOURCES PackageManagerFirstRunTest.cpp
    APP
    PLUGINS score_plugin_packagemanager score_plugin_library)
  target_include_directories(test_unit_packagemanager_firstrun PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-packagemanager"
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-library")
endif()

# The start screen's default library notice and its online examples page, with
# the package manager's handling of the default library in the package list.
if(TARGET score_plugin_packagemanager AND TARGET score_plugin_library)
  score_add_test(test_unit_startscreen_library
    SOURCES StartScreenLibraryTest.cpp
    APP
    PLUGINS score_plugin_packagemanager score_plugin_library)
  target_include_directories(test_unit_startscreen_library PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/app"
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-packagemanager"
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-library")

  # The packages downloaded, with their notification
  score_add_test(test_unit_package_downloads
    SOURCES PackageDownloadsTest.cpp
    APP
    PLUGINS score_plugin_packagemanager score_plugin_library)
  target_include_directories(test_unit_package_downloads PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-packagemanager"
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-library")
endif()

# Video::Rescale on its own: the swscale fallback taken by every format without
# a GPU decoder. Its source geometry comes from two places that can disagree --
# the stream metadata handed to open() and the AVFrame handed to rescale() --
# and believing the wrong one reads past the source planes. Needs no media: the
# source frames are buffers the test owns.
if(TARGET score_plugin_media)
  score_add_test(test_unit_video_rescale
    SOURCES VideoRescaleTest.cpp
    PLUGINS score_plugin_media
    LIBS avutil swscale)
endif()

# --- libav demux / decode / rescale, against real files ---------------------
# Video::VideoDecoder + Video::Rescale + Video::VideoThumbnailer end-to-end. The
# clips come from tests/hardware/with-virtual-media.sh, so the ctest entry is
# registered there (score_add_media_test) rather than here: run without the
# provisioning wrapper the harness has no media at all.
if(TARGET score_plugin_media)
  score_add_test(test_unit_libav_decode
    SOURCES LibavDecodeTest.cpp
    PLUGINS score_plugin_media
    LIBS avutil avcodec avformat swscale ${QT_PREFIX}::Gui
    NO_CTEST)
endif()

# --- container x codec matrix, asserted 1:1 against known pixels -------------
# Registered in tests/hardware (score_add_media_test MATRIX): the runner builds
# one master clip of solid colour blocks, derives its ground-truth rgb24 dump
# FROM that clip, and encodes the same master into every container/codec pair
# the host's ffmpeg can produce. The harness compares decoded pixels against
# those bytes, so no return code and no "something was rendered" heuristic is
# involved.
if(TARGET score_plugin_media)
  score_add_test(test_unit_video_codec_matrix
    SOURCES VideoCodecMatrixTest.cpp
    PLUGINS score_plugin_media
    LIBS avutil avcodec avformat swscale ${QT_PREFIX}::Gui
    NO_CTEST)
endif()

# --- streaming protocols and device lifecycle (score-plugin-media) ----------
# Video::LibavStreamInput against real network peers -- UDP/MPEG-TS, RTP+SDP,
# SRT, RIST, RTMP and HLS-over-HTTP -- serving the same known-pixel master the
# codec matrix uses, so the assertion is the picture off the wire and not "a
# frame arrived". The harness spawns and KILLS the peers itself, which is what
# lets it stage a mid-stream drop, a reconnect and a destroy-while-blocked.
# Every lifecycle case runs under a hard deadline (score_test/StreamServer.hpp):
# a hang fails the case instead of wedging the run until ctest's TIMEOUT.
# Registered in tests/hardware (score_add_media_test MATRIX) for the fixtures.
if(TARGET score_plugin_media)
  score_add_test(test_unit_streaming_protocol
    SOURCES StreamingProtocolTest.cpp
    PLUGINS score_plugin_media
    LIBS avutil avcodec avformat swscale ${QT_PREFIX}::Gui ${QT_PREFIX}::Network
    NO_CTEST)
endif()

# The audio protocol's parameters point into the driver's buffers: shrinking
# the tree or stopping the protocol must leave none of those spans behind.
score_add_test(test_unit_audio_protocol_tree
  SOURCES AudioProtocolTreeTest.cpp)

# set_tick(): the previous tick never runs once it returned.
score_add_test(test_unit_audio_tick_handshake
  SOURCES AudioTickHandshakeTest.cpp)

# What plays and what the audio thread runs agree, across engine restarts,
# document switches and closes.
if(TARGET score_plugin_engine AND TARGET score_plugin_audio)
  score_add_test(test_unit_execution_audio_engine
    SOURCES ExecutionAudioEngineTest.cpp
    APP
    PLUGINS score_plugin_audio score_plugin_deviceexplorer score_plugin_engine
            score_plugin_scenario score_lib_process score_lib_device)
endif()

# The SDL engine across restarts (SDL's dummy / disk drivers: runs headless).
if(TARGET ossia::sdl2)
  score_add_test(test_unit_sdl_engine
    SOURCES SDLEngineTest.cpp
    LIBS ossia::sdl2)
endif()

# The start script of the AppImage, with a small program in the place of score.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  add_library(score_test_apprun_tls_library MODULE apprun/tls_library.c)
  add_executable(score_test_apprun_probe apprun/probe.c)
  target_link_libraries(score_test_apprun_probe PRIVATE ${CMAKE_DL_LIBS})
  set_target_properties(score_test_apprun_tls_library score_test_apprun_probe
    PROPERTIES FOLDER "Tests" SCORE_CUSTOM_PCH 1 UNITY_BUILD OFF)

  score_add_test(test_unit_apprun
    SOURCES StartScriptTest.cpp)
  add_dependencies(test_unit_apprun
    score_test_apprun_tls_library score_test_apprun_probe)
  target_compile_definitions(test_unit_apprun PRIVATE
    SCORE_APPRUN_SCRIPT="${SCORE_ROOT_SOURCE_DIR}/cmake/Deployment/Linux/AppImage/AppRun"
    SCORE_APPRUN_PROBE="$<TARGET_FILE:score_test_apprun_probe>"
    SCORE_APPRUN_TLS_LIBRARY="$<TARGET_FILE:score_test_apprun_tls_library>")
endif()

# The miniaudio engine on ALSA, through ALSA's own plug-ins: headless.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  score_add_test(test_unit_miniaudio_alsa
    SOURCES MiniAudioALSATest.cpp)
  # As score-plugin-audio: the declarations only, the implementation is in ossia
  target_include_directories(test_unit_miniaudio_alsa SYSTEM PRIVATE
    "${OSSIA_3RDPARTY_FOLDER}/miniaudio")
  set_tests_properties(test_unit_miniaudio_alsa PROPERTIES RUN_SERIAL TRUE)
endif()

# The miniaudio engine against the real CoreAudio devices: needs BlackHole,
# skipped without it. Opens devices, so never in parallel with another.
if(APPLE)
  score_add_test(test_hw_coreaudio_engine
    SOURCES CoreAudioEngineTest.cpp
    LIBS "-framework CoreAudio" "-framework AudioToolbox")
  # As score-plugin-audio: the declarations only, the implementation is in ossia
  target_include_directories(test_hw_coreaudio_engine SYSTEM PRIVATE
    "${OSSIA_3RDPARTY_FOLDER}/miniaudio")
  set_tests_properties(test_hw_coreaudio_engine PROPERTIES
    LABELS "hardware;coreaudio" RUN_SERIAL TRUE TIMEOUT 600)

  # The same devices, through score's audio plug-in.
  if(TARGET score_plugin_audio)
    score_add_test(test_hw_coreaudio_app
      SOURCES CoreAudioAppTest.cpp
      APP
      PLUGINS score_plugin_audio score_plugin_deviceexplorer score_lib_device
              score_plugin_engine score_plugin_scenario score_lib_process
      LIBS "-framework CoreAudio" "-framework AudioToolbox")
    target_include_directories(test_hw_coreaudio_app SYSTEM PRIVATE
      "${OSSIA_3RDPARTY_FOLDER}/miniaudio")
    set_tests_properties(test_hw_coreaudio_app PROPERTIES
      LABELS "hardware;coreaudio" RUN_SERIAL TRUE TIMEOUT 600)
    # The audio warnings are read from the log: not filtered out by logging
    # rules the tests inherit (Qt does not call the handler for those), nor
    # made fatal.
    set_property(TEST test_hw_coreaudio_app APPEND PROPERTY ENVIRONMENT_MODIFICATION
      "QT_LOGGING_RULES=set:default.warning=true"
      "QT_LOGGING_CONF=unset:"
      "QT_FATAL_WARNINGS=unset:")
  endif()
endif()

# The WASAPI (miniaudio) backend, Windows' default driver, on the machine's
# default devices: it must play on a machine with no capture endpoint.
# Opens a real playback endpoint in shared mode and plays silence.
if(WIN32 AND TARGET score_plugin_audio)
  score_add_test(test_hw_wasapi_default_device
    SOURCES WasapiDefaultDeviceTest.cpp
    APP
    PLUGINS score_plugin_audio)
  # As score-plugin-audio: the declarations only, the implementation is in ossia
  target_include_directories(test_hw_wasapi_default_device SYSTEM PRIVATE
    "${OSSIA_3RDPARTY_FOLDER}/miniaudio")
  set_tests_properties(test_hw_wasapi_default_device PROPERTIES
    LABELS "hardware;wasapi" RUN_SERIAL TRUE TIMEOUT 300)

  # ... and a document's audio device has the channels of the default output,
  # whatever the count saved in the settings. Plays silence.
  score_add_test(test_hw_wasapi_audio_device_channels
    SOURCES WasapiAudioDeviceChannelsTest.cpp
    APP
    PLUGINS score_plugin_audio score_plugin_deviceexplorer score_lib_device)
  target_include_directories(test_hw_wasapi_audio_device_channels SYSTEM PRIVATE
    "${OSSIA_3RDPARTY_FOLDER}/miniaudio")
  set_tests_properties(test_hw_wasapi_audio_device_channels PROPERTIES
    LABELS "hardware;wasapi" RUN_SERIAL TRUE TIMEOUT 300)
endif()

# The "Add address" dialog of the audio device maps the channels the engine
# opened, not the counts saved in the settings.
if(TARGET score_plugin_audio)
  score_add_test(test_unit_audio_device_channels
    SOURCES AudioDeviceChannelsTest.cpp
    APP
    PLUGINS score_plugin_audio score_plugin_deviceexplorer score_lib_device)
endif()

score_add_test(test_unit_vector_domain_scalar
  SOURCES VectorDomainScalarTest.cpp)
if(TARGET score_plugin_avnd)
  score_add_test(test_unit_csv_player
    SOURCES CsvPlayerTest.cpp CsvReaderTest.cpp
    APP
    PLUGINS score_plugin_avnd score_plugin_scenario score_lib_process)
  target_include_directories(test_unit_csv_player PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish"
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-avnd")
  target_include_directories(test_unit_csv_player SYSTEM PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/csv2/include")
endif()

# Knob-like controls paint inside their bounding rect at every size and
# device pixel ratio; a hidden [.knob_paint_bench] case prints paint() costs.
score_add_test(test_unit_graphics_knob_paint
  SOURCES GraphicsKnobPaintTest.cpp
  APP)

# The value a slider or a knob draws fits its width: smaller, then cut.
score_add_test(test_unit_value_text_fit
  SOURCES ValueTextFitTest.cpp
  APP)

# The Bitfocus host's IPC framing and non-blocking writes, against a shell
# script standing in for the companion module.
if(UNIX AND NOT EMSCRIPTEN AND TARGET score_plugin_protocols)
  set(BITFOCUS_SRC_DIR
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-protocols/Protocols/Bitfocus")
  score_add_test(test_unit_bitfocus_framing
    SOURCES
      BitfocusFramingTest.cpp
      "${BITFOCUS_SRC_DIR}/BitfocusContext.cpp"
      "${BITFOCUS_SRC_DIR}/BitfocusContext.unix.cpp"
    LIBS ossia ${QT_PREFIX}::Network)
  target_include_directories(test_unit_bitfocus_framing PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-protocols")
endif()

if(TARGET score_plugin_fx)
  # LFO v3: the same value at a date whatever the buffer size, synced cycles
  # from the start or locked to the bars, the phase knob a whole cycle, drift
  # that runs for hours.
  score_add_test(test_unit_fx_lfo_phase_continuity
    SOURCES FxLfoPhaseContinuityTest.cpp
    PLUGINS score_plugin_fx)

  # LFO v3 one shot: a single cycle, then silence until Retrigger.
  score_add_test(test_unit_fx_lfo
    SOURCES FxLfoTest.cpp
    PLUGINS score_plugin_fx)

  # The LFO presets of the default package draw the curves they are named for.
  score_add_test(test_unit_fx_lfo_presets
    SOURCES FxLfoPresetsTest.cpp
    PLUGINS score_plugin_fx)

  # Metronome, quantizer, rate limiter and arpeggiator grids at every buffer
  # size, tempo and sample rate.
  score_add_test(test_unit_fx_grid_timing
    SOURCES FxGridTimingTest.cpp
    PLUGINS score_plugin_fx)
endif()

# The ALPHA / COMPOSITE / QUEUE / LAYER / TOPOLOGY header keys and auxiliary
# texture ladders of libisf: malformed headers are refused with invalid_file.
# Pure CPU: the parser and its GLSL generation.
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_isf_header_validation
    SOURCES IsfHeaderValidationTest.cpp
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui)
endif()

# Sampling an INPUTS image that ACCESS / FORMAT make a storage image is refused
# by name, with the fix, before the GLSL compiler sees it. Pure CPU.
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_isf_storage_image_sample
    SOURCES IsfStorageImageSampleTest.cpp
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui)
endif()

# ISF v1 PERSISTENT_BUFFERS parses into v2 persistent passes. Pure CPU.
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_isf_persistent_buffers
    SOURCES IsfPersistentBuffersTest.cpp
    PLUGINS score_plugin_gfx)
endif()

# Which frame a pass of a multi-pass ISF shader sees when it samples a
# persistent pass (RenderedISFNode's texture ping-pong against VVISF). Pure CPU.
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_isf_persistent_pass_order
    SOURCES IsfPersistentPassOrderTest.cpp
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui)
endif()

# Script durations out of the range of a TimeVal are refused, not wrapped.
if(TARGET score_plugin_js)
  score_add_test(test_unit_js_parse_duration_range
    SOURCES JsParseDurationRangeTest.cpp
    PLUGINS score_plugin_js)
endif()

# Animations from untrusted glTF files and inputs: unplayable keyframe data is
# refused at load, and AnimationPlayer clamps a NaN time. Pure CPU. The
# loader and player are hidden in the dynamic plugin, so they are compiled in.
if(TARGET score_plugin_threedim)
  set(_anim_robust_src "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-threedim/Threedim")
  score_plugin_hidden_sources(_anim_robust_hidden
      "${_anim_robust_src}/GltfParser.cpp" "${_anim_robust_src}/MorphTargets.cpp"
      "${_anim_robust_src}/AnimationPlayer.cpp")
  score_add_test(test_unit_threedim_animation_robustness
    SOURCES ThreedimAnimationRobustnessTest.cpp ${_anim_robust_hidden}
    PLUGINS score_plugin_threedim score_plugin_gfx score_plugin_avnd
    LIBS fastgltf ${QT_PREFIX}::Gui)
  target_include_directories(test_unit_threedim_animation_robustness SYSTEM PRIVATE
    $<TARGET_PROPERTY:score_plugin_threedim,INCLUDE_DIRECTORIES>)
endif()

# An exception from an asset parser is a rejected asset, not an exception out
# of the file port's process(). Same engine sources / libs as
# test_unit_threedim_asset_loader_failure.
if(TARGET score_plugin_threedim)
  score_add_test(test_unit_threedim_asset_parser_exception
    SOURCES
      AssetLoaderParserExceptionTest.cpp
      ${_threedim_hidden}
    PLUGINS score_plugin_threedim score_plugin_gfx score_plugin_avnd
    LIBS ${_threedim_test_libs} "${QT_PREFIX}::Gui")
  target_include_directories(test_unit_threedim_asset_parser_exception SYSTEM PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/vcglib"
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/eigen")
endif()

# The Instancer's bake count is clamped to what its source buffers hold. Runs on
# QRhi's Null backend; Instancer.cpp is compiled in, as in
# tests/threedim's test_threedim_instancer_clamp.
if(TARGET score_plugin_threedim)
  score_add_test(test_unit_instancer_bake_bounds
    SOURCES
      InstancerBakeBoundsTest.cpp
      "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-threedim/Threedim/Instancer.cpp"
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui)
  target_include_directories(test_unit_instancer_bake_bounds SYSTEM PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-threedim"
    "${SCORE_ROOT_BINARY_DIR}/src/plugins/score-plugin-threedim"
    $<TARGET_PROPERTY:score_plugin_threedim,INCLUDE_DIRECTORIES>)
endif()

# decode_synchronous() returns exactly the frames of the file, resampled or not:
# no end cut off, no zeros appended.
if(TARGET score_plugin_media)
  score_add_test(test_unit_audio_decode_synchronous_length
    SOURCES AudioDecodeSynchronousLengthTest.cpp
    APP
    PLUGINS score_plugin_media score_lib_process)
endif()

# Value display: the arrival light's timer is quiet while values stream and
# stops once the light is out.
score_add_test(test_unit_value_display_light
  SOURCES ValueDisplayLightTest.cpp
  APP
  PLUGINS score_plugin_ui score_plugin_scenario score_lib_process)

# An avendish control saved as another kind of control (a float slider that
# became a time chooser): value, address and cables survive the load, in JSON
# and in the binary format.
if(TARGET score_plugin_avnd AND TARGET score_plugin_fx AND TARGET score_plugin_engine)
  score_add_test(test_unit_avnd_control_kind_upgrade
    SOURCES AvndControlKindUpgradeTest.cpp
    APP
    PLUGINS score_plugin_avnd score_plugin_fx score_plugin_dataflow score_plugin_engine score_plugin_scenario score_lib_process)
  target_include_directories(test_unit_avnd_control_kind_upgrade PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish"
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-avnd")
endif()

# A Switch saved before Mode, Matched and Index, or before Send: its cables
# stay on the outlets they were on and Mode keeps its value as Select, in JSON
# and in the binary format.
if(TARGET score_plugin_avnd)
  score_add_test(test_unit_avnd_switch_upgrade
    SOURCES AvndSwitchUpgradeTest.cpp
    APP
    PLUGINS score_plugin_avnd score_plugin_dataflow score_plugin_engine score_plugin_scenario score_lib_process)
  target_include_directories(test_unit_avnd_switch_upgrade PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish"
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-avnd")

  # Long, bracketed, numeric-list and non-latin port names in a node and in
  # the inspector.
  score_add_test(test_unit_port_label_rendering
    SOURCES PortLabelRenderingTest.cpp
    APP
    PLUGINS score_plugin_avnd score_plugin_dataflow score_plugin_scenario score_lib_process)
endif()

# "Restart at bar lines" on a synced time chooser: which objects offer it, the
# mode the binding reads, the menu and its command, and the modes through a
# save and a load, values saved before the choice existed included.
if(TARGET score_plugin_avnd AND TARGET score_plugin_fx)
  score_add_test(test_unit_time_chooser_bar_sync
    SOURCES TimeChooserBarSyncTest.cpp
    APP
    PLUGINS score_plugin_avnd score_plugin_fx score_plugin_dataflow score_plugin_scenario score_lib_process)
  target_include_directories(test_unit_time_chooser_bar_sync PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish"
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-avnd")
endif()

# The MIDI objects whose controls changed kind, loaded from older scores and
# presets, and a score with an object that is no more.
if(TARGET score_plugin_avnd AND TARGET score_plugin_engine)
  score_add_test(test_unit_avnd_midi_control_upgrade
    SOURCES AvndMidiControlUpgradeTest.cpp
    APP
    PLUGINS score_plugin_avnd score_plugin_dataflow score_plugin_engine score_plugin_scenario score_lib_process)
  target_include_directories(test_unit_avnd_midi_control_upgrade PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish"
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-avnd")
endif()

# The grid chooser: a halp::grid_chooser's port saved and loaded with its
# {value, unit} and what it allows, a time chooser's value read as a grid, the
# values the object receives, and the knob's readouts, unit menu and detents.
if(TARGET score_plugin_avnd AND TARGET score_plugin_engine)
  score_add_test(test_unit_grid_chooser
    SOURCES GridChooserTest.cpp
    APP
    PLUGINS score_plugin_avnd score_plugin_dataflow score_plugin_engine score_plugin_scenario score_lib_process)
  target_include_directories(test_unit_grid_chooser PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish"
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-avnd")
endif()

# Double-click on the time chooser: synced back to 1/8 straight, free back to
# the default through the taper, at both ends of the range.
score_add_test(test_unit_time_chooser_double_click
  SOURCES TimeChooserDoubleClickTest.cpp
  APP)

# Quick clicks on the time chooser's readout (every second one a double-click)
# cycle through every mode; right-click types in a free time. Through a view,
# and on a Metro v2 control for the command / undo path.
if(TARGET score_plugin_fx)
  score_add_test(test_unit_time_chooser_readout_click
    SOURCES TimeChooserReadoutClickTest.cpp
    APP
    PLUGINS score_lib_process score_plugin_scenario score_plugin_fx)
endif()

# POLYGON_MODE line falls back to fill, warning once, without NonFillPolygonMode.
# Its own process: the warning is a process-wide once flag.
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_gfx_polygon_mode_fallback
    SOURCES GfxPolygonModeFallbackTest.cpp
    PLUGINS score_plugin_gfx score_lib_process
    LIBS ${QT_PREFIX}::Gui)
endif()

# Section and strip cell titles follow a skin font change.
score_add_test(test_unit_graphics_layout_title_font
  SOURCES GraphicsLayoutTitleFontTest.cpp
  APP)

# Tab and strip / detail layouts rebuilt in place, as an avnd UI is when its
# ports change.
# A shader process whose program changes and is undone during execution: the
# address rebinds of its ports must not reach the inlets the change replaced.
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_gfx_shader_change_exec
    SOURCES GfxShaderChangeExecTest.cpp
    APP
    PLUGINS score_plugin_gfx score_plugin_engine score_plugin_scenario score_lib_process)
endif()

# A script that changes between the audio and the GPU kind during execution.
if(TARGET score_plugin_js AND TARGET score_plugin_gfx AND TARGET score_plugin_protocols
   AND NOT EMSCRIPTEN)
  score_add_test(test_unit_js_script_type_change_exec
    SOURCES JsScriptTypeChangeExecTest.cpp
    GUI
    PLUGINS score_plugin_js score_plugin_gfx score_plugin_engine score_plugin_scenario
            score_lib_process score_plugin_deviceexplorer score_plugin_protocols)
endif()

score_add_test(test_unit_graphics_layout_rebuild
  SOURCES GraphicsLayoutRebuildTest.cpp
  APP)

# halp_meta(alignment, ...): children aligned in their cell, row or column;
# grids then size each column to its widest item.
score_add_test(test_unit_graphics_layout_alignment
  SOURCES GraphicsLayoutAlignmentTest.cpp
  APP
  PLUGINS score_lib_process)
target_include_directories(test_unit_graphics_layout_alignment PRIVATE
  "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include")

# GLX must not be handed to an NVIDIA vendor library whose kernel module and
# user-space driver are different releases: libglvnd has no fallback, so every
# GLX context creation fails and score lands on the Null backend.
score_add_test(test_unit_nvidia_glx_vendor
  SOURCES NvidiaGlxVendorTest.cpp
  PLUGINS score_lib_base
  LIBS ${QT_PREFIX}::Gui)

# The OpenGL probe on a context older than shaders, as Windows gives without a
# graphics driver.
if(UNIX AND NOT APPLE AND NOT EMSCRIPTEN)
  score_add_test(test_unit_opengl_without_shaders
    SOURCES OpenGLWithoutShadersTest.cpp
    PLUGINS score_lib_base
    LIBS ${QT_PREFIX}::Gui ${CMAKE_DL_LIBS}
    GUI)
  set_target_properties(test_unit_opengl_without_shaders PROPERTIES ENABLE_EXPORTS 1)
endif()

# What a command submits while it is applied is a part of it.
score_add_test(test_unit_command_nesting
  SOURCES CommandNestingTest.cpp
  APP
  PLUGINS score_lib_base)

# The selection stack keeps its empty bottom selection through the capped
# history and object pruning.
score_add_test(test_unit_selection_stack_bottom
  SOURCES SelectionStackBottomTest.cpp
  PLUGINS score_lib_base)

# Objects destroyed during a command leave the selection stack in one sweep,
# with the stack the per-object prune gives.
score_add_test(test_unit_selection_stack_batch
  SOURCES SelectionStackBatchTest.cpp
  PLUGINS score_lib_base)

# A command submitted in the redo of another goes after it in a macro.
score_add_test(test_unit_macro_command_order
  SOURCES MacroCommandOrderTest.cpp
  APP
  PLUGINS score_lib_base)

# Edits applied before the command that holds them is pushed.
score_add_test(test_unit_command_stack_pending_step
  SOURCES CommandStackPendingStepTest.cpp
  APP
  PLUGINS score_lib_base)

# libisf's raw raster Mode control and CSF geometry TOPOLOGY (parser only).
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_isf_raw_raster_mode
    SOURCES IsfRawRasterModeTest.cpp
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui)
  target_compile_definitions(test_unit_isf_raw_raster_mode PRIVATE
    GFX_TEST_CORPUS_DIR="${SCORE_ROOT_SOURCE_DIR}/tests/gfx/corpus")
endif()

# Storage image declarations: the highest binding in a shader's GLSL, and the
# QRhi format of a GLSL image format qualifier.
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_gfx_storage_image_binding
    SOURCES GfxStorageImageBindingTest.cpp
    PLUGINS score_plugin_gfx score_lib_process
    LIBS ${QT_PREFIX}::Gui)
endif()

# isf::descriptor's VSA background colour defaults to transparent.
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_isf_descriptor_defaults
    SOURCES IsfDescriptorDefaultsTest.cpp
    PLUGINS score_plugin_gfx)
endif()

# A library rescan cancels the scan still running; cancelAll() stops every
# watch's scan.
score_add_test(test_unit_recursive_watch_rescan
  SOURCES RecursiveWatchRescanTest.cpp
  PLUGINS score_lib_base)

# for_all_files follows directory links (and Windows junctions) out of the
# walked folder, UTF-8 throughout, and a link back up the tree is walked once.
score_add_test(test_unit_recursive_watch_symlink
  SOURCES RecursiveWatchSymlinkTest.cpp
  PLUGINS score_lib_base)

# LAYER / QUEUE raw raster keys: parsing, generated draw and resolve stages, and
# the resolve fixtures baked for every backend's language.
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_isf_layer_queue
    SOURCES IsfLayerQueueTest.cpp
    PLUGINS score_plugin_gfx score_lib_process
    LIBS ${QT_PREFIX}::Gui)
  target_compile_definitions(test_unit_isf_layer_queue PRIVATE
    GFX_TEST_CORPUS_DIR="${SCORE_ROOT_SOURCE_DIR}/tests/gfx/corpus")
endif()

# Regex patterns edited during playback are compiled by the worker, never on
# the audio thread, and the latest edit wins.
# A GPU object's worker results reach it at its tick, without the Qt event
# loop, and are dropped on the worker once its node is gone.
if(TARGET score_plugin_avnd AND TARGET score_plugin_gfx)
  score_add_test(test_unit_avnd_gpu_worker_results
    SOURCES AvndGpuWorkerResultsTest.cpp
    PLUGINS score_plugin_avnd score_plugin_gfx)
  target_include_directories(test_unit_avnd_gpu_worker_results PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-avnd"
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include")
endif()

if(TARGET score_plugin_avnd)
  score_add_test(test_unit_avnd_regex_compile_off_audio_thread
    SOURCES AvndRegexCompileOffAudioThreadTest.cpp
    PLUGINS score_plugin_avnd)
  target_include_directories(test_unit_avnd_regex_compile_off_audio_thread PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-avnd"
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include")
endif()

# Buffer queue: the output of every mode, data choice and Pop setting.
if(TARGET score_plugin_avnd)
  score_add_test(test_unit_avnd_buffer_queue_modes
    SOURCES AvndBufferQueueModesTest.cpp
    PLUGINS score_plugin_avnd)
  target_include_directories(test_unit_avnd_buffer_queue_modes PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-avnd"
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include")
endif()

# Pattern combiner: every mode over float, list and map inputs.
if(TARGET score_plugin_avnd)
  score_add_test(test_unit_avnd_pattern_combiner
    SOURCES AvndPatternCombinerTest.cpp
    PLUGINS score_plugin_avnd)
  target_include_directories(test_unit_avnd_pattern_combiner PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-avnd"
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include")
endif()

# Interpolator: weighted means of every value type, without allocating.
if(TARGET score_plugin_avnd)
  score_add_test(test_unit_avnd_interpolator
    SOURCES AvndInterpolatorTest.cpp
    PLUGINS score_plugin_avnd)
  target_include_directories(test_unit_avnd_interpolator PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-avnd"
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include")
endif()

# Pattern combiner in a document: 3.9.0 documents and presets, the controls
# greyed out while the mode does not read them, and its outlet in its node.
if(TARGET score_plugin_avnd)
  score_add_test(test_unit_avnd_pattern_combiner_ui
    SOURCES AvndPatternCombinerUiTest.cpp
    GUI
    APP
    PLUGINS score_plugin_avnd score_plugin_scenario score_lib_process)
endif()

# The %t / %n placeholders of recorder and save-file paths, resolved where the
# file is written.
if(TARGET score_plugin_avnd)
  score_add_test(test_unit_avnd_save_path_placeholders
    SOURCES AvndSavePathPlaceholdersTest.cpp
    APP
    PLUGINS score_plugin_avnd score_plugin_scenario score_lib_process)
  target_include_directories(test_unit_avnd_save_path_placeholders PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-avnd")
  # glibc overwrites what is freed: a worker that reads a closed document fails.
  set_property(TEST test_unit_avnd_save_path_placeholders APPEND PROPERTY ENVIRONMENT_MODIFICATION
    "GLIBC_TUNABLES=set:glibc.malloc.tcache_count=0:glibc.malloc.perturb=165")
endif()

# The Audio recorder's ticks: no allocation, a buffer pool the worker gives
# back, the file written, and a prepare from the tick that keeps the worker.
if(TARGET score_plugin_avnd)
  score_add_test(test_unit_avnd_audio_recorder
    SOURCES AvndAudioRecorderTest.cpp
    APP
    PLUGINS score_plugin_avnd score_plugin_scenario score_lib_process)
  target_include_directories(test_unit_avnd_audio_recorder PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-avnd"
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include")
  # glibc overwrites what is freed: a worker that reads a closed document fails.
  set_property(TEST test_unit_avnd_audio_recorder APPEND PROPERTY ENVIRONMENT_MODIFICATION
    "GLIBC_TUNABLES=set:glibc.malloc.tcache_count=0:glibc.malloc.perturb=165")
endif()

# LV2 plug-ins run for part of the audio buffer read and write at the tick's
# frames: CV and audio, a tick starting mid-buffer, a buffer split in two.
if(TARGET score_plugin_lv2)
  score_add_test(test_unit_lv2_tick_offset
    SOURCES LV2TickOffsetTest.cpp
    APP
    PLUGINS score_plugin_lv2 score_lib_process
    LIBS Lilv)
  add_dependencies(test_unit_lv2_tick_offset score_test_gain_lv2)
  target_compile_definitions(test_unit_lv2_tick_offset PRIVATE
    SCORE_TEST_LV2_BUNDLE="${SCORE_ROOT_BINARY_DIR}/tests/lv2/score-test-gain.lv2")
  target_include_directories(test_unit_lv2_tick_offset PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-lv2"
    "${LV2_PATH}"
    $<TARGET_PROPERTY:Suil,INTERFACE_INCLUDE_DIRECTORIES>
    "${OSSIA_3RDPARTY_FOLDER}/readerwriterqueue")
endif()

# LV2 works are done on the instance that asked and answered to it, with two
# nodes on two threads too, and cost the audio thread no allocation.
if(TARGET score_plugin_lv2 AND NOT WIN32)
  score_add_test(test_unit_lv2_worker
    SOURCES LV2WorkerTest.cpp
    APP
    PLUGINS score_plugin_lv2 score_lib_process
    LIBS Lilv ${CMAKE_DL_LIBS})
  add_dependencies(test_unit_lv2_worker score_test_gain_lv2)
  target_compile_definitions(test_unit_lv2_worker PRIVATE
    SCORE_TEST_LV2_BUNDLE="${SCORE_ROOT_BINARY_DIR}/tests/lv2/score-test-gain.lv2")
  target_include_directories(test_unit_lv2_worker PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-lv2"
    "${LV2_PATH}"
    $<TARGET_PROPERTY:Suil,INTERFACE_INCLUDE_DIRECTORIES>
    "${OSSIA_3RDPARTY_FOLDER}/readerwriterqueue")
endif()

# Bytebeat formulas, JIT-compiled, against the sound of a JS engine and of C
if(TARGET score_plugin_jit)
  score_add_test(test_unit_bytebeat
    SOURCES BytebeatTest.cpp BytebeatExecTest.cpp
    APP
    PLUGINS score_plugin_jit score_plugin_engine score_plugin_scenario score_lib_process)
  target_include_directories(test_unit_bytebeat PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-jit")
  if(UNIX AND NOT APPLE AND NOT EMSCRIPTEN)
    set_target_properties(test_unit_bytebeat PROPERTIES ENABLE_EXPORTS 1)
  endif()
  if(((UNIX AND NOT APPLE AND NOT EMSCRIPTEN) OR WIN32)
     AND SCORE_DEPLOYMENT_BUILD AND TEST test_unit_bytebeat)
    cmake_path(GET CMAKE_CXX_COMPILER PARENT_PATH _bytebeat_sdk)
    cmake_path(GET _bytebeat_sdk PARENT_PATH _bytebeat_sdk)
    if(IS_DIRECTORY "${_bytebeat_sdk}/include/c++")
      set_property(TEST test_unit_bytebeat APPEND PROPERTY
        ENVIRONMENT_MODIFICATION "SCORE_JIT_SDK=set:${_bytebeat_sdk}")
    endif()
  endif()

  # The JIT's resource directory, runtimes, multiarch and build tree arguments
  score_add_test(test_unit_jit_search_paths
    SOURCES JitSearchPathsTest.cpp
    PLUGINS score_plugin_jit)
  target_include_directories(test_unit_jit_search_paths PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-jit")
endif()

# The GLSL libisf generates for accepted headers bakes on every backend:
# clip / cull distances, bgra8 images, VSA shared-resource inputs.
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_isf_generated_glsl_bake
    SOURCES IsfGeneratedGlslBakeTest.cpp
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui)
endif()

# A CSF storage buffer's LAYOUT size covers what the compiled shader addresses.
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_csf_storage_layout_size
    SOURCES CsfStorageLayoutSizeTest.cpp
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui)
endif()

# PERSISTENT storage images / buffers are read_write only.
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_isf_persistent_access
    SOURCES IsfPersistentAccessTest.cpp
    PLUGINS score_plugin_gfx)
endif()

# PIPELINE_STATE TOPOLOGY names with an underscore.
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_pipeline_state_topology
    SOURCES PipelineStateTopologyTest.cpp
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui)
endif()

# VERTEX_SHADER_ART header defaults: POINT_COUNT, PRIMITIVE_MODE, DESCRIPTION.
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_isf_vsa_header
    SOURCES IsfVsaHeaderTest.cpp
    PLUGINS score_plugin_gfx)
endif()

# ISF render node control defaults are the UI's.
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_isf_node_defaults
    SOURCES IsfNodeDefaultsTest.cpp
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui)
endif()

# ISF pass WIDTH / HEIGHT expressions bind controls by port, past resources.
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_isf_pass_size_expression
    SOURCES IsfPassSizeExpressionTest.cpp
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui)
endif()

# CSF storage image shapes without a GPU type (cube array, 3D array) are rejected.
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_isf_csf_image_shape
    SOURCES IsfCsfImageShapeTest.cpp
    PLUGINS score_plugin_gfx)
endif()

# Generated CSF INDIRECT command records: indexed fields named for what they
# hold, at the native word offsets (shader board C50).
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_csf_indirect_record
    SOURCES CsfIndirectRecordTest.cpp
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui)
endif()

# A CSF geometry attribute's DEFAULT is stored as its declared type's words;
# values the type cannot hold and non-optional attributes are refused. Pure CPU.
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_csf_attribute_default
    SOURCES CsfAttributeDefaultTest.cpp
    PLUGINS score_plugin_gfx)
endif()

# RUNTIME geometry inputs: two bindings before the attributes, accessors that
# bake on every backend, refused where they describe nothing. Pure CPU.
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_csf_geometry_runtime
    SOURCES CsfGeometryRuntimeTest.cpp
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui)
endif()

# REPEAT groups of CSF passes: authored order kept, groups recorded,
# ITERATIONINDEX baked on every backend, malformed groups refused. Pure CPU.
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_csf_repeat
    SOURCES CsfRepeatTest.cpp
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui)
endif()

# The ISF drop handler leaves .glsl to geometry filters and includes (F01).
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_shader_drop_extensions
    SOURCES ShaderDropExtensionsTest.cpp
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui)
endif()

# Model Display controls: Far inside its range (M04), blend labels (M08).
if(TARGET score_plugin_threedim)
  score_add_test(test_unit_model_display_controls
    SOURCES ModelDisplayControlsTest.cpp
    APP
    PLUGINS score_plugin_threedim score_plugin_gfx score_lib_process
    LIBS ${QT_PREFIX}::Gui)
endif()

# Scene Filter "keep matching names" keeps the parent chain (P03).
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_scene_filter_name
    SOURCES SceneFilterNameTest.cpp
    PLUGINS score_plugin_gfx)
endif()

# A CSF attribute's published vertex format follows its GLSL type (C42).
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_csf_attribute_format
    SOURCES CsfAttributeFormatTest.cpp
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui)
endif()

# The flattened scene filter selects draws inside a merged batch (P05).
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_flattened_scene_filter_draws
    SOURCES FlattenedSceneFilterDrawsTest.cpp
    PLUGINS score_plugin_gfx)
endif()

# A texture inlet is read-only when the shader declares its sampler (U34).
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_isf_inlet_sampler
    SOURCES IsfInletSamplerTest.cpp
    APP
    PLUGINS score_plugin_gfx score_lib_process
    LIBS ${QT_PREFIX}::Gui)

  # mouse / touch shader inputs default to the window device's pointer
  # addresses, the same way in ISF and VSA.
  score_add_test(test_unit_shader_pointer_binding
    SOURCES ShaderPointerBindingTest.cpp
    APP
    PLUGINS score_plugin_gfx score_lib_process score_plugin_deviceexplorer
            $<$<TARGET_EXISTS:score_plugin_ui>:score_plugin_ui>
    LIBS ${QT_PREFIX}::Gui)
endif()

# The CPU twin of the CSF attribute scatter decodes like the shader (C40).
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_gpu_buffer_scatter_cpu
    SOURCES GpuBufferScatterCpuTest.cpp
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui)
endif()

# Every pass of a COMPUTE_SHADER is a compute pass, LOCAL_SIZE or not (C30).
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_csf_pass_classification
    SOURCES CsfPassClassificationTest.cpp
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui)
endif()

# PIPELINE_STATE counts, masks and DEPTH_BIAS are strict integers (R12).
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_pipeline_state_numbers
    SOURCES PipelineStateNumbersTest.cpp
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui)
endif()

# An unknown input / resource TYPE is a parse error (U38).
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_isf_input_type
    SOURCES IsfInputTypeTest.cpp
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui)
endif()

# ISF header after a licence comment; JSON comments and trailing commas (U01).
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_isf_header_syntax
    SOURCES IsfHeaderSyntaxTest.cpp
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui)
endif()

# Header keys and keyword values are case-independent (U02).
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_isf_case_insensitive
    SOURCES IsfCaseInsensitiveTest.cpp
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui)
endif()

# Storage-image VISIBILITY defaults and spellings (U43).
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_isf_visibility
    SOURCES IsfVisibilityTest.cpp
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui)
endif()

# Classic ISF rejects volume / cubemap / GENERATE_MIPS outputs (F15).
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_isf_classic_outputs
    SOURCES IsfClassicOutputsTest.cpp
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui)
endif()

# EXTENSIONS validation and dedup (B14).
if(TARGET score_plugin_gfx)
  score_add_test(test_unit_isf_extensions
    SOURCES IsfExtensionsTest.cpp
    PLUGINS score_plugin_gfx
    LIBS ${QT_PREFIX}::Gui)
endif()

# A preset of the library through score's own loader (Preset::fromJson, the
# load-preset command, the avnd binding's conversion) gives the object the
# values the preset harnesses give it.
if(TARGET score_plugin_fx)
  # A preset file keeps data that is not JSON byte for byte.
  score_add_test(test_unit_preset_json
    SOURCES PresetJsonTest.cpp
    APP
    PLUGINS score_plugin_fx score_lib_process)
endif()

if(TARGET score_plugin_avnd AND TARGET score_plugin_fx)
  score_add_test(test_unit_preset_loader
    SOURCES PresetLoaderTest.cpp
    APP
    PLUGINS score_plugin_avnd score_plugin_fx score_plugin_dataflow
            score_plugin_engine score_plugin_scenario score_lib_process)
  target_include_directories(test_unit_preset_loader PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish"
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/include"
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/avendish/examples")
endif()

# Every MIDI object preset through the application: box and inspector views,
# the load-preset command, playback on the audio engine with notes cabled in,
# a second preset while playing, stop and removal.
if(TARGET score_plugin_avnd AND TARGET score_plugin_fx AND TARGET score_plugin_midi
   AND TARGET score_plugin_engine AND TARGET score_lib_inspector)
  score_add_test(test_unit_preset_app
    SOURCES PresetAppTest.cpp
    GUI
    PLUGINS score_plugin_avnd score_plugin_fx score_plugin_midi score_plugin_dataflow
            score_plugin_engine score_plugin_scenario score_lib_process
            score_lib_inspector)
  set_tests_properties(test_unit_preset_app PROPERTIES TIMEOUT 900)
endif()

# The preset tests read the copy of the default package's presets kept in the
# tree; SCORE_PRESETS_ROOT, when set, still overrides it.
foreach(_preset_test
    test_unit_avnd_midi_delay_presets
    test_unit_avnd_midi_life_presets
    test_unit_avnd_midi_humanizer_presets
    test_unit_avnd_midi_sustain_presets
    test_unit_avnd_midi_scaler_presets
    test_unit_avnd_midi_dispatcher_presets
    test_unit_avnd_midi_mpe_presets
    test_unit_avnd_midi_random_sequencer_presets
    test_unit_avnd_midi_filter_presets
    test_unit_avnd_midi_transform_presets
    test_unit_avnd_midi_value_shaper_presets
    test_unit_avnd_midi_sync_in_presets
    test_unit_avnd_midi_sync_out_presets
    test_unit_avnd_midi_progression_player_presets
    test_unit_fx_arpeggiator_presets
    test_unit_fx_quantifier_presets
    test_unit_fx_chord_presets
    test_unit_fx_midi_scale_presets
    test_unit_fx_looper_presets
    test_unit_fx_lfo_presets
    test_unit_preset_loader
    test_unit_preset_app
    test_unit_avnd_control_kind_upgrade
    test_unit_avnd_midi_control_upgrade
    test_unit_avnd_processor_to_ui)
  if(TARGET ${_preset_test})
    target_compile_definitions(${_preset_test} PRIVATE
      "SCORE_TEST_PRESETS_ROOT=\"${SCORE_ROOT_SOURCE_DIR}/tests/fixtures/presets\"")
  endif()
endforeach()

# They change the library's root in the test profile they share, or write
# files under it: one at a time
foreach(_t test_unit_locate_file_path test_unit_midi_device_picker test_unit_packagemanager_firstrun
           test_unit_startscreen_library test_unit_package_downloads
           test_unit_can_enumerator)
  if(TEST ${_t})
    set_property(TEST ${_t} APPEND PROPERTY RESOURCE_LOCK score_library_root)
  endif()
endforeach()

# --- score::PluginWindow, the window of every plug-in host's editor ----------
score_add_test(test_unit_plugin_window
  SOURCES PluginWindowTest.cpp
  LIBS ${QT_PREFIX}::Gui ${QT_PREFIX}::Widgets)

# A parameter a VST 2 editor changes reaches its control, as the plug-in has it.
if(TARGET score_plugin_vst AND TARGET score_test_vst_unflagged_instrument
   AND TARGET score_test_vst_edited_effect)
  score_add_test(test_unit_vst_editor_automate
    SOURCES VstEditorAutomateTest.cpp
    APP
    PLUGINS score_lib_process score_plugin_vst)
  target_include_directories(test_unit_vst_editor_automate PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-vst")
  add_dependencies(test_unit_vst_editor_automate
    score_test_vst_unflagged_instrument score_test_vst_edited_effect)
  target_compile_definitions(test_unit_vst_editor_automate PRIVATE
    SCORE_VST_UNFLAGGED_INSTRUMENT="$<TARGET_FILE:score_test_vst_unflagged_instrument>"
    SCORE_VST_EDITED_EFFECT="$<TARGET_FILE:score_test_vst_edited_effect>")
endif()

# A VST3 gain made with the SDK's AudioEffect and EditController, and a
# parameter its editor moves while nothing plays, through a save and a load.
if(TARGET score_plugin_vst3 AND TARGET base AND TARGET pluginterfaces AND UNIX AND NOT APPLE)
  set(_sdk "${SCORE_ROOT_SOURCE_DIR}/3rdparty/vst3/public.sdk/source")
  add_library(score_test_vst3_edited_gain MODULE
    vst3-fixtures/EditedGain.cpp
    "${_sdk}/vst/vstaudioeffect.cpp"
    "${_sdk}/vst/vstbus.cpp"
    "${_sdk}/vst/vstcomponent.cpp"
    "${_sdk}/vst/vstcomponentbase.cpp"
    "${_sdk}/vst/vsteditcontroller.cpp"
    "${_sdk}/vst/vstinitiids.cpp"
    "${_sdk}/vst/vstparameters.cpp"
    "${_sdk}/main/linuxmain.cpp"
    "${_sdk}/main/moduleinit.cpp"
    "${_sdk}/main/pluginfactory.cpp"
    "${_sdk}/common/commoniids.cpp"
    "${_sdk}/common/pluginview.cpp")
  # A sanitized module calls into the runtime the host executable carries
  # (__asan_report_*, ...): those stay undefined until it is loaded.
  if(NOT SCORE_HAS_SANITIZERS)
    target_link_options(score_test_vst3_edited_gain PRIVATE "-Wl,--no-undefined")
  endif()
  target_include_directories(score_test_vst3_edited_gain PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/vst3")
  target_link_libraries(score_test_vst3_edited_gain PRIVATE base pluginterfaces)
  set(_bundle "${CMAKE_CURRENT_BINARY_DIR}/score-test-edited-gain.vst3")
  set_target_properties(score_test_vst3_edited_gain PROPERTIES
    PREFIX ""
    OUTPUT_NAME "score-test-edited-gain"
    LIBRARY_OUTPUT_DIRECTORY "${_bundle}/Contents/x86_64-linux")

  score_add_test(test_unit_vst3_editor_state
    SOURCES Vst3EditorStateTest.cpp
    APP
    PLUGINS score_plugin_vst3 score_plugin_dataflow score_plugin_engine score_plugin_scenario
      score_plugin_media score_plugin_audio score_lib_process
    LIBS sdk_common sdk_hosting)
  target_include_directories(test_unit_vst3_editor_state PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-vst3")
  add_dependencies(test_unit_vst3_editor_state score_test_vst3_edited_gain)
  target_compile_definitions(test_unit_vst3_editor_state PRIVATE
    SCORE_VST3_EDITED_GAIN="${_bundle}")
endif()

# A VST3 editor that only takes some sizes, and its window resized from outside
# at several scalings of Qt.
find_library(SCORE_TEST_XCB xcb)
if(TARGET score_plugin_vst3 AND TARGET base AND TARGET pluginterfaces AND UNIX AND NOT APPLE
   AND SCORE_TEST_XCB)
  set(_sdk "${SCORE_ROOT_SOURCE_DIR}/3rdparty/vst3/public.sdk/source")
  add_library(score_test_vst3_resizable_view MODULE
    vst3-fixtures/ResizableView.cpp
    "${_sdk}/vst/vstaudioeffect.cpp"
    "${_sdk}/vst/vstbus.cpp"
    "${_sdk}/vst/vstcomponent.cpp"
    "${_sdk}/vst/vstcomponentbase.cpp"
    "${_sdk}/vst/vsteditcontroller.cpp"
    "${_sdk}/vst/vstinitiids.cpp"
    "${_sdk}/vst/vstparameters.cpp"
    "${_sdk}/main/linuxmain.cpp"
    "${_sdk}/main/moduleinit.cpp"
    "${_sdk}/main/pluginfactory.cpp"
    "${_sdk}/common/commoniids.cpp"
    "${_sdk}/common/pluginview.cpp")
  # A sanitized module calls into the runtime the host executable carries
  # (__asan_report_*, ...): those stay undefined until it is loaded.
  if(NOT SCORE_HAS_SANITIZERS)
    target_link_options(score_test_vst3_resizable_view PRIVATE "-Wl,--no-undefined")
  endif()
  target_include_directories(score_test_vst3_resizable_view PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/3rdparty/vst3")
  target_link_libraries(score_test_vst3_resizable_view PRIVATE
    base pluginterfaces ${SCORE_TEST_XCB})
  set(_bundle "${CMAKE_CURRENT_BINARY_DIR}/score-test-resizable-view.vst3")
  set_target_properties(score_test_vst3_resizable_view PROPERTIES
    PREFIX ""
    OUTPUT_NAME "score-test-resizable-view"
    LIBRARY_OUTPUT_DIRECTORY "${_bundle}/Contents/x86_64-linux")

  score_add_test(test_unit_vst3_editor_resize
    SOURCES Vst3EditorResizeTest.cpp
    GUI
    PLUGINS score_plugin_vst3 score_plugin_dataflow score_plugin_engine score_plugin_scenario
      score_plugin_media score_plugin_audio score_lib_process
    LIBS sdk_common sdk_hosting ${SCORE_TEST_XCB} ${CMAKE_DL_LIBS})
  target_include_directories(test_unit_vst3_editor_resize PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/src/plugins/score-plugin-vst3")
  add_dependencies(test_unit_vst3_editor_resize score_test_vst3_resizable_view)
  target_compile_definitions(test_unit_vst3_editor_resize PRIVATE
    SCORE_VST3_RESIZABLE_VIEW="${_bundle}")
  set_property(TEST test_unit_vst3_editor_resize APPEND PROPERTY
    ENVIRONMENT_MODIFICATION "QT_SCALE_FACTOR=set:1")

  # The same at the scalings where Qt's pixels and the editor's do not match
  score_test_display_wrapper(_display_wrapper)
  foreach(_scale 1.25 1.5 2)
    add_test(NAME test_unit_vst3_editor_resize_${_scale}
      COMMAND ${_display_wrapper} $<TARGET_FILE:test_unit_vst3_editor_resize>)
    set_tests_properties(test_unit_vst3_editor_resize_${_scale} PROPERTIES
      WORKING_DIRECTORY "${SCORE_ROOT_BINARY_DIR}"
      ENVIRONMENT "SCORE_AUDIO_BACKEND=dummy;SCORE_DISABLE_AUDIOPLUGINS=1"
      LABELS "gui"
      SKIP_RETURN_CODE 4)
    set_property(TEST test_unit_vst3_editor_resize_${_scale} APPEND PROPERTY
      ENVIRONMENT_MODIFICATION ${SCORE_TEST_ENVIRONMENT} "QT_SCALE_FACTOR=set:${_scale}")
  endforeach()
endif()

score_add_test(test_unit_timers
  SOURCES TimersTest.cpp
  PLUGINS score_lib_base)

score_add_test(test_unit_layered_layout
  SOURCES LayeredLayoutTest.cpp
  PLUGINS score_plugin_scenario)
# The WAV writer of recorded takes: every format reads back, RF64 past the
# RIFF limit.
if(TARGET score_plugin_recording AND TARGET score_plugin_media)
  score_add_test(test_unit_wav_stream_writer
    SOURCES WavStreamWriterTest.cpp
    PLUGINS score_plugin_recording score_plugin_media)
endif()

# The audio recorder of the recording engine, driven tick by tick: start at
# once, on the next bar, waiting for its box, length, lost blocks counted.
if(TARGET score_plugin_recording)
  score_add_test(test_unit_audio_record_engine
    SOURCES AudioRecordEngineTest.cpp
    PLUGINS score_plugin_recording score_plugin_media)

  # The MIDI recorder: messages dated in the box, start on the bar or on the
  # first message, length, notes paired.
  score_add_test(test_unit_midi_record_engine
    SOURCES MidiRecordEngineTest.cpp
    PLUGINS score_plugin_recording)

  # The value recorder and the value take file it makes.
  score_add_test(test_unit_value_record_engine
    SOURCES ValueRecordEngineTest.cpp
    PLUGINS score_plugin_recording)

  # The automation curves made of recorded values.
  score_add_test(test_unit_recorded_curves
    SOURCES RecordedCurvesTest.cpp
    PLUGINS score_plugin_recording score_plugin_curve)

  # Values recorded into an automation: a long run is one sampled segment.
  score_add_test(test_unit_recorded_splice
    SOURCES RecordedSpliceTest.cpp
    APP
    PLUGINS score_plugin_recording score_plugin_curve score_plugin_automation
      score_plugin_scenario score_plugin_engine score_lib_process)

  # The count-in of a recording: the metronome while the takes wait.
  score_add_test(test_unit_record_count_in
    SOURCES CountInTest.cpp
    PLUGINS score_plugin_recording score_plugin_media)

  # A take cut into its passes.
  score_add_test(test_unit_record_passes
    SOURCES PassesTest.cpp
    PLUGINS score_plugin_recording score_plugin_media)

  # Notes recorded into a piano roll.
  score_add_test(test_unit_overdub_notes
    SOURCES OverdubNotesTest.cpp
    APP
    PLUGINS score_plugin_recording score_plugin_midi score_plugin_automation
      score_plugin_curve)
endif()

# The meters a view asks the execution for come back through the telemetry
# arena, at the document's coarse rate, gated by the execution-update setting.
if(TARGET score_plugin_engine)
  score_add_test(test_unit_telemetry_exec
    SOURCES TelemetryExecTest.cpp
    APP
    PLUGINS score_plugin_engine score_plugin_audio score_plugin_scenario score_lib_process
            score_plugin_deviceexplorer score_lib_device)
endif()

# A port of the audio device is edited in place while the engine runs:
# processes may hold a pointer to it.
if(TARGET score_plugin_audio)
  score_add_test(test_unit_audio_port_edit
    SOURCES AudioPortEditTest.cpp
    APP
    PLUGINS score_plugin_audio score_plugin_deviceexplorer score_lib_device)
endif()

if(TARGET score_plugin_audio)
  score_add_test(test_unit_audio_routing
    SOURCES AudioRoutingTest.cpp
    APP
    PLUGINS score_plugin_audio score_plugin_deviceexplorer score_plugin_scenario
            score_lib_process score_lib_device)
endif()

# The strips of the mixer panel, through their widgets.
if(TARGET score_plugin_audio AND TARGET score_plugin_media)
  score_add_test(test_unit_mixer_strips
    SOURCES MixerStripTest.cpp
    GUI
    PLUGINS score_plugin_audio score_plugin_media score_plugin_deviceexplorer
            score_plugin_scenario score_lib_process score_lib_device)
endif()

# They measure time: nothing runs beside them
foreach(_t test_unit_step_gate_release test_unit_patternist_robustness test_unit_musical_grid
           test_unit_timers test_unit_audio_tick_handshake)
  if(TEST ${_t})
    set_tests_properties(${_t} PROPERTIES RUN_SERIAL TRUE)
    set_property(TEST ${_t} APPEND PROPERTY LABELS timing)
  endif()
endforeach()
