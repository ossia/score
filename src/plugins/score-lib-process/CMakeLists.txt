project(score_lib_process LANGUAGES CXX)
score_common_setup()

# Packages
find_package(${QT_VERSION} REQUIRED COMPONENTS Core Widgets)

### Library ###
set(PROCESS_HDRS

"${CMAKE_CURRENT_SOURCE_DIR}/Process/Commands/ProcessCommandFactory.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/PreviewSettings.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Execution/PortTap.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Monitoring/EventRing.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Monitoring/Monitor.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Monitoring/MonitorLink.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Monitoring/ModeSwitch.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Monitoring/SampleRing.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Commands/EditPort.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Commands/SetControlValue.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Commands/Properties.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Commands/LoadPresetCommandFactory.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Commands/RelocateFile.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/ApplicationPlugin.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Instantiations.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/ExecutionFunctions.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/ExpandMode.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/ExternalFiles.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/FileOperation.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/MediaRange.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/MediaTrim.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/MediaTrimmer.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/MediaTrimDialog.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/MissingFiles.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/MissingFilesDialog.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/ProjectArchive.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/UnusedFiles.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/UnusedFilesDialog.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/FileReportView.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/ProjectConsolidation.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/ProjectConsolidationDialog.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/ProjectFilesApplicationPlugin.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Focus/FocusDispatcher.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/HeaderDelegate.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/LayerPresenter.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/LayerView.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/ProcessContext.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/ProcessFactory.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/GenericProcessFactory.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Process.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/ProcessFlags.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/ProcessComponent.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/ProcessMetadata.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/ProcessList.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/AddressAccessorEditWidget.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/AddressLineEdit.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/PortAddressComboBox.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/CableData.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/Port.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/Wavetable.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/PortSerialization.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/PrettyPortName.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/TimeSignature.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/MidiSysexArena.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/PortItem.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/PortContextMenu.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/ControlClipboard.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/LiveTake.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Execution/TapLink.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/TakeFiles.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/ValueTakeFile.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/TakeMidiFile.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/PortProbe.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/PortFactory.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/PortType.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/PortVisibility.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/Cable.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/AutoScrollableView.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/CableDragAutoScroller.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/CableItem.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/CableCopy.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/NodeItem.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/NodeItemGeometry.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/PortListWidget.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/ControlWidgets.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/StringListEditor.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/ControlWidgetDomains.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/WidgetInlets.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/MinMaxFloatPort.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/OfflineAction/OfflineAction.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Drop/ClipMetadata.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Drop/ProcessDropHandler.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Drop/TakeDrop.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/State/MessageNode.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/State/ProcessStateDataInterface.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Style/ScenarioStyle.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Style/Pixmaps.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/TimeValue.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/TimeValueSerialization.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/TypeConversion.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/ProcessMimeSerialization.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Tools/ToolPalette.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Tools/ProcessPanelGraphicsProxy.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Preset.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/PresetHelpers.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/PresetTree.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/ProcessState.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/ZoomHelper.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Layer/LayerContextMenu.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Commands/LoadPreset.hpp"

"${CMAKE_CURRENT_SOURCE_DIR}/Magnetism/MagnetismAdjuster.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Magnetism/MagneticInfo.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Actions/ProcessActions.hpp"

"${CMAKE_CURRENT_SOURCE_DIR}/Process/ExecutionContext.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/ExecutionSetup.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/ExecutionAction.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/ExecutionComponent.hpp"

"${CMAKE_CURRENT_SOURCE_DIR}/Process/Inspector/ProcessInspectorWidgetDelegateFactory.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Inspector/ProcessInspectorWidgetDelegate.hpp"

"${CMAKE_CURRENT_SOURCE_DIR}/Process/DocumentPlugin.hpp"

"${CMAKE_CURRENT_SOURCE_DIR}/Process/Automatable/AutomatableFactory.hpp"

"${CMAKE_CURRENT_SOURCE_DIR}/Process/Script/ScriptWidget.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Script/ScriptEditor.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/UIPlacement.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Script/EditorOverlay.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Script/ScriptTabBar.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Script/MultiScriptEditor.hpp"

"${CMAKE_CURRENT_SOURCE_DIR}/Effect/EffectFactory.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Effect/EffectLayer.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Effect/EffectPainting.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Effect/EffectLayout.hpp"

"${CMAKE_CURRENT_SOURCE_DIR}/Process/Execution/ProcessComponent.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Execution/TelemetryInterface.hpp"

"${CMAKE_CURRENT_SOURCE_DIR}/Control/Layout.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Control/DefaultEffectItem.hpp"

"${CMAKE_CURRENT_SOURCE_DIR}/LocalTree/ProcessComponent.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/LocalTree/ScriptableProcessComponent.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/LocalTree/ScriptableReference.hpp"

"${CMAKE_CURRENT_SOURCE_DIR}/RemoteControl/RemoteControlProvider.hpp"

"${CMAKE_CURRENT_SOURCE_DIR}/score_lib_process.hpp"
)
set(PROCESS_SRCS
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Commands/ProcessCommandFactory.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Commands/EditPort.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Commands/MoveNodes.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Commands/SetDuration.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/PreviewSettings.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Monitoring/MonitorLink.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Execution/PortTap.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/PortContextMenu.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/ControlClipboard.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/LiveTake.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Execution/TapLink.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/TakeFiles.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/ValueTakeFile.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/TakeMidiFile.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/PortProbe.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Commands/Properties.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Commands/SetControlValue.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Commands/LoadPresetCommandFactory.cpp"

"${CMAKE_CURRENT_SOURCE_DIR}/Process/ExternalFiles.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/FileOperation.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/MediaTrim.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/MediaTrimmer.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/MediaTrimDialog.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/MissingFiles.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/MissingFilesDialog.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/ProjectArchive.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/UnusedFiles.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/UnusedFilesDialog.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/FileReportView.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/ProjectConsolidation.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/ProjectConsolidationDialog.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/ProjectFilesApplicationPlugin.cpp"

"${CMAKE_CURRENT_SOURCE_DIR}/Process/Instantiations.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/ProcessModelSerialization.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/State/MessageNodeSerialization.cpp"

"${CMAKE_CURRENT_SOURCE_DIR}/Process/ApplicationPlugin.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/HeaderDelegate.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/ProcessFactory.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Process.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/LayerPresenter.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/LayerView.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/TimeValue.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Style/ScenarioStyle.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Style/Pixmaps.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/AddressAccessorEditWidget.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/PortAddressComboBox.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/Port.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/PortItem.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/PortVisibility.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/Cable.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/CableDragAutoScroller.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/CableItem.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/ControlWidgets.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/StringListEditor.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/NodeItem.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/PortListWidget.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/PortFactory.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/WidgetInlets.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Dataflow/MinMaxFloatPort.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Drop/ProcessDropHandler.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Layer/LayerContextMenu.cpp"

"${CMAKE_CURRENT_SOURCE_DIR}/Process/OfflineAction/OfflineAction.cpp"

"${CMAKE_CURRENT_SOURCE_DIR}/Process/Preset.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/PresetTree.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/ProcessState.cpp"

"${CMAKE_CURRENT_SOURCE_DIR}/Process/State/MessageNode.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/State/ProcessStateDataInterface.cpp"

"${CMAKE_CURRENT_SOURCE_DIR}/Process/Tools/ProcessPanelGraphicsProxy.cpp"

"${CMAKE_CURRENT_SOURCE_DIR}/Process/ExecutionSetup.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/ExecutionAction.cpp"

"${CMAKE_CURRENT_SOURCE_DIR}/Process/Inspector/ProcessInspectorWidgetDelegateFactory.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Inspector/ProcessInspectorWidgetDelegate.cpp"

"${CMAKE_CURRENT_SOURCE_DIR}/Process/Automatable/AutomatableFactory.cpp"

"${CMAKE_CURRENT_SOURCE_DIR}/Process/Script/ScriptEditor.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/UIPlacement.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Script/EditorOverlay.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Script/ScriptTabBar.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Script/ScriptWidget.cpp"

"${CMAKE_CURRENT_SOURCE_DIR}/Process/Execution/ProcessComponent.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Process/Execution/TelemetryInterface.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Effect/EffectFactory.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Effect/EffectLayer.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Magnetism/MagnetismAdjuster.cpp"

"${CMAKE_CURRENT_SOURCE_DIR}/Control/DefaultEffectItem.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Control/Layout.cpp"

"${CMAKE_CURRENT_SOURCE_DIR}/LocalTree/LTProcessComponent.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/LocalTree/ScriptableProcessComponent.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/LocalTree/ScriptableReference.cpp"

"${CMAKE_CURRENT_SOURCE_DIR}/RemoteControl/RemoteControlProvider.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/score_lib_process.cpp"
)

add_library(score_lib_process ${PROCESS_HDRS} ${PROCESS_SRCS})
target_compile_definitions(score_lib_process PUBLIC
    $<$<BOOL:${DEFINE_SCORE_SCENARIO_DEBUG_RECTS}>:SCORE_SCENARIO_DEBUG_RECTS>)

target_include_directories(score_lib_process PUBLIC ${${QT_PREFIX}Widgets_PRIVATE_INCLUDE_DIRS})

target_link_libraries(score_lib_process  PUBLIC
    ${QT_PREFIX}::Core ${QT_PREFIX}::Widgets ${QT_PREFIX}::WidgetsPrivate score_lib_base score_lib_state
    score_lib_inspector score_lib_device score_lib_localtree score_plugin_deviceexplorer)

score_generate_command_list_file(${PROJECT_NAME} "${PROCESS_HDRS}")
setup_score_plugin(score_lib_process)

# setup_score_tests(Tests)
