project(score_plugin_dataset LANGUAGES CXX)

score_common_setup()

find_package(${QT_VERSION} REQUIRED COMPONENTS Core Widgets)

set(HDRS
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Table.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Units.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Groups.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/GpuOutputs.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/GpuFeeder.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/GpuOutputsEditor.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Rows.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Stream.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/StreamWindow.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/NumberText.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Reader.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Readers/MappedFile.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Readers/CSVReader.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Readers/JSONDataReader.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Readers/NPYReader.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Readers/Columnar.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Commands/CommandFactory.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Commands/Commands.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Metadata.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Model.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Calendar.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/WorkerReplies.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/PlaybackTypes.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Playback.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Node.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Executor.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Segmented.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/TimeScaleEdit.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/RowRangeEdit.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/ImportDialog.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/DropHandler.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/DataView.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/LayerView.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/LayerFactory.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/TableEdit.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Editor.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/LayerPresenter.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/SettingsTabs.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/ConvertToAutomations.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Serialization.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Settings/Model.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Settings/View.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Settings/Presenter.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Settings/Factory.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/ApplicationPlugin.hpp"

  "${CMAKE_CURRENT_SOURCE_DIR}/score_plugin_dataset.hpp"
)

set(SRCS
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Table.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/ApplicationPlugin.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Units.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Groups.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/GpuOutputs.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/GpuFeeder.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/GpuOutputsEditor.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Stream.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/StreamWindow.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Reader.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Readers/CSVReader.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Readers/JSONDataReader.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Readers/NPYReader.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Readers/Columnar.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Commands/CommandFactory.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Commands/Commands.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Model.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Playback.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Node.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Executor.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Segmented.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/TimeScaleEdit.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/RowRangeEdit.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/ImportDialog.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/DropHandler.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/DataView.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/LayerView.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/LayerFactory.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/TableEdit.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Editor.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/LayerPresenter.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/SettingsTabs.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/ConvertToAutomations.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Serialization.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Settings/Model.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Settings/View.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Settings/Presenter.cpp"

  "${CMAKE_CURRENT_SOURCE_DIR}/score_plugin_dataset.cpp"
)

# Columnar formats, from submodules built into the plug-in.
# Feather v2 / Arrow IPC: nanoarrow, plain C11, builds everywhere score does.
set(_dataset_arrow_default OFF)
if(EXISTS "${SCORE_ROOT_SOURCE_DIR}/3rdparty/nanoarrow/src/nanoarrow/nanoarrow.h")
  set(_dataset_arrow_default ON)
endif()
option(SCORE_DATASET_ARROW "Read Feather / Arrow IPC files in the Dataset process" ${_dataset_arrow_default})
if(SCORE_DATASET_ARROW)
  include("${SCORE_ROOT_SOURCE_DIR}/3rdparty/nanoarrow.cmake")
  if(NOT TARGET score_nanoarrow)
    message(WARNING "SCORE_DATASET_ARROW: 3rdparty/nanoarrow is missing, Feather files will not be read")
    set(SCORE_DATASET_ARROW OFF)
  endif()
endif()
if(SCORE_DATASET_ARROW)
  list(APPEND HDRS
    "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Readers/ArrowReader.hpp")
  list(APPEND SRCS
    "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Readers/ArrowIpc.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Readers/ArrowIpc.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Readers/ArrowReader.cpp")
endif()

# Parquet: carquet. Not built for WebAssembly yet: its build there is not
# verified (threads, SIMD detection).
set(_dataset_parquet_default OFF)
if(EXISTS "${SCORE_ROOT_SOURCE_DIR}/3rdparty/carquet/include/carquet/carquet.h" AND NOT EMSCRIPTEN)
  set(_dataset_parquet_default ON)
endif()
option(SCORE_DATASET_PARQUET "Read Parquet files in the Dataset process" ${_dataset_parquet_default})
if(SCORE_DATASET_PARQUET)
  include("${SCORE_ROOT_SOURCE_DIR}/3rdparty/carquet.cmake")
  if(NOT TARGET carquet)
    message(WARNING "SCORE_DATASET_PARQUET: carquet cannot be built, Parquet files will not be read")
    set(SCORE_DATASET_PARQUET OFF)
  endif()
endif()
if(SCORE_DATASET_PARQUET)
  list(APPEND HDRS
    "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Readers/ParquetReader.hpp")
  list(APPEND SRCS
    "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Readers/ParquetReader.cpp")
endif()

