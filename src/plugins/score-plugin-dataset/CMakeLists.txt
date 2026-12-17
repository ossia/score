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
  "${CMAKE_CURRENT_SOURCE_DIR}/Dataset/Model.cpp"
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
         score_lib_base score_lib_state score_lib_process score_plugin_scenario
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
endif()
