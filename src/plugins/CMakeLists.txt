enable_testing()

if("score-plugin-media" IN_LIST SCORE_PLUGINS_TO_BUILD OR "score-plugin-library" IN_LIST SCORE_PLUGINS_TO_BUILD)
  find_package(FFmpeg COMPONENTS AVCODEC AVFORMAT AVDEVICE AVUTIL SWRESAMPLE SWSCALE)
endif()

# SCORE_PLUGINS_TO_BUILD is defined in the configuration.
foreach(plugin ${SCORE_PLUGINS_TO_BUILD})
  message(" -- score: configuring ${plugin}")
  add_subdirectory(${plugin})
endforeach()
