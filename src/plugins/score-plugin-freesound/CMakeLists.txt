project(score_plugin_freesound LANGUAGES CXX)

if(NOT TARGET score_plugin_library OR NOT TARGET score_plugin_media OR NOT TARGET avcodec)
  message(STATUS "score_plugin_freesound: skipped (requires score_plugin_library, score_plugin_media and FFmpeg)")
  return()
endif()
score_common_setup()
find_package(${QT_VERSION} REQUIRED COMPONENTS Widgets Network Concurrent)
find_package(Qt6Keychain CONFIG QUIET)
set(SCORE_FREESOUND_CLIENT_ID "" CACHE STRING "Registered Freesound public OAuth client ID (not a secret)")

add_library(${PROJECT_NAME}
  score_plugin_freesound.hpp score_plugin_freesound.cpp
  Freesound/Audition.hpp Freesound/Audition.cpp
  Freesound/Auth.hpp Freesound/Auth.cpp
  Freesound/Browser.hpp Freesound/Browser.cpp
  Freesound/ClientPreferences.hpp Freesound/ClientPreferences.cpp
  Freesound/Catalog.hpp Freesound/Catalog.cpp
  Freesound/Original.hpp Freesound/Original.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE score_plugin_library score_plugin_audio score_plugin_media
  ${QT_PREFIX}::Widgets ${QT_PREFIX}::Network ${QT_PREFIX}::Concurrent)
if(SCORE_FREESOUND_CLIENT_ID)
  if(NOT SCORE_FREESOUND_CLIENT_ID MATCHES "^[A-Za-z0-9_-]+$")
    message(FATAL_ERROR "Invalid Freesound public client ID")
  endif()
  target_compile_definitions(${PROJECT_NAME} PRIVATE SCORE_FREESOUND_CLIENT_ID="${SCORE_FREESOUND_CLIENT_ID}")
endif()
if(TARGET qt6keychain)
  target_link_libraries(${PROJECT_NAME} PRIVATE qt6keychain)
  target_compile_definitions(${PROJECT_NAME} PRIVATE FREESOUND_HAS_KEYCHAIN=1)
else()
  message(STATUS "score_plugin_freesound: Qt6Keychain not found, Freesound sign-in will not persist across sessions")
endif()
setup_score_plugin(${PROJECT_NAME})
