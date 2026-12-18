project(score_plugin_dataset LANGUAGES CXX)

score_common_setup()

find_package(${QT_VERSION} REQUIRED COMPONENTS Core Widgets)

set(HDRS
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Table.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Reader.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Readers/MappedFile.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Readers/CSVReader.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Readers/JSONDataReader.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Readers/NPYReader.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Commands/CommandFactory.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Commands/Commands.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Metadata.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Model.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/PlaybackTypes.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Playback.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Node.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Executor.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/ImportDialog.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/DropHandler.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Plot.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/LayerView.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/LayerFactory.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/TableEdit.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Editor.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/LayerPresenter.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Inspector.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/ConvertToAutomations.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Serialization.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Settings/Model.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Settings/View.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Settings/Presenter.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Settings/Factory.hpp"

  "${CMAKE_CURRENT_SOURCE_DIR}/score_plugin_dataset.hpp"
)

set(SRCS
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Table.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Reader.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Readers/CSVReader.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Readers/JSONDataReader.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Readers/NPYReader.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Commands/CommandFactory.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Commands/Commands.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Model.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Playback.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Node.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Executor.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/ImportDialog.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/DropHandler.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Plot.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/LayerView.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/LayerFactory.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/TableEdit.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Editor.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/LayerPresenter.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Inspector.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/ConvertToAutomations.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Serialization.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Settings/Model.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Settings/View.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Settings/Presenter.cpp"

  "${CMAKE_CURRENT_SOURCE_DIR}/score_plugin_dataset.cpp"
)

add_library(${PROJECT_NAME} ${SRCS} ${HDRS})

score_generate_command_list_file(${PROJECT_NAME} "${HDRS}")

target_link_libraries(${PROJECT_NAME}
  PUBLIC ${QT_PREFIX}::Core ${QT_PREFIX}::Widgets
         score_lib_base score_lib_state score_lib_process score_plugin_curve
         score_plugin_automation score_plugin_scenario
)

setup_score_plugin(${PROJECT_NAME})

# score_add_test does not exist in a deployment build.
if(SCORE_TESTING AND COMMAND score_add_test)
  # The readers on files the test writes: CSV dialects, JSON shapes, NPY
  # headers, time units, malformed and truncated input.
  score_add_test(score_plugin_dataset_reader_test
    SOURCES tests/ReaderTest.cpp
    PLUGINS score_plugin_dataset)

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

  # A data file dragged onto the node of a Dataset: its new source in one
  # undo step, a file no reader takes refused, the dialog when the probe
  # cannot decide.
  score_add_test(score_plugin_dataset_node_drop_test
    GUI
    SOURCES tests/NodeDropTest.cpp
    PLUGINS score_plugin_dataset score_plugin_scenario score_lib_process)
  target_include_directories(score_plugin_dataset_node_drop_test PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/tests/fixtures")

  # The layer painted offscreen: a lane per column, the envelope of a
  # million rows within a frame, the states drawn instead of the data, the
  # playhead of a loop where the executor says it plays.
  score_add_test(score_plugin_dataset_layer_test
    APP
    SOURCES tests/LayerTest.cpp
    PLUGINS score_plugin_dataset score_plugin_engine score_plugin_scenario
            score_lib_process)
  target_include_directories(score_plugin_dataset_layer_test PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/tests/fixtures")

  # The inspector's edits as commands: one undo step each, and the outlets
  # rebuilt by a change of columns keep the cables of the columns that stay,
  # also when the file read again moves them.
  score_add_test(score_plugin_dataset_inspector_test
    APP
    SOURCES tests/InspectorTest.cpp
    PLUGINS score_plugin_dataset score_plugin_scenario score_lib_process)
  target_include_directories(score_plugin_dataset_inspector_test PRIVATE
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

  # The editor offscreen: the grid read from the table, the filter, the
  # range chosen on the plot and cells edited, each one undo step.
  score_add_test(score_plugin_dataset_editor_test
    APP
    SOURCES tests/EditorTest.cpp
    PLUGINS score_plugin_dataset score_plugin_scenario score_lib_process)
  target_include_directories(score_plugin_dataset_editor_test PRIVATE
    "${SCORE_ROOT_SOURCE_DIR}/tests/fixtures")
endif()
