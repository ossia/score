# Tests for the process-library model population (staged subtree publish).
# APP tests: they need the full headless application so that the settings
# models and the process factories from every plugin are registered.
score_add_test(test_library_publish
  SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/ProcessLibraryPublishTest.cpp"
  APP
  PLUGINS score_plugin_library score_lib_process)
# The real-scan case exercises the dynamically loaded .dsp and .pat handlers.
# Do not link those optional runtimes into every model-only test build.
foreach(_handler score_plugin_faust score_plugin_midi)
  if(TARGET ${_handler})
    add_dependencies(test_library_publish ${_handler})
  endif()
endforeach()

# The library's presets and their files: one read per scan, renamed and deleted
# in the user library only. Sandboxed: it deletes files.
score_add_test(test_library_preset_files
  SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/LibraryPresetFilesTest.cpp"
  APP
  SANDBOXED
  PLUGINS score_plugin_library score_plugin_fx score_plugin_scenario score_lib_process)

# The library's presets of a process in folders: the model, its search, and the
# view keeping open folders and the current preset across changes.
score_add_test(test_library_preset_tree
  SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/LibraryPresetTreeTest.cpp"
  APP
  PLUGINS score_plugin_library score_lib_process)

# They change the library's root in the test profile they share: one at a time
foreach(_t test_library_publish test_library_preset_files test_library_preset_tree)
  if(TEST ${_t})
    set_property(TEST ${_t} APPEND PROPERTY RESOURCE_LOCK score_library_root)
  endif()
endforeach()
