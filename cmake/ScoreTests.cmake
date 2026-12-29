# ossia score — testing infrastructure.
#
# Single entry point for declaring tests. Active only when SCORE_TESTING is ON.
#
# Usage:
#   score_add_test(my_test
#     SOURCES   Foo.cpp Bar.cpp
#     PLUGINS   score_lib_state          # extra score libs/plugins to link
#     APP                                # needs the full headless app (run from build root)
#     GUI                                # needs a GUI QApplication (links Qt Widgets/Gui)
#                                      # and a display: runs under a private Xvfb
#     STANDALONE                         # do not link score_lib_base, only use its headers
#     NO_CTEST                           # build the executable, register it elsewhere
#     LIBS      some_other_lib)          # arbitrary extra link libraries
#
# NO_CTEST is for a harness whose ctest entry needs a wrapper this function does
# not know about -- score_add_media_test(), which provisions the media stack the
# harness reads. Without it the harness would also be registered as a bare
# ctest entry that runs with none of it provisioned.
#
# STANDALONE is for tests that recompile a score_lib_base source into the test
# and substitute one of its dependencies: linking the library as well would
# define the same symbols twice, which only some linkers resolve in favour of
# the executable.
#
# A plain test links score_lib_base + score_test_fixtures + Catch2 and runs as a
# single ctest entry. An APP/GUI test additionally runs from the build root so
# that the dynamic plugins in <build>/plugins are discovered at runtime
# (see score::PluginLoader::pluginsDir(), which probes "<cwd>/plugins").

include_guard(GLOBAL)

# The .sh harnesses need flock/oscsend and POSIX tooling. On Windows ctest
# cannot execute them at all and reports BAD_COMMAND, which counts as a failure
# rather than a skip. Global rather than per-directory: tests/integration and
# tests/hardware both gate on it, and a directory-scoped copy is invisible to
# the score_add_media_test() function called from the latter.
if(WIN32)
  set(SCORE_HAS_SHELL_HARNESS 0 CACHE INTERNAL "shell harnesses are runnable")
else()
  set(SCORE_HAS_SHELL_HARNESS 1 CACHE INTERNAL "shell harnesses are runnable")
endif()

# A GUI test maps real windows. Left on the developer's display they flash over
# their session, take focus, and -- for the ones that drive input -- grab the
# pointer and the keyboard. Run them against a throwaway X server instead.
#
# Vulkan is unaffected: its ICD enumerates devices without the X server, so the
# GPU tests still run on real hardware. OpenGL drops to llvmpipe.
find_program(SCORE_XVFB_EXECUTABLE Xvfb)
if(UNIX AND NOT APPLE AND NOT EMSCRIPTEN AND SCORE_XVFB_EXECUTABLE)
  set(_score_xvfb_default ON)
else()
  set(_score_xvfb_default OFF)
endif()
option(SCORE_TESTS_XVFB
  "Run tests that need a display against a private Xvfb" ${_score_xvfb_default})

# Prefix that puts a ctest COMMAND behind that private X server, or nothing when
# the feature is off. For score_add_test(GUI) below and for the handful of shell
# harnesses in tests/integration that register themselves.
function(score_test_display_wrapper OUT)
  if(SCORE_TESTS_XVFB)
    set(${OUT} "${SCORE_ROOT_SOURCE_DIR}/tests/tools/run-with-display.sh" PARENT_SCOPE)
  else()
    set(${OUT} "" PARENT_SCOPE)
  endif()
endfunction()

