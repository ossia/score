project(score_plugin_sync LANGUAGES CXX)

score_common_setup()

set(HDRS
  score_plugin_sync.hpp
  Sync/EndpointFactory.hpp
  Sync/BuiltinEndpoints.hpp
  Sync/SettingsWidget.hpp
  Sync/DocumentPlugin.hpp
  Sync/Commands.hpp
  Sync/Clock.hpp
  Sync/ProjectSettings.hpp
  Sync/HubAction.hpp
  Sync/TimelineSync/Metadata.hpp
  Sync/TimelineSync/Model.hpp
  Sync/TimelineSync/Factory.hpp
  Sync/TimelineSync/Executor.hpp
)
set(SRCS
  score_plugin_sync.cpp
  Sync/EndpointFactory.cpp
  Sync/BuiltinEndpoints.cpp
  Sync/SettingsWidget.cpp
  Sync/DocumentPlugin.cpp
  Sync/Clock.cpp
  Sync/ProjectSettings.cpp
  Sync/HubAction.cpp
  Sync/TimelineSync/Model.cpp
  Sync/TimelineSync/Executor.cpp
)

score_generate_command_list_file(${PROJECT_NAME} "${HDRS}")
if(OSSIA_ENABLE_LINK)
  list(APPEND HDRS Sync/Link/LinkDevice.hpp)
  list(APPEND SRCS Sync/Link/LinkDevice.cpp)
endif()

add_library(score_plugin_sync ${SRCS} ${HDRS})

target_link_libraries(score_plugin_sync
  PUBLIC
    ${QT_PREFIX}::Core ${QT_PREFIX}::Widgets
    score_lib_base score_lib_device score_lib_process score_lib_localtree
    score_plugin_deviceexplorer score_plugin_scenario score_plugin_engine
    score_plugin_audio score_plugin_library
    ossia)

if(OSSIA_ENABLE_JACK)
  target_link_libraries(score_plugin_sync PRIVATE $<BUILD_INTERFACE:jack::jack>)
endif()

setup_score_plugin(score_plugin_sync)
