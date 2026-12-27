project(score_plugin_js LANGUAGES CXX)

if(NOT TARGET score_plugin_engine)
    return()
endif()

if(SCORE_FAST_DEV_BUILD)
  return()
endif()

score_common_setup()

# Packages
find_package(${QT_VERSION} OPTIONAL_COMPONENTS Qml QmlIntegration Quick)
if(NOT TARGET ${QT_PREFIX}::Qml)
  return()
endif()

# Files & main target
set(HDRS
  "${CMAKE_CURRENT_SOURCE_DIR}/score_plugin_js.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/Commands/EditScript.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/Commands/ScriptCommand.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/Commands/ScriptMacro.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/Commands/JSCommandFactory.hpp"

  "${CMAKE_CURRENT_SOURCE_DIR}/JS/Executor/Component.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/Executor/ControlWrites.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/Executor/ExecTree.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/Executor/ExecTreeBuilder.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/Executor/ExecutionHelpers.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/Executor/CPUNode.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/Executor/GPUNode.hpp"

  "${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/AddressItem.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/DeviceContext.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/ScriptableNames.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/DeviceEnumerator.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/EditContext.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/ExecutionEditor.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/Handle.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/Observer.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/ParseDuration.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/LauncherClipSettings.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/ParseOptions.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/ParseQuantization.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/ParseTrigger.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/QmlObjects.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/QmlRhiObjects.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/ValueTypes.Qt6.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/Metatypes.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/ObserverItem.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/ObjectListModel.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/PortSource.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/PortSink.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/QmlProcess.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/TextureSource.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/Utils.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/ValueWriteBack.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/ViewContext.hpp"

  "${CMAKE_CURRENT_SOURCE_DIR}/JS/ApplicationPlugin.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/DocumentPlugin.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/ConsolePanel.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/DropHandler.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/JSProcessFactory.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/JSProcessMetadata.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/JSProcessModel.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/LibraryHandler.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/JS/ThreadLocalQmlEngine.hpp"
)

set(SRCS
"${CMAKE_CURRENT_SOURCE_DIR}/JS/JSProcessModel.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/JSProcessModelSerialization.cpp"

"${CMAKE_CURRENT_SOURCE_DIR}/JS/Executor/Component.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/Executor/CPUNode.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/Executor/ControlWrites.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/Executor/ExecTree.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/Executor/ExecTreeBuilder.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/Executor/GPUNode.cpp"

"${CMAKE_CURRENT_SOURCE_DIR}/JS/Commands/JSCommandFactory.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/Commands/ScriptCommand.cpp"

"${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/AddressItem.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/DeviceContext.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/ScriptableNames.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/DeviceEnumerator.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/EditContext.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/EditContext.handles.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/EditContext.thread.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/Handle.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/Observer.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/ObserverItem.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/ObjectListModel.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/EditContext.curve.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/EditContext.device.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/EditContext.introspection.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/EditContext.macro.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/EditContext.metaobject.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/EditContext.ossia.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/EditContext.port.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/EditContext.scenario.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/EditContext.launch.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/EditContext.clips.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/EditContext.launcher.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/EditContext.scenes.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/EditContext.lanes.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/EditContext.ui.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/PortSource.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/PortSink.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/QmlObjects.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/QmlProcess.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/QmlRhiObjects.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/TextureSource.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/ValueTypes.Qt6.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/Utils.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/Qml/ViewContext.cpp"

"${CMAKE_CURRENT_SOURCE_DIR}/JS/ApplicationPlugin.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/DocumentPlugin.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/ConsolePanel.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/JS/ThreadLocalQmlEngine.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/score_plugin_js.cpp"
)

add_library(${PROJECT_NAME} ${SRCS} ${HDRS})
# TODO make this automatic in some way, and extend to other components
score_generate_command_list_file(${PROJECT_NAME} "${HDRS}")

target_include_directories(${PROJECT_NAME} PUBLIC ${${QT_PREFIX}Qml_PRIVATE_INCLUDE_DIRS})

target_link_libraries(${PROJECT_NAME} PUBLIC
                     ${QT_PREFIX}::Core ${QT_PREFIX}::Widgets ${QT_PREFIX}::Qml ${QT_PREFIX}::QmlPrivate
                     score_lib_base score_plugin_engine score_lib_process score_lib_inspector score_lib_device
                     score_plugin_deviceexplorer score_plugin_protocols
                     )

if(TARGET score_plugin_media)
  target_link_libraries(${PROJECT_NAME} PUBLIC score_plugin_media)
endif()
if(TARGET score_plugin_clips)
  target_link_libraries(${PROJECT_NAME} PUBLIC score_plugin_clips)
  target_compile_definitions(${PROJECT_NAME} PRIVATE SCORE_JS_HAS_CLIPS)
endif()
if(TARGET score_plugin_packagemanager)
  target_link_libraries(${PROJECT_NAME} PUBLIC score_plugin_packagemanager)
endif()
# These are configured after this plug-in: test for them at generation time.
target_link_libraries(${PROJECT_NAME} PUBLIC
  $<TARGET_NAME_IF_EXISTS:score_plugin_nodal>
  $<TARGET_NAME_IF_EXISTS:score_plugin_spline>
  $<TARGET_NAME_IF_EXISTS:score_plugin_spline3d>)

set_target_properties(${PROJECT_NAME} PROPERTIES AUTOMOC 1)
if(TARGET "${QT_PREFIX}::Quick")
    target_link_libraries(${PROJECT_NAME} PUBLIC ${QT_PREFIX}::Quick)
    target_sources(${PROJECT_NAME} PRIVATE
      JS/Qml/ImportedUi.hpp JS/Qml/ImportedUi.cpp)
    target_compile_definitions(${PROJECT_NAME} PRIVATE SCORE_HAS_IMPORTED_UI)
    # QQuickRhiItem (JS/Qml/QmlRhiObjects.hpp) is Qt 6.7+.
    if(TARGET score_plugin_gfx AND ${Qt6_VERSION} VERSION_GREATER_EQUAL 6.7.0)
      target_link_libraries(${PROJECT_NAME} PUBLIC ${QT_PREFIX}::QuickPrivate score_plugin_gfx)
      # PUBLIC: the flag gates class definitions in JS/Qml/QmlObjects.hpp, so
      # anything including that header has to agree with the plugin about it.
      target_compile_definitions(${PROJECT_NAME} PUBLIC SCORE_HAS_GPU_JS)
      score_declare_feature(gpu_js)
    endif()
endif()

if(TARGET ${QT_PREFIX}::QmlIntegration)
  target_link_libraries(${PROJECT_NAME} PUBLIC ${QT_PREFIX}::QmlIntegration)
endif()

setup_score_plugin(${PROJECT_NAME})