# The identity a test process runs under. The application name decides the
# QSettings file, the standard paths and -- see score::OpenDocumentsFile -- the
# crash-recovery list the start screen offers to restore, so a test that leaves
# a document open does not put it in front of the developer at their next real
# start. Same pair of variables that lets two people share one machine; see
# setQApplicationMetadata().
#
# On the ctest entry as well as in the C++ fixture, so a test that spawns a
# score process of its own hands the name down to it.
# TMPDIR alongside the name because the crash-recovery list lives in the temp
# directory: a child that loses one of the two is still isolated by the other.
# Port 0 for the local OSC / WebSocket device: the system picks a free one, so
# no test ever holds 6666 / 9999, the ports of the developer's own session.
set(SCORE_TEST_LOCAL_PORTS_ENVIRONMENT
  "SCORE_LOCAL_OSC_PORT=set:0"
  "SCORE_LOCAL_WS_PORT=set:0"
  CACHE INTERNAL "no fixed local device ports for test processes")
# The DirectX shader compiler runtime the Windows package installs next to
# score.exe (ScoreDeploymentWindows.dlls.cmake), reachable by the tests as well.
set(_score_test_dxc_environment)
if(MINGW)
  get_filename_component(_score_test_cxx_path "${CMAKE_CXX_COMPILER}" PATH)
  get_filename_component(_score_test_sdk_root "${_score_test_cxx_path}/../.." ABSOLUTE)
  if(EXISTS "${_score_test_sdk_root}/bin/dxcompiler.dll"
     AND EXISTS "${_score_test_sdk_root}/bin/dxil.dll")
    file(COPY "${_score_test_sdk_root}/bin/dxcompiler.dll"
              "${_score_test_sdk_root}/bin/dxil.dll"
         DESTINATION "${SCORE_ROOT_BINARY_DIR}/test-home/dxc")
    set(_score_test_dxc_environment
        "PATH=path_list_prepend:${SCORE_ROOT_BINARY_DIR}/test-home/dxc")
  endif()
endif()
set(SCORE_TEST_ENVIRONMENT
  "SCORE_CUSTOM_APP_APPLICATION_NAME=set:score-test"
  "XDG_CONFIG_HOME=set:${SCORE_ROOT_BINARY_DIR}/test-home/config"
  "XDG_DATA_HOME=set:${SCORE_ROOT_BINARY_DIR}/test-home/data"
  "TMPDIR=set:${SCORE_ROOT_BINARY_DIR}/test-home/tmp"
  "SCORE_NO_IDLE_INHIBIT=set:1"
  "SCORE_AUDIO_LOCK_MEMORY=set:0"
  ${SCORE_TEST_LOCAL_PORTS_ENVIRONMENT}
  ${_score_test_dxc_environment}
  CACHE INTERNAL "hermetic identity for test processes")
file(MAKE_DIRECTORY "${SCORE_ROOT_BINARY_DIR}/test-home/config")
file(MAKE_DIRECTORY "${SCORE_ROOT_BINARY_DIR}/test-home/data")

# The shell harnesses cannot take that name: each writes its own score.conf and
# runs the real binary against it, and under another name score would read a
# file that is not there. Isolate the one thing that reaches the developer
# instead -- the crash-recovery list lives in the temp directory, and a harness
# that kills score leaves entries in it.
# The harnesses that drive score over OSC pick the ports they talk to
# (tests/integration/common/control-ports.sh).
set(SCORE_TEST_HARNESS_ENVIRONMENT
  "TMPDIR=set:${SCORE_ROOT_BINARY_DIR}/test-home/tmp"
  "SCORE_NO_IDLE_INHIBIT=set:1"
  "SCORE_AUDIO_LOCK_MEMORY=set:0"
  ${SCORE_TEST_LOCAL_PORTS_ENVIRONMENT}
  CACHE INTERNAL "temp isolation for harnesses that spawn score")
file(MAKE_DIRECTORY "${SCORE_ROOT_BINARY_DIR}/test-home/tmp")

