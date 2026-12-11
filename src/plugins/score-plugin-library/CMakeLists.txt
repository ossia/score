project(score_plugin_library LANGUAGES CXX)

score_common_setup()

# Packages
find_package(${QT_VERSION} REQUIRED COMPONENTS Core Widgets Network Concurrent)

set(HDRS
    "${CMAKE_CURRENT_SOURCE_DIR}/score_plugin_library.hpp"

    "${CMAKE_CURRENT_SOURCE_DIR}/Library/Panel/LibraryPanelDelegate.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/Panel/LibraryPanelFactory.hpp"

    Library/Preview/LocalPreview.hpp
    Library/Preview/Scene.hpp
    Library/Preview/TimeMedia.hpp
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/FileSystemModel.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/ItemModelFilterLineEdit.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/LibraryInterface.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/LibrarySettings.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/SupportPackages.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/LibraryWidget.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/PresetFile.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/PresetItemModel.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/PresetTreeView.hpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Library/PresetAudition.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/ProcessesItemModel.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/Snippet.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/ProcessTreeView.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/ProcessWidget.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/ProcessPicker.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/ProjectLibraryWidget.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/RecursiveFilterProxy.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/SystemLibraryWidget.hpp"

)
set(SRCS
    "${CMAKE_CURRENT_SOURCE_DIR}/score_plugin_library.cpp"

    "${CMAKE_CURRENT_SOURCE_DIR}/Library/Panel/LibraryPanelDelegate.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/Panel/LibraryPanelFactory.cpp"

    Library/Preview/LocalPreview.cpp
    Library/Preview/Scene.cpp
    Library/Preview/TimeMedia.cpp
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/LibraryInterface.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/LibrarySettings.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/SupportPackages.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/LibraryWidget.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/PresetItemModel.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Library/PresetTreeView.cpp"
"${CMAKE_CURRENT_SOURCE_DIR}/Library/PresetAudition.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/ProcessesItemModel.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/Snippet.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/ProcessTreeView.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/ProcessWidget.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/ProcessPicker.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/ProjectLibraryWidget.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/RecursiveFilterProxy.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/SystemLibraryWidget.cpp"

)

add_library(score_plugin_library ${SRCS} ${HDRS})
if(TARGET avformat AND TARGET avcodec AND TARGET avutil AND TARGET swscale)
  target_link_libraries(${PROJECT_NAME} PRIVATE avformat avcodec avutil swscale)
  target_compile_definitions(${PROJECT_NAME} PRIVATE SCORE_DISCOVER_FFMPEG=1)
endif()

target_link_libraries(score_plugin_library
  PRIVATE
      ${QT_PREFIX}::Network ${QT_PREFIX}::Concurrent
  PUBLIC
      ${QT_PREFIX}::Core ${QT_PREFIX}::Widgets
      score_lib_base score_lib_process)

setup_score_plugin(score_plugin_library)
