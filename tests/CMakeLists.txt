# Root of the score test tree. Included from the top-level CMakeLists.txt
# only when SCORE_TESTING is ON.
score_setup_catch2()

if(COMMAND score_coverage_dependency_pch)
  score_coverage_dependency_pch()
endif()

add_subdirectory(fixtures)
add_subdirectory(unit)
add_subdirectory(integration)
add_subdirectory(library)
add_subdirectory(nodes)
add_subdirectory(lv2-sweep)
add_subdirectory(vst3-sweep)
add_subdirectory(jsfx-sweep)
add_subdirectory(vst-sweep)
add_subdirectory(clap-sweep)
add_subdirectory(plugin-gui-sweep)
add_subdirectory(hardware)
add_subdirectory(corpus)

# L3 GPU render+readback suites (ISF/CSF/raw-raster/VSA/incremental).
# They compile the few non-exported engine TUs they need directly, so they
# work with both dynamic and static plug-in builds.
if(TARGET score_plugin_gfx)
  add_subdirectory(gfx)
endif()

# L3 regression guards for the 3D object subsystem.
if(TARGET score_plugin_threedim)
  add_subdirectory(threedim)
endif()