# A settings profile and a default library per ctest entry, under
# <build>/test-home/<test>: tests run side by side and one after the other, and
# a value one of them stores (an audio buffer size, a library root) or a file
# it writes in the library is otherwise read by the others. The same goes for
# the temporary directory, which has the crash-recovery list that score empties
# when it exits, and the cache, which has the pipelines of the renderers; the
# harnesses (SCORE_TEST_HARNESS_ENVIRONMENT) get these two as well. Appended
# to every test that carries SCORE_TEST_ENVIRONMENT, wherever it is registered,
# after the shared directories above which stay for CMake < 3.28.
#
# SCORE_TEST_PROFILE has the test executable empty the profile when it starts
# (score_test_profile_reset below). SCORE_CUSTOM_APP_SETTINGS_PATH where
# XDG_CONFIG_HOME does not move the settings: see setSettingsPathFromEnvironment().
function(_score_isolate_test_profiles dir)
  get_property(_tests DIRECTORY "${dir}" PROPERTY TESTS)
  foreach(_t IN LISTS _tests)
    get_property(_env TEST "${_t}" DIRECTORY "${dir}" PROPERTY ENVIRONMENT_MODIFICATION)
    string(REGEX REPLACE "[^A-Za-z0-9_.-]" "_" _name "${_t}")
    set(_home "${SCORE_ROOT_BINARY_DIR}/test-home/${_name}")
    if("TMPDIR=set:${SCORE_ROOT_BINARY_DIR}/test-home/tmp" IN_LIST _env)
      # Short: tests create Unix sockets there, whose path has 107 characters.
      string(MD5 _tmp "${_t}")
      string(SUBSTRING "${_tmp}" 0 10 _tmp)
      set(_tmp "${SCORE_ROOT_BINARY_DIR}/test-home/tmp/${_tmp}")
      file(MAKE_DIRECTORY "${_tmp}" "${_home}/cache")
      set_property(TEST "${_t}" DIRECTORY "${dir}" APPEND PROPERTY
        ENVIRONMENT_MODIFICATION
          "TMPDIR=set:${_tmp}"
          "XDG_CACHE_HOME=set:${_home}/cache")
    endif()
    if("SCORE_CUSTOM_APP_APPLICATION_NAME=set:score-test" IN_LIST _env)
      set(_profile
        "SCORE_TEST_PROFILE=set:${_home}"
        "XDG_CONFIG_HOME=set:${_home}/config"
        "XDG_DATA_HOME=set:${_home}/data"
        "SCORE_CUSTOM_APP_LIBRARY_PATH=set:${_home}/library")
      if(APPLE OR WIN32)
        list(APPEND _profile "SCORE_CUSTOM_APP_SETTINGS_PATH=set:${_home}/config")
      endif()
      set_property(TEST "${_t}" DIRECTORY "${dir}" APPEND PROPERTY
        ENVIRONMENT_MODIFICATION ${_profile})
    endif()
  endforeach()
  get_property(_subdirs DIRECTORY "${dir}" PROPERTY SUBDIRECTORIES)
  foreach(_sub IN LISTS _subdirs)
    _score_isolate_test_profiles("${_sub}")
  endforeach()
endfunction()

# TEST ... DIRECTORY needs CMake 3.28.
if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.28)
  cmake_language(DEFER DIRECTORY "${SCORE_ROOT_SOURCE_DIR}"
    CALL _score_isolate_test_profiles "${SCORE_ROOT_SOURCE_DIR}")
else()
  message(WARNING "CMake < 3.28: tests will share one settings profile, temporary directory and cache")
endif()

# Make the Catch2 target (Catch2::Catch2WithMain) available. Catch2 is vendored
# inside libossia's 3rdparty tree; we add it ourselves (rather than relying on
# OSSIA_TESTING, which would also drag in libossia's own test tree).
function(score_setup_catch2)
  if(TARGET Catch2::Catch2WithMain)
    return()
  endif()

  set(_catch2_dir "${SCORE_ROOT_SOURCE_DIR}/3rdparty/libossia/3rdparty/Catch2")
  if(NOT EXISTS "${_catch2_dir}/CMakeLists.txt")
    message(FATAL_ERROR
      "SCORE_TESTING is ON but Catch2 was not found at:\n  ${_catch2_dir}\n"
      "Make sure git submodules are initialized.")
  endif()

  set(CATCH_INSTALL_DOCS 0 CACHE INTERNAL "" FORCE)
  set(CATCH_INSTALL_EXTRAS 0 CACHE INTERNAL "" FORCE)
  set(CATCH_BUILD_TESTING 0 CACHE INTERNAL "" FORCE)
  set(CATCH_BUILD_STATIC_LIBRARY 1 CACHE INTERNAL "" FORCE)

  set(_old_shared "${BUILD_SHARED_LIBS}")
  set(BUILD_SHARED_LIBS 0)
  add_subdirectory("${_catch2_dir}" "${SCORE_ROOT_BINARY_DIR}/3rdparty/Catch2" EXCLUDE_FROM_ALL)
  set(BUILD_SHARED_LIBS "${_old_shared}")