# The GPU outlets (a buffer, a geometry): with the gfx plug-in only. Without
# it the options are kept in the document, and there are no such outlets.
set(SCORE_DATASET_GPU OFF)
if(TARGET score_plugin_gfx)
  set(SCORE_DATASET_GPU ON)
  list(APPEND HDRS
    "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/GpuNode.hpp")
  list(APPEND SRCS
    "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/GpuNode.cpp")
endif()

add_library(${PROJECT_NAME} ${SRCS} ${HDRS})

if(SCORE_DATASET_GPU)
  target_link_libraries(${PROJECT_NAME} PUBLIC score_plugin_gfx)
  target_compile_definitions(${PROJECT_NAME} PUBLIC SCORE_DATASET_GPU=1)
endif()

if(SCORE_DATASET_ARROW)
  target_link_libraries(${PROJECT_NAME} PRIVATE score_nanoarrow)
  target_compile_definitions(${PROJECT_NAME} PUBLIC SCORE_DATASET_ARROW=1)
endif()
if(SCORE_DATASET_PARQUET)
  target_link_libraries(${PROJECT_NAME} PRIVATE carquet)
  target_compile_definitions(${PROJECT_NAME} PUBLIC SCORE_DATASET_PARQUET=1)
endif()

score_generate_command_list_file(${PROJECT_NAME} "${HDRS}")

target_link_libraries(${PROJECT_NAME}
  PUBLIC ${QT_PREFIX}::Core ${QT_PREFIX}::Widgets
         score_lib_base score_lib_state score_lib_process score_plugin_curve
         score_plugin_automation score_plugin_scenario
)

# nanoarrow and carquet link score's static zstd: its symbols stay in the
# plug-in. Exported, they would be one of two copies in the process, with
# threedim's libspz (an ODR violation that ASan reports).
if(NOT APPLE AND NOT WIN32 AND NOT EMSCRIPTEN)
  target_link_options(${PROJECT_NAME} PRIVATE "LINKER:--exclude-libs,libzstd.a")
endif()

setup_score_plugin(${PROJECT_NAME})

