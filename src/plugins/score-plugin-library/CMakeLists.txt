project(score_plugin_library LANGUAGES CXX)

score_common_setup()

# Packages
find_package(${QT_VERSION} REQUIRED COMPONENTS Core Widgets Network Concurrent)
find_package(LibArchive QUIET)
find_package(OpenSSL 1.1.1 QUIET COMPONENTS Crypto)
set(SCORE_CATALOG_PUBLIC_KEYS "" CACHE STRING "Trusted catalog Ed25519 public keys (comma-separated lowercase hex)")
set(SCORE_CATALOG_HTTPS_BASE "" CACHE STRING "Distributor catalog origin (HTTPS directory ending in /)")

set(HDRS
    "${CMAKE_CURRENT_SOURCE_DIR}/score_plugin_library.hpp"

    "${CMAKE_CURRENT_SOURCE_DIR}/Library/Panel/LibraryPanelDelegate.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/Panel/LibraryPanelFactory.hpp"

    "${CMAKE_CURRENT_SOURCE_DIR}/Library/ContentSource.hpp"
    Library/ArtworkBookmarks.hpp
    Library/Catalog/ModelCatalog.hpp
    Library/Catalog/ModelBrowser.hpp
    Library/Catalog/ModelStore.hpp
    Library/Catalog/Release.hpp
    Library/DiscoverNavigation.hpp
    Library/ExternalSettings.hpp
    Library/ExternalSettingsFactory.hpp
    Library/MediaCredit.hpp
    Library/Met/Source.hpp
    Library/Met/Collection.hpp
    Library/Objaverse/Catalog.hpp
    Library/Objaverse/Source.hpp
    Library/Photos/Catalog.hpp
    Library/Photos/Source.hpp
    Library/Photos/Store.hpp
    Library/PortableMedia.hpp
    Library/Preview/LocalPreview.hpp
    Library/Preview/Scene.hpp
    Library/Preview/TimeMedia.hpp
    Library/ToxSam/Catalog.hpp
    Library/ToxSam/Source.hpp
    Library/ProcessSearch.hpp
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/SaveMediaCredits.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/DiscoverAsset.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/DiscoverImport.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/DiscoverWidget.hpp"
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

    "${CMAKE_CURRENT_SOURCE_DIR}/Library/ContentSource.cpp"
    Library/ArtworkBookmarks.cpp
    Library/Catalog/ModelCatalog.cpp
    Library/Catalog/ModelBrowser.cpp
    Library/Catalog/ModelStore.cpp
    Library/Catalog/Release.cpp
    Library/DiscoverNavigation.cpp
    Library/ExternalSettings.cpp
    Library/Met/Source.cpp
    Library/Met/Collection.cpp
    Library/Objaverse/Catalog.cpp
    Library/Objaverse/Source.cpp
    Library/Photos/Catalog.cpp
    Library/Photos/Source.cpp
    Library/Photos/Store.cpp
    Library/PortableMedia.cpp
    Library/Preview/LocalPreview.cpp
    Library/Preview/Scene.cpp
    Library/Preview/TimeMedia.cpp
    Library/ToxSam/Catalog.cpp
    Library/ToxSam/Source.cpp
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/DiscoverImport.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/DiscoverWidget.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/ProjectMediaCredits.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Library/SaveMediaCredits.cpp"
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
qt_add_resources(_objaverse_catalog Library/Objaverse/objaverse.qrc)
target_sources(${PROJECT_NAME} PRIVATE ${_objaverse_catalog})
qt_add_resources(${PROJECT_NAME} "discover_model_catalog"
  PREFIX "/discover"
  BASE "${CMAKE_CURRENT_SOURCE_DIR}/Library/Catalog"
  FILES "${CMAKE_CURRENT_SOURCE_DIR}/Library/Catalog/model-zoo.json")
if(TARGET LibArchive::LibArchive)
  target_link_libraries(${PROJECT_NAME} PRIVATE LibArchive::LibArchive)
  target_compile_definitions(${PROJECT_NAME} PRIVATE SCORE_MODEL_STORE_LIBARCHIVE=1)
endif()
if(TARGET avformat AND TARGET avcodec AND TARGET avutil AND TARGET swscale)
  target_link_libraries(${PROJECT_NAME} PRIVATE avformat avcodec avutil swscale)
  target_compile_definitions(${PROJECT_NAME} PRIVATE SCORE_DISCOVER_FFMPEG=1)
endif()
if(TARGET OpenSSL::Crypto)
  target_link_libraries(${PROJECT_NAME} PRIVATE OpenSSL::Crypto)
  target_compile_definitions(${PROJECT_NAME} PRIVATE SCORE_CATALOG_OPENSSL=1)
endif()
if(SCORE_CATALOG_PUBLIC_KEYS OR SCORE_CATALOG_HTTPS_BASE)
  if(NOT TARGET OpenSSL::Crypto OR NOT SCORE_CATALOG_PUBLIC_KEYS MATCHES "^[0-9a-f]+(,[0-9a-f]+)*$" OR NOT SCORE_CATALOG_HTTPS_BASE MATCHES "^https://[a-zA-Z0-9.:-]+/([a-zA-Z0-9._~%-]+/)*$")
    message(FATAL_ERROR "Catalog updates require OpenSSL, pinned Ed25519 keys, and an HTTPS base directory")
  endif()
  string(REPLACE "," ";" _catalog_keys "${SCORE_CATALOG_PUBLIC_KEYS}")
  foreach(_key IN LISTS _catalog_keys)
    string(LENGTH "${_key}" _length)
    if(NOT _length EQUAL 64)
      message(FATAL_ERROR "Catalog Ed25519 keys must contain 64 lowercase hexadecimal digits")
    endif()
  endforeach()
  target_compile_definitions(${PROJECT_NAME} PRIVATE
    SCORE_CATALOG_PUBLIC_KEYS="${SCORE_CATALOG_PUBLIC_KEYS}"
    SCORE_CATALOG_HTTPS_BASE="${SCORE_CATALOG_HTTPS_BASE}")
endif()

target_link_libraries(score_plugin_library
  PRIVATE
      ${QT_PREFIX}::Network ${QT_PREFIX}::Concurrent
  PUBLIC
      ${QT_PREFIX}::Core ${QT_PREFIX}::Widgets
      score_lib_base score_lib_process)

setup_score_plugin(score_plugin_library)
