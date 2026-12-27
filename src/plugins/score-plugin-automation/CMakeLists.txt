project(score_plugin_automation LANGUAGES CXX)

score_common_setup()

# Packages
find_package(${QT_VERSION} REQUIRED COMPONENTS Core Widgets)

# Files & main target
set(HDRS
  "${CMAKE_CURRENT_SOURCE_DIR}/Automation/AutomationColors.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Automation/AutomationModel.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Automation/AutomationContextMenus.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Automation/AutomationPresenter.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Automation/AutomationProcessMetadata.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Automation/AutomationView.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Automation/AutomationThumbnail.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Automation/AutomationExecution.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Automation/ValueTakeDrop.hpp"

  "${CMAKE_CURRENT_SOURCE_DIR}/Color/GradientModel.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Color/GradientPresenter.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Color/GradientView.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Color/GradientMetadata.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Color/GradientExecution.hpp"

  "${CMAKE_CURRENT_SOURCE_DIR}/Messages/LaneTargets.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Messages/MessagesCommands.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Messages/MessagesDialog.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Messages/MessagesEdit.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Messages/MessagesExecution.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Messages/MessagesInspector.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Messages/MessagesMetadata.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Messages/MessagesModel.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Messages/MessagesPresenter.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Messages/MessagesThumbnail.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Messages/MessagesView.hpp"

  "${CMAKE_CURRENT_SOURCE_DIR}/Automation/Commands/AutomationCommandFactory.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Automation/Commands/ChangeAddress.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Automation/Commands/InitAutomation.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Automation/Commands/SetAutomationMax.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Automation/Inspector/AutomationInspectorFactory.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Automation/Inspector/AutomationInspectorWidget.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Automation/Inspector/AutomationStateInspectorFactory.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Automation/Inspector/AutomationStateInspector.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Automation/Inspector/CurvePointInspectorFactory.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Automation/Inspector/CurvePointInspectorWidget.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Automation/State/AutomationState.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Automation/LocalTree.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/score_plugin_automation.hpp"
)
set(SRCS
"${CMAKE_CURRENT_SOURCE_DIR}/Automation/AutomationThumbnail.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Automation/AutomationSerialization.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Automation/ValueTakeDrop.cpp"

"${CMAKE_CURRENT_SOURCE_DIR}/Automation/AutomationView.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Automation/AutomationModel.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Automation/AutomationExecution.cpp"

"${CMAKE_CURRENT_SOURCE_DIR}/Color/GradientModel.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Color/GradientPresenter.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Color/GradientView.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Color/GradientExecution.cpp"

"${CMAKE_CURRENT_SOURCE_DIR}/Messages/LaneTargets.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Messages/MessagesCommands.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Messages/MessagesDialog.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Messages/MessagesEdit.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Messages/MessagesExecution.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Messages/MessagesInspector.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Messages/MessagesModel.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Messages/MessagesPresenter.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Messages/MessagesThumbnail.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Messages/MessagesView.cpp"

"${CMAKE_CURRENT_SOURCE_DIR}/Automation/Commands/InitAutomation.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Automation/Commands/ChangeAddress.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Automation/Commands/AutomationCommandFactory.cpp"

"${CMAKE_CURRENT_SOURCE_DIR}/Automation/State/AutomationState.cpp"

"${CMAKE_CURRENT_SOURCE_DIR}/Automation/Inspector/AutomationStateInspector.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Automation/Inspector/AutomationStateInspectorFactory.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Automation/Inspector/AutomationInspectorWidget.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Automation/Inspector/CurvePointInspectorWidget.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Automation/Inspector/CurvePointInspectorFactory.cpp"

"${CMAKE_CURRENT_SOURCE_DIR}/Automation/AutomationColors.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/score_plugin_automation.cpp"
)

add_library(${PROJECT_NAME} ${SRCS} ${HDRS})

score_generate_command_list_file(${PROJECT_NAME} "${HDRS}")

target_link_libraries(${PROJECT_NAME}
  PUBLIC ${QT_PREFIX}::Core ${QT_PREFIX}::Widgets
            score_lib_base score_lib_device
            score_plugin_deviceexplorer score_lib_process
            score_lib_state score_plugin_curve score_lib_inspector
            )

setup_score_plugin(${PROJECT_NAME})