# score_add_test does not exist in a deployment build.
if(SCORE_TESTING AND COMMAND score_add_test)
  # The readers on files the test writes: CSV dialects, JSON shapes, NPY
  # headers, time units, malformed and truncated input.
  score_add_test(score_plugin_dataset_reader_test
    SOURCES tests/ReaderTest.cpp
    PLUGINS score_plugin_dataset)

  # The unit texts of files mapped to ossia units, or kept as text; the
  # columns whose names go together grouped as one vector.
  score_add_test(score_plugin_dataset_units_test
    SOURCES tests/UnitsTest.cpp tests/GroupsTest.cpp
    PLUGINS score_plugin_dataset)

  # The columns as GPU data: fields of columns in any order, laid out as
  # std430, std140, tight or a stride of one's own, a binding per field, in
  # floats, halves, bytes or integers; vertices, missing values, and what a
  # trail or a window draws as it plays.
  score_add_test(score_plugin_dataset_gpu_pack_test
    SOURCES tests/GpuPackTest.cpp
    PLUGINS score_plugin_dataset)

  if(SCORE_DATASET_GPU)
    # The GPU outlets: their commands and cables, saved and loaded; their
    # editor; the payloads packed on a worker and packed again only for
    # what changed, a streamed table around the playhead; the GPU node
    # registered with the outlets while playing.
    score_add_test(score_plugin_dataset_gpu_outlets_test
      APP
      SOURCES tests/GpuOutputsTest.cpp
      PLUGINS score_plugin_dataset score_plugin_gfx score_plugin_engine
              score_plugin_scenario score_lib_process)
    target_include_directories(score_plugin_dataset_gpu_outlets_test PRIVATE
      "${SCORE_ROOT_SOURCE_DIR}/tests/fixtures")

    # The GPU node in a render graph on each RHI backend: the bytes a
    # consumer reads back, one upload per payload, the range drawn moving
    # with the playhead; a point cloud drawn by a raster pipeline, checked
    # pixel by pixel; a buffer from the row playing as a document plays.
    score_add_test(score_plugin_dataset_gpu_render_test
      GUI
      SOURCES tests/GpuRenderTest.cpp
      PLUGINS score_plugin_dataset score_plugin_gfx score_plugin_engine
              score_plugin_scenario score_lib_process)
    target_link_libraries(score_plugin_dataset_gpu_render_test PRIVATE
      ${QT_PREFIX}::Gui)
    target_include_directories(score_plugin_dataset_gpu_render_test PRIVATE
      "${SCORE_ROOT_SOURCE_DIR}/tests/fixtures")
    target_compile_definitions(score_plugin_dataset_gpu_render_test PRIVATE
      DATASET_GPU_SHADERS="${CMAKE_CURRENT_SOURCE_DIR}/tests/data/gpu")
    if(TEST score_plugin_dataset_gpu_render_test)
      set_property(TEST score_plugin_dataset_gpu_render_test APPEND PROPERTY LABELS gpu)
    endif()
  endif()

  # The Feather and Parquet readers on files of every codec written by pyarrow
  # and polars, and on damaged copies of them.
  # The table code built again with -ffast-math into the test, which calls it
  # directly: missing cells must stay NaN where the optimizer assumes there is
  # none. Dynamic builds only: in a static one the plug-in's copy of these
  # sources would be linked too.
  if(SCORE_DYNAMIC_PLUGINS AND NOT WIN32
     AND CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    score_add_test(score_plugin_dataset_fastmath_test
      SOURCES
        tests/FastMathTest.cpp
        Dataset/Table.cpp
        Dataset/Playback.cpp
        Dataset/TableEdit.cpp
      PLUGINS score_plugin_dataset)
    # Neither the optimization level nor the math flags match the test PCH.
    set_property(TARGET score_plugin_dataset_fastmath_test PROPERTY DISABLE_PRECOMPILE_HEADERS ON)
    target_compile_options(score_plugin_dataset_fastmath_test PRIVATE
      -O2 -ffast-math)
  endif()

  score_add_test(score_plugin_dataset_columnar_test
    SOURCES tests/ColumnarReaderTest.cpp
    PLUGINS score_plugin_dataset)
  target_compile_definitions(score_plugin_dataset_columnar_test PRIVATE
    DATASET_COLUMNAR_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/data/columnar")

  # The process saved and loaded in a document, JSON and binary, with the
  # table referenced or embedded.
  score_add_test(score_plugin_dataset_model_test
    APP
    SOURCES tests/ModelSerializationTest.cpp
    PLUGINS score_plugin_dataset score_lib_process)
  target_include_directories(score_plugin_dataset_model_test PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/tests/fixtures")

  # Timing, interpolation and missing values as functions, then the node
  # run on hand-made ticks: where each row lands in the buffer.
  score_add_test(score_plugin_dataset_playback_test
    SOURCES tests/PlaybackTest.cpp
    PLUGINS score_plugin_dataset)
  target_include_directories(score_plugin_dataset_playback_test PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/tests/unit")

  # The executor in a playing document: its node is rebuilt with the
  # outlets and the table, registered port for port, and reports the row.
  score_add_test(score_plugin_dataset_executor_test
    APP
    SOURCES tests/ExecutorTest.cpp
    PLUGINS score_plugin_dataset score_plugin_engine score_plugin_scenario
            score_lib_process)
  target_include_directories(score_plugin_dataset_executor_test PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/tests/fixtures")

  # A referenced file in the project file operations: missing-file scan,
  # relink and consolidation, which point the process at the file again.
  score_add_test(score_plugin_dataset_files_test
    APP
    SOURCES tests/ProjectFilesTest.cpp
    PLUGINS score_plugin_dataset score_plugin_scenario score_lib_process)
  target_include_directories(score_plugin_dataset_files_test PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/tests/fixtures")

  # A data file dropped on the timeline, with the import dialog answered or
  # not shown: one Dataset reading it as the dialog said, or nothing.
  score_add_test(score_plugin_dataset_drop_test
    APP
    SOURCES tests/DropTest.cpp
    PLUGINS score_plugin_dataset score_plugin_scenario score_lib_process)
  target_include_directories(score_plugin_dataset_drop_test PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/tests/fixtures")
  target_compile_definitions(score_plugin_dataset_drop_test PRIVATE
    DATASET_COLUMNAR_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/data/columnar")

  # A .txt dropped in the scenario through the view: measurements a Dataset
  # at once, delimiter detected; drum patterns a Pattern or a Dataset, as
  # chosen in the menu of the drop.
  if(TARGET score_plugin_midi)
    score_add_test(score_plugin_dataset_text_drop_test
      GUI
      SOURCES tests/TextDropTest.cpp
      PLUGINS score_plugin_dataset score_plugin_scenario score_plugin_midi
              score_plugin_automation score_lib_process)
    target_include_directories(score_plugin_dataset_text_drop_test PRIVATE
      "${SCORE_ROOT_SOURCE_DIR}/tests/fixtures")
  endif()

  # The outlets of a dropped Dataset, and one added from its editor, each
  # taking the mouse in the timeline and in a node, clear of the node's
  # resize corner.
  score_add_test(score_plugin_dataset_port_layout_test
    GUI
    SOURCES tests/PortLayoutTest.cpp
    PLUGINS score_plugin_dataset score_plugin_scenario score_lib_process)
  target_include_directories(score_plugin_dataset_port_layout_test PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/tests/fixtures")

  # A data file dragged onto the node of a Dataset: its new source in one
  # undo step, a file no reader takes refused, the dialog when the probe
  # cannot decide.
  score_add_test(score_plugin_dataset_node_drop_test
    GUI
    SOURCES tests/NodeDropTest.cpp
    PLUGINS score_plugin_dataset score_plugin_scenario score_lib_process)
  target_include_directories(score_plugin_dataset_node_drop_test PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/tests/fixtures")

  # The import dialog on screen: its widgets driven as a user does, its
  # width on files of long names, the drop it makes.
  score_add_test(score_plugin_dataset_import_dialog_test
    GUI
    SOURCES tests/ImportDialogTest.cpp
    PLUGINS score_plugin_dataset score_plugin_scenario score_lib_process)
  target_include_directories(score_plugin_dataset_import_dialog_test PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/tests/fixtures")

  # The three readings of a table painted offscreen: Curves with its lanes,
  # labels, runs and gaps, Strip against the node's output, Rows following
  # the rows played; a million rows in each.
  score_add_test(score_plugin_dataset_view_test
    APP
    SOURCES tests/DataViewTest.cpp
    PLUGINS score_plugin_dataset score_lib_process)
  target_include_directories(score_plugin_dataset_view_test PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/tests/fixtures")
  # The layer painted as the timeline's OpenGL viewport paints it
  target_link_libraries(score_plugin_dataset_view_test PRIVATE ${QT_PREFIX}::OpenGL)

  # The node in the nodal view: an outlet at the middle of each lane, the Row
  # and Flags outlets under them.
  score_add_test(score_plugin_dataset_node_outlets_test
    GUI
    SOURCES tests/NodeOutletsTest.cpp
    PLUGINS score_plugin_dataset score_plugin_scenario score_lib_process)
  target_include_directories(score_plugin_dataset_node_outlets_test PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/tests/fixtures")

  # The layer painted offscreen: a lane per column, the envelope of a
  # million rows within a frame, the states drawn instead of the data, and
  # no playhead of its own while it plays.
  score_add_test(score_plugin_dataset_layer_test
    APP
    SOURCES tests/LayerTest.cpp
    PLUGINS score_plugin_dataset score_plugin_engine score_plugin_scenario
            score_lib_process)
  target_include_directories(score_plugin_dataset_layer_test PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/tests/fixtures")

  # The cells of Rows edited in the timeline through the main window: in
  # place, Tab and Enter, a block pasted, filled down, deleted, one undo step
  # each copying only the columns touched; a referenced table embedded
  # first, a streamed one refused; Delete on a cell does not remove the
  # process; the table stays put while cells are selected.
  score_add_test(score_plugin_dataset_layer_edit_test
    GUI
    SOURCES tests/LayerEditTest.cpp
    PLUGINS score_plugin_dataset score_plugin_scenario score_lib_process)
  target_include_directories(score_plugin_dataset_layer_edit_test PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/tests/fixtures")

  # The settings, tabs of the editor: each edit one undo step, and the
  # outlets rebuilt by a change of columns keep the cables of the columns
  # that stay, also when the file read again moves them; the inspector shows
  # the ports only.
  score_add_test(score_plugin_dataset_settings_test
    APP
    SOURCES tests/SettingsTest.cpp
    PLUGINS score_plugin_dataset score_plugin_scenario score_lib_process)
  target_include_directories(score_plugin_dataset_settings_test PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/tests/fixtures")

  # A document whose Dataset changed files, restored after a crash: the steps
  # replayed give the outlets and cables they made, before any read ends.
  score_add_test(score_plugin_dataset_restore_test
    APP
    SOURCES tests/RestoreTest.cpp
    PLUGINS score_plugin_dataset score_plugin_scenario score_lib_process)
  target_include_directories(score_plugin_dataset_restore_test PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/tests/fixtures")

  # The columns made automations in the interval of the process: where the
  # rows are in time, the range of the values, one undo step.
  score_add_test(score_plugin_dataset_automation_test
    APP
    SOURCES tests/ConvertToAutomationsTest.cpp
    PLUGINS score_plugin_dataset score_plugin_automation score_plugin_curve
            score_plugin_scenario score_lib_process)
  target_include_directories(score_plugin_dataset_automation_test PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/tests/fixtures")

  # Files larger than the memory budget: indexed, then played from the file
  # by chunks, through the node, at the pace of an audio buffer. Large CSV
  # and Parquet files are written in the build tree and removed after.
  score_add_test(score_plugin_dataset_stream_test
    APP
    SOURCES tests/StreamTest.cpp
    PLUGINS score_plugin_dataset score_plugin_engine score_plugin_scenario
            score_lib_process)
  target_include_directories(score_plugin_dataset_stream_test PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/tests/fixtures"
    "${SCORE_ROOT_SOURCE_DIR}/tests/unit")
  target_compile_definitions(score_plugin_dataset_stream_test PRIVATE
    DATASET_STREAM_SCRATCH="${CMAKE_CURRENT_BINARY_DIR}")
  if(SCORE_DATASET_PARQUET)
    target_link_libraries(score_plugin_dataset_stream_test PRIVATE carquet)
  endif()
  if(SCORE_DATASET_ARROW)
    # nanoarrow's IPC writer, for the files read back
    set(_na_writer "${SCORE_ROOT_SOURCE_DIR}/3rdparty/nanoarrow/src/nanoarrow/ipc/writer.c")
    target_sources(score_plugin_dataset_stream_test PRIVATE "${_na_writer}")
    set_source_files_properties("${_na_writer}" PROPERTIES
      SKIP_UNITY_BUILD_INCLUSION ON
      SKIP_PRECOMPILE_HEADERS ON
      COMPILE_OPTIONS "$<$<NOT:$<C_COMPILER_ID:MSVC>>:-w>")
    target_include_directories(score_plugin_dataset_stream_test PRIVATE
      "${SCORE_ROOT_SOURCE_DIR}/3rdparty/nanoarrow/thirdparty/flatcc/include")
    target_link_libraries(score_plugin_dataset_stream_test PRIVATE score_nanoarrow)
    target_compile_definitions(score_plugin_dataset_stream_test PRIVATE
      DATASET_COLUMNAR_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/tests/data/columnar")
  endif()
  if(TEST score_plugin_dataset_stream_test)
    set_tests_properties(score_plugin_dataset_stream_test PROPERTIES TIMEOUT 600)
  endif()

  # The editor offscreen: the grid read from the table, the filter, the
  # range chosen on the view, the column card, the reading and the columns
  # chosen in the toolbar, cells edited, each one undo step; its parts
  # stacked when it is narrow.
  score_add_test(score_plugin_dataset_editor_test
    APP
    SOURCES tests/EditorTest.cpp
    PLUGINS score_plugin_dataset score_plugin_scenario score_lib_process)
  target_include_directories(score_plugin_dataset_editor_test PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/tests/fixtures")

  # Every file of a folder of real data files, SCORE_DATASET_SAMPLES, through
  # the readers and the application's real paths: skipped when it is unset.
  # A folder of 41 files (700 MB) takes about three hours in a debug
  # build, most of it for the NYC taxi files.
  score_add_test(score_plugin_dataset_samples_test
    GUI
    SOURCES tests/SamplesTest.cpp
    PLUGINS score_plugin_dataset score_plugin_engine score_plugin_scenario
            score_lib_process)
  target_include_directories(score_plugin_dataset_samples_test PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/tests/fixtures")
  if(TEST score_plugin_dataset_samples_test)
    set_tests_properties(score_plugin_dataset_samples_test PROPERTIES TIMEOUT 14400)
  endif()

  # The editor as the process's UI, in every placement, goes with its
  # process: removed, undone, or with the document. The Pattern sequencer's
  # editor, placed the same way, too.
  if(TARGET score_plugin_midi)
    score_add_test(score_plugin_dataset_external_ui_test
      GUI
      SOURCES tests/ExternalUITest.cpp
      PLUGINS score_plugin_dataset score_plugin_midi score_plugin_scenario
              score_lib_process)
    target_include_directories(score_plugin_dataset_external_ui_test PRIVATE
      "${SCORE_ROOT_SOURCE_DIR}/tests/fixtures")
  endif()
endif()