endfunction()

# Sources a test compiles directly because the shared plugin hides them
# (visibility). A static plugin archive already provides them; compiling them
# again duplicates every symbol at link time.
#
# Prefer exporting the symbol over adding a user here: when the test also links
# the shared plug-in, every type defined in both is an ODR violation, and ASan
# aborts the test before its first assertion.
function(score_plugin_hidden_sources OUT)
  if(SCORE_STATIC_PLUGINS OR NOT BUILD_SHARED_LIBS)
    set(${OUT} "" PARENT_SCOPE)
  else()
    set(${OUT} ${ARGN} PARENT_SCOPE)
  endif()
endfunction()

# A test whose PLUGINS include a plug-in this build leaves out (a
# SCORE_DISABLED_PLUGINS entry, a missing dependency) cannot link: it is left
# out of the build and reported as disabled by ctest. Checked at the end of the
# top-level directory, as a test declared under src/ may name a plug-in
# configured after it.
function(_score_disable_tests_without_plugins)
  get_property(_targets GLOBAL PROPERTY SCORE_TEST_PLUGIN_TARGETS)
  foreach(_target IN LISTS _targets)
    get_target_property(_plugins ${_target} SCORE_TEST_PLUGINS)
    set(_missing)
    foreach(_plugin IN LISTS _plugins)
      if(_plugin MATCHES "^score_(plugin|lib|addon)_" AND NOT TARGET ${_plugin})
        list(APPEND _missing ${_plugin})
      endif()
    endforeach()
    if(NOT _missing)
      continue()
    endif()
    message(STATUS "score: ${_target} left out, without ${_missing}")
    set_target_properties(${_target} PROPERTIES EXCLUDE_FROM_ALL TRUE)
    get_target_property(_dir ${_target} SCORE_TEST_DIR)
    if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.28)
      get_property(_tests DIRECTORY "${_dir}" PROPERTY TESTS)
      if(_target IN_LIST _tests)
        set_property(TEST ${_target} DIRECTORY "${_dir}" PROPERTY DISABLED TRUE)
      endif()
    endif()
  endforeach()
endfunction()

cmake_language(DEFER DIRECTORY "${SCORE_ROOT_SOURCE_DIR}"
  CALL _score_disable_tests_without_plugins)

# A GPU reset (device lost, driver watchdog) destroys every context on the
# machine, so GPU tests running side by side die together. Every test labelled
# "gpu", wherever it is registered (tests/, plug-ins, add-ons, score_add_test
# or a raw add_test), holds the "gpu" resource lock, which ctest never grants
# to two tests at once: a reset takes down only the test that caused it, while
# the other tests keep running in parallel. Deferred to the end of the
# top-level directory so that it sees every label, including those appended
# by per-directory deferred calls.
#
# Without a private X server per test (macOS, Windows, SCORE_TESTS_XVFB off),
# the tests labelled "gui" share one desktop: a window that one of them shows
# takes the activation from the others, which closes their popups and denies
# them the keyboard focus. They hold the "display" lock in the same way.
#
# SCORE_TESTING_GPU_LOCK=OFF is for a machine that renders on the CPU (llvmpipe,
# lavapipe): there is no GPU to lose, and those tests run side by side.
option(SCORE_TESTING_GPU_LOCK "Run the tests that use the GPU one at a time" ON)
function(_score_lock_gpu_tests dir)
  get_property(_tests DIRECTORY "${dir}" PROPERTY TESTS)
  get_property(_gui_tests GLOBAL PROPERTY SCORE_GUI_TESTS)
  foreach(_t IN LISTS _tests)
    get_property(_labels TEST "${_t}" DIRECTORY "${dir}" PROPERTY LABELS)
    if("${_t}" IN_LIST _gui_tests AND NOT "gui" IN_LIST _labels)
      set_property(TEST "${_t}" DIRECTORY "${dir}" APPEND PROPERTY LABELS gui)
      list(APPEND _labels gui)
    endif()
    get_property(_locks TEST "${_t}" DIRECTORY "${dir}" PROPERTY RESOURCE_LOCK)
    if(NOT SCORE_TESTING_GPU_LOCK)
      if("gpu" IN_LIST _locks)
        list(REMOVE_ITEM _locks gpu)
        set_property(TEST "${_t}" DIRECTORY "${dir}" PROPERTY RESOURCE_LOCK "${_locks}")
      endif()
    elseif("gpu" IN_LIST _labels AND NOT "gpu" IN_LIST _locks)
      set_property(TEST "${_t}" DIRECTORY "${dir}" APPEND PROPERTY RESOURCE_LOCK gpu)
    endif()
    if("gui" IN_LIST _labels AND NOT SCORE_TESTS_XVFB AND NOT "display" IN_LIST _locks)
      set_property(TEST "${_t}" DIRECTORY "${dir}" APPEND PROPERTY RESOURCE_LOCK display)
    endif()
  endforeach()
  get_property(_subdirs DIRECTORY "${dir}" PROPERTY SUBDIRECTORIES)
  foreach(_sub IN LISTS _subdirs)
    _score_lock_gpu_tests("${_sub}")
  endforeach()
endfunction()

# TEST ... DIRECTORY needs CMake 3.28.
if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.28)
  cmake_language(DEFER DIRECTORY "${SCORE_ROOT_SOURCE_DIR}"
    CALL _score_lock_gpu_tests "${SCORE_ROOT_SOURCE_DIR}")
else()
  message(WARNING "CMake < 3.28: tests labelled gpu will not be serialised")
endif()

function(score_add_test NAME)
  cmake_parse_arguments(ARG "GUI;APP;STANDALONE;SANDBOXED;NO_CTEST" "" "SOURCES;PLUGINS;LIBS" ${ARGN})

  if(NOT ARG_SOURCES)
    message(FATAL_ERROR "score_add_test(${NAME}): no SOURCES given")
  endif()

  if(NOT TARGET score_test_profile_reset)
    add_library(score_test_profile_reset OBJECT
      "${SCORE_ROOT_SOURCE_DIR}/tests/fixtures/score_test/ProfileReset.cpp")
    set_target_properties(score_test_profile_reset PROPERTIES
      FOLDER "Tests"
      SCORE_CUSTOM_PCH 1
      UNITY_BUILD OFF
      POSITION_INDEPENDENT_CODE ON)
  endif()

  add_executable(${NAME} ${ARG_SOURCES} $<TARGET_OBJECTS:score_test_profile_reset>)

  # Never inject the full library PCH into independent tests: it introduces
  # unrelated score declarations. Share a smaller PCH through the existing
  # profile-reset object that every test already depends on instead.
  set_target_properties(${NAME} PROPERTIES SCORE_CUSTOM_PCH 1)
  if(SCORE_COVERAGE AND SCORE_PCH AND CMAKE_SYSTEM_NAME STREQUAL "Linux"
     AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    get_target_property(_headers score_test_profile_reset PRECOMPILE_HEADERS)
    if(NOT _headers)
      target_link_libraries(score_test_profile_reset PRIVATE Catch2::Catch2)
      target_precompile_headers(score_test_profile_reset PRIVATE
        <catch2/catch_test_macros.hpp> <algorithm> <array> <cmath> <cstdint>
        <filesystem> <functional> <memory> <optional> <string> <utility> <vector>)
    endif()
    # The PCH producer is a PIC object library; Clang rejects PIE consumers.
    target_compile_options(${NAME} PRIVATE -fPIC)
    target_precompile_headers(${NAME} REUSE_FROM score_test_profile_reset)
  endif()
  set_target_properties(${NAME} PROPERTIES UNITY_BUILD OFF)

  if(ARG_STANDALONE)
    target_include_directories(${NAME} PRIVATE
      $<TARGET_PROPERTY:score_lib_base,INTERFACE_INCLUDE_DIRECTORIES>)
    target_compile_definitions(${NAME} PRIVATE
      $<TARGET_PROPERTY:score_lib_base,INTERFACE_COMPILE_DEFINITIONS>)
  else()
    target_link_libraries(${NAME} PRIVATE score_lib_base)
  endif()

  target_link_libraries(${NAME} PRIVATE
    Catch2::Catch2WithMain
    ${ARG_PLUGINS}
    ${ARG_LIBS}
    ${QT_PREFIX}::Core)

  # The app/document fixtures library is defined late (tests/fixtures, after
  # src/). Per-plugin unit tests built during src/ are app-free and don't need
  # it, so only link it when it already exists.
  if(TARGET score_test_fixtures AND NOT ARG_STANDALONE)
    target_link_libraries(${NAME} PRIVATE score_test_fixtures)
  endif()

  if(ARG_GUI OR ARG_APP)
    target_link_libraries(${NAME} PRIVATE
      ${QT_PREFIX}::Gui
      ${QT_PREFIX}::Widgets
      ${QT_PREFIX}::Network
      ${QT_PREFIX}::Xml)

    score_link_plugins_for_static(${NAME})
  endif()

  setup_score_common_exe_features(${NAME})
  score_wasm_batch_program(${NAME})

  if(ARG_GUI)
    enable_minimal_qt_plugins(${NAME} 1)
  else()
    enable_minimal_qt_plugins(${NAME} 0)
  endif()

  set_target_properties(${NAME} PROPERTIES FOLDER "Tests")

  if(ARG_PLUGINS)
    set_target_properties(${NAME} PROPERTIES
      SCORE_TEST_PLUGINS "${ARG_PLUGINS}"
      SCORE_TEST_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    set_property(GLOBAL APPEND PROPERTY SCORE_TEST_PLUGIN_TARGETS "${NAME}")
  endif()

  if(ARG_NO_CTEST)
    return()
  endif()

  # A test that exercises code which deletes or overwrites media files runs
  # with the filesystem read-only apart from /tmp, so a bug in it cannot reach
  # anything of the developer's. See tests/tools/sandboxed-test.sh.
  set(_cmd "$<TARGET_FILE:${NAME}>")
  if(ARG_SANDBOXED AND UNIX AND NOT APPLE AND NOT EMSCRIPTEN)
    set(_cmd "${SCORE_ROOT_SOURCE_DIR}/tests/tools/sandboxed-test.sh" ${_cmd})
  endif()
  # Outermost: the X server belongs to the test, not to the sandbox it runs in.
  if(ARG_GUI)
    score_test_display_wrapper(_display_wrapper)
    set(_cmd ${_display_wrapper} ${_cmd})
  endif()
  add_test(NAME ${NAME} COMMAND ${_cmd})

  # Record the target this ctest entry actually runs, so the registration guard
  # can check association instead of guessing it from names. See
  # SCORE_TEST_TARGET_REGISTRY in cmake/ScoreTestRegistrationGuard.cmake.
  set_property(GLOBAL APPEND PROPERTY SCORE_TEST_TARGET_REGISTRY "${NAME}")

  # Catch2 exits with 4 when every test case in the binary was skipped
  # (AllTestsSkippedExitCode, catch_session.cpp). A test that skips because its
  # precondition is absent -- no display, no shader library, no capture device --
  # is not a defect, and counting it as one silently inflates the failure count.
  set_tests_properties(${NAME} PROPERTIES SKIP_RETURN_CODE 4)

  set_property(TEST ${NAME} APPEND PROPERTY
    ENVIRONMENT_MODIFICATION ${SCORE_TEST_ENVIRONMENT})

  # Sanitizer builds: hand every test the suppression file. ENVIRONMENT_MODIFICATION
  # rather than ENVIRONMENT so this does not fight the ENVIRONMENT values set
  # below for APP/GUI tests. See cmake/ubsan-suppressions.txt.
  if(SCORE_UBSAN_OPTIONS)
    set_property(TEST ${NAME} APPEND PROPERTY ENVIRONMENT_MODIFICATION
      "UBSAN_OPTIONS=set:${SCORE_UBSAN_OPTIONS}")
  endif()
  if(SCORE_LSAN_OPTIONS)
    set_property(TEST ${NAME} APPEND PROPERTY ENVIRONMENT_MODIFICATION
      "LSAN_OPTIONS=set:${SCORE_LSAN_OPTIONS}")
  endif()
  if(SCORE_TSAN_OPTIONS)
    set_property(TEST ${NAME} APPEND PROPERTY ENVIRONMENT_MODIFICATION
      "TSAN_OPTIONS=set:${SCORE_TSAN_OPTIONS}")
  endif()

  # App/integration tests rely on runtime dynamic-plugin discovery from
  # "<cwd>/plugins": run them from the build root where <build>/plugins lives.
  if(ARG_APP OR ARG_GUI)
    set_tests_properties(${NAME} PROPERTIES
      WORKING_DIRECTORY "${SCORE_ROOT_BINARY_DIR}")

    # ...and tell the fixture where that is, so running the executable by hand
    # from some other directory boots the same application instead of one with
    # no plug-ins at all. See prepare_test_environment().
    target_compile_definitions(${NAME} PRIVATE
      "SCORE_TEST_BINARY_DIR=\"${SCORE_ROOT_BINARY_DIR}\"")
  endif()

  if(ARG_APP)
    # Headless: force the offscreen platform.
    set_tests_properties(${NAME} PROPERTIES
      ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SCORE_AUDIO_BACKEND=dummy;SCORE_DISABLE_AUDIOPLUGINS=1")
  elseif(ARG_GUI)
    # GUI tests need a real X server -- the private one from
    # score_test_display_wrapper() -- so do NOT force offscreen. Labelled "gui"
    # so CI can gate them behind a display.
    set_tests_properties(${NAME} PROPERTIES
      ENVIRONMENT "SCORE_AUDIO_BACKEND=dummy;SCORE_DISABLE_AUDIOPLUGINS=1"
      LABELS "gui")
    set_property(GLOBAL APPEND PROPERTY SCORE_GUI_TESTS "${NAME}")
  else()
    # Neither APP nor GUI, yet plenty of these link Qt::Gui and build a
    # QGuiApplication (anything that touches QRhi has to). They got
    # enable_minimal_qt_plugins(${NAME} 0) above, so the only platform plugins
    # in the binary are offscreen and minimal -- there is no xcb, no wayland,
    # no cocoa. Left to auto-detection, Qt sees DISPLAY in the environment,
    # asks for "xcb", cannot find it, and qFatal()s. Catch2 then reports a bare
    # SIGABRT against whichever TEST_CASE happened to be running, with the real
    # message sitting far above at the top of the log.
    #
    # These tests cannot use a display even in principle, so say so.
    # ENVIRONMENT_MODIFICATION rather than ENVIRONMENT so a caller that sets
    # its own ENVIRONMENT afterwards does not silently drop this.
    set_property(TEST ${NAME} APPEND PROPERTY ENVIRONMENT_MODIFICATION
      "QT_QPA_PLATFORM=set:offscreen")
  endif()
endfunction()
