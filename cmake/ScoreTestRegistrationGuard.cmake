# ossia score -- the suite-registration guard.
#
# A rework of a tests/ CMakeLists can truncate the file and take ctest
# registrations with it that had nothing to do with the rework. Every harness
# and every source stays in the tree, so the suite keeps LOOKING complete while
# those tests no longer run, and nothing in the build notices, because nothing
# compares what tests/ registers against what tests/ contains.
#
# This does that comparison and stops the configure when they disagree
# (SCORE_TEST_GUARDS_FATAL, on in CI; a developer build only warns, so that a
# test being written in a shared tree does not block every other build).
#
# Configure time rather than a ctest entry, on purpose:
#
#   * it runs for everyone who configures with -DSCORE_TESTING=ON, before
#     anything is built, and costs one directory walk;
#   * the one CI job that runs ctest deliberately swallows test failures
#     (ci/coverage.build.sh downgrades a non-zero ctest to a ::warning:: and
#     exits 0) while it aborts on a failed configure, so a FATAL_ERROR here is
#     strictly louder than any test could be;
#   * a test that checks whether tests are registered is itself a registration,
#     and a rewrite that drops registrations can drop that one too -- which is
#     the exact failure being guarded.
#
# It is called from the top-level CMakeLists.txt rather than from
# tests/CMakeLists.txt for the same reason: a rework of the test tree must not
# be able to take the check with it.
#
# Silencing a finding means adding the file to one of the lists below, which is
# a visible, reviewable edit that has to say why the file is not a test.

include_guard(GLOBAL)

# Directories under tests/ that the score buildsystem never adds.
set(SCORE_TEST_GUARD_SKIP_DIRS
  # A standalone CMake project: tests/jit-min/CMakeLists.txt declares its own
  # project() and is configured by hand against a system LLVM. cases/*.cpp are
  # inputs the JIT compiles at runtime, not buildsystem sources.
  jit-min
  # Fixture data, no code.
  testdata
  # Developer tools run by hand, not tests (e.g. the Bitfocus companion-modules
  # sweep, which needs the whole module package installed first).
  tools
)

# Sources under tests/ that no target compiles, by design.
set(SCORE_TEST_GUARD_ALLOWED_SOURCES
)

# Harnesses under tests/ that no ctest entry runs, by design.
set(SCORE_TEST_GUARD_ALLOWED_HARNESSES
  # Registered from the score-addon-aja repository, which is a separate
  # checkout and is not always present. See tests/hardware/README-aja-wiring.md
  # for the score_add_hardware_test() calls that name them.
  hardware/probe-aja.sh
  hardware/probe-decklink.sh
  hardware/probe-magewell.sh
  # A single-file Vulkan probe, built by hand with the g++ line in its header:
  # it needs no score, no Qt and no pipewire, and it answers "how fast can this
  # driver write into an exported dma-buf image" on a machine that may not have
  # a score build at all.
  hardware/dmabuf-export-bandwidth.cpp
  # Developer tools rather than tests: they were never registered, drive a
  # built score by hand and report to the terminal. Registering them is a
  # separate piece of work, not a regression.
  integration/scene-js-sweep.sh
  integration/video-decoder-sweep.sh
  # Sourced by the harnesses that drive score over OSC (free control ports for
  # each launch), not run on its own.
  integration/common/control-ports.sh
  # Sourced by the harnesses to keep score's settings and library out of the
  # developer's own configuration.
  integration/common/hermetic-config.sh
  # Sourced by render-sweep.sh and csf-sweep.sh: the graphics APIs they run on.
  integration/common/gallery-backends.sh
  # The GPU validation matrix. It cannot be a ctest entry: it RUNS ctest, once
  # per (backend, driver) cell, with a different driver-selection environment
  # each time -- and in its default mode it also BUILDS each test before
  # running it. A ctest entry that re-enters ctest and drives ninja is not a
  # test, it is a harness. Meant to be started by hand on an idle machine.
  integration/gpu-validation-matrix.sh
  # The FATE-corpus decode harness (video/corpus-decode-validation). fetch- and
  # generate- pull down or synthesize a multi-gigabyte corpus, and run-corpus /
  # run-hwdec drive it against a built score by hand; none of them can be a ctest
  # entry on a machine that has not fetched the corpus first.
  corpus/fetch-fate-suite.sh
  corpus/generate-corpus.sh
  corpus/run-corpus.sh
  corpus/run-hwdec.sh
  # The score-document corpus harness. The corpus is the user's own
  # working files, lives outside the repository (SCORE_CORPUS_DIR, default
  # $HOME/ossia/score-corpus) and must never be committed; and a document that
  # crashes or hangs has to be a report LINE, which means one process per
  # document driven by a script, not a single ctest that dies with the first
  # bad file. run-score-corpus.sh exits 77 when the corpus is absent.
  corpus/run-score-corpus.sh
  # The live-edit fuzzer: plays real documents for minutes per seed and edits
  # them at random, on the same external corpus. Started by hand.
  corpus/run-edit-fuzz.sh
)

# Executables built under tests/ that are deliberately not ctest entries.
set(SCORE_TEST_GUARD_ALLOWED_TARGETS
  # A helper binary the shell harnesses drive (${OBJECT_GALLERY} in
  # render-sweep.sh and csf-sweep.sh), not a test of its own.
  ObjectGallery
  # Driven by the corpus/*.sh harnesses above, not by ctest.
  score_video_corpus_tester
  # Ditto, for .score documents: run-score-corpus.sh spawns one of these per
  # document so a crash or a hang condemns only that document.
  score_corpus_tester
  # Helper the plugin-scanner test spawns (static-Qt builds only), started
  # through SCORE_FAKE_PUPPET, never by ctest.
  score_test_fake_puppet
  # Takes the place of score behind the AppImage's start script, started by
  # test_unit_apprun.
  score_test_apprun_probe
  # Hidden playback-throughput benchmark (every Catch2 case is a [.tag]):
  # it needs media files handed in through VIDEO_BENCH_FILES and prints
  # numbers instead of asserting them, so a bare ctest entry can only ever
  # fail with Catch2's 'No tests ran'. Run by hand per its file header.
  test_gfx_video_direct_bench
  # Hidden curve-edition benchmark, same reason: its one case is a [.tag]
  # that prints timings. Run by hand per the header of CurveBenchmark.cpp.
  test_unit_curve_bench
  # Driven by corpus/run-edit-fuzz.sh, one process per (document, seed).
  score_edit_fuzzer
  # Driven by tests/lv2-sweep/lv2_sweep.py, the test_lv2_system_sweep entry,
  # which probes the installed plug-ins with it in batches.
  test_lv2_sweep_worker
  # Driven by tests/vst3-sweep/vst3_sweep.py, the test_vst3_system_sweep
  # entry, which scans and probes the installed VST3 plug-ins with it in
  # batches.
  test_vst3_sweep_worker
  # Driven by tests/jsfx-sweep/jsfx_sweep.py, the test_jsfx_system_sweep
  # entry, which probes the installed JSFX effects with it in batches.
  test_jsfx_sweep_worker
  # Driven by tests/vst-sweep/vst_sweep.py, the test_vst_system_sweep entry,
  # which probes the installed VST 2 plug-ins with it in batches.
  test_vst_sweep_worker
  # Driven by tests/clap-sweep/clap_sweep.py, the test_clap_system_sweep
  # entry, which probes the installed CLAP plug-ins with it in batches.
  test_clap_sweep_worker
  # Driven by tests/plugin-gui-sweep/plugin_gui_sweep.py, the
  # test_plugin_gui_sweep entry, which opens the editors of the installed
  # plug-ins with it on a private X server, in batches.
  test_plugin_gui_sweep_worker
)

# Every directory the buildsystem created below `dir`, `dir` included.
function(_score_test_guard_subdirs dir out)
  set(_acc "${dir}")
  get_property(_subs DIRECTORY "${dir}" PROPERTY SUBDIRECTORIES)
  foreach(_sub IN LISTS _subs)
    _score_test_guard_subdirs("${_sub}" _rec)
    list(APPEND _acc ${_rec})
  endforeach()
  set(${out} "${_acc}" PARENT_SCOPE)
endfunction()

function(score_check_test_registration)
  set(_root "${SCORE_ROOT_SOURCE_DIR}/tests")
  if(NOT IS_DIRECTORY "${_root}")
    return()
  endif()

  # What the buildsystem consumes, read off the targets and tests themselves.
  # Reading the CMakeLists as text instead would let a name surviving in a
  # comment pass for coverage.
  _score_test_guard_subdirs("${_root}" _dirs)

  set(_compiled "")
  set(_registered "")
  set(_executables "")
  foreach(_dir IN LISTS _dirs)
    get_property(_tests DIRECTORY "${_dir}" PROPERTY TESTS)
    list(APPEND _registered ${_tests})

    get_property(_targets DIRECTORY "${_dir}" PROPERTY BUILDSYSTEM_TARGETS)
    foreach(_target IN LISTS _targets)
      get_target_property(_type ${_target} TYPE)
      get_target_property(_sources ${_target} SOURCES)
      get_target_property(_srcdir ${_target} SOURCE_DIR)
      if(_type STREQUAL "EXECUTABLE")
        list(APPEND _executables ${_target})
      endif()
      foreach(_source IN LISTS _sources)
        if(NOT IS_ABSOLUTE "${_source}")
          set(_source "${_srcdir}/${_source}")
        endif()
        get_filename_component(_source "${_source}" ABSOLUTE)
        list(APPEND _compiled "${_source}")
      endforeach()
    endforeach()
  endforeach()

  # The second signal: the text of every file that could wire something up,
  # with comments stripped so that a name surviving only in prose counts as
  # gone. It covers what target introspection cannot -- a harness, which is a
  # command and not a source, and anything behind a condition this particular
  # configuration did not take.
  set(_registrations "")
  file(GLOB_RECURSE _cmake_files
    "${_root}/*/CMakeLists.txt"
    "${_root}/CMakeLists.txt"
    "${SCORE_ROOT_SOURCE_DIR}/cmake/Score*.cmake")
  foreach(_file IN LISTS _cmake_files)
    file(READ "${_file}" _text)
    string(REGEX REPLACE "#[^\n]*" "" _text "${_text}")
    string(APPEND _registrations "${_text}")
  endforeach()

  set(_orphans "")

  # CONFIGURE_DEPENDS so that adding a file re-runs the configure by itself.
  # Deleting a registration always edits a CMakeLists and reconfigures anyway;
  # adding a source and never wiring it up touches nothing the buildsystem
  # watches.
  file(GLOB_RECURSE _sources CONFIGURE_DEPENDS RELATIVE "${_root}" "${_root}/*.cpp")
  file(GLOB_RECURSE _harnesses CONFIGURE_DEPENDS RELATIVE "${_root}" "${_root}/*.sh")
  # .py too: a Python harness is as easy to leave unwired as a shell one.
  file(GLOB_RECURSE _pysources CONFIGURE_DEPENDS RELATIVE "${_root}" "${_root}/*.py")
  list(APPEND _harnesses ${_pysources})

  foreach(_source IN LISTS _sources)
    string(REGEX MATCH "^[^/]+" _top "${_source}")
    if(_top IN_LIST SCORE_TEST_GUARD_SKIP_DIRS)
      continue()
    endif()
    if(_source IN_LIST SCORE_TEST_GUARD_ALLOWED_SOURCES)
      continue()
    endif()
    get_filename_component(_name "${_source}" NAME)
    string(FIND "${_registrations}" "${_name}" _found)
    if(NOT "${_root}/${_source}" IN_LIST _compiled AND _found EQUAL -1)
      list(APPEND _orphans "  tests/${_source}: no target compiles it, no CMakeLists names it")
    endif()
  endforeach()

  foreach(_harness IN LISTS _harnesses)
    string(REGEX MATCH "^[^/]+" _top "${_harness}")
    if(_top IN_LIST SCORE_TEST_GUARD_SKIP_DIRS)
      continue()
    endif()
    if(_harness IN_LIST SCORE_TEST_GUARD_ALLOWED_HARNESSES)
      continue()
    endif()
    get_filename_component(_name "${_harness}" NAME)
    string(FIND "${_registrations}" "${_name}" _found)
    if(_found EQUAL -1)
      list(APPEND _orphans "  tests/${_harness}: no CMakeLists under tests/ names it")
    endif()
  endforeach()

  get_property(_target_registry GLOBAL PROPERTY SCORE_TEST_TARGET_REGISTRY)

  foreach(_target IN LISTS _executables)
    if(_target IN_LIST SCORE_TEST_GUARD_ALLOWED_TARGETS)
      continue()
    endif()
    set(_has_test 0)
    # The registry every score_add_*_test() wrapper appends its target to. It
    # records the association instead of inferring it: a substring match gets
    # this wrong in the one direction that matters, reporting a target whose
    # name is a PREFIX of a registered test name (an orphan `test_gfx_capture`
    # covered by an unrelated `test_gfx_capture_sync`) as registered, so the
    # guard written to catch silent test loss could itself lose a test
    # silently. Equality here, association there.
    if("${_target}" IN_LIST _target_registry)
      set(_has_test 1)
    endif()
    # Anything registered by hand with a bare add_test(NAME x COMMAND x).
    if(NOT _has_test AND "${_target}" IN_LIST _registered)
      set(_has_test 1)
    endif()
    # A NO_CTEST target is registered by one of those wrappers instead, which
    # name it after their EXECUTABLE keyword.
    if(NOT _has_test AND _registrations MATCHES "EXECUTABLE[ \t\r\n]+${_target}[ \t\r\n]")
      set(_has_test 1)
    endif()
    if(NOT _has_test)
      list(APPEND _orphans "  target ${_target}: built under tests/, registered as no ctest entry")
    endif()
  endforeach()

  list(LENGTH _registered _n_registered)
  if(_orphans)
    list(JOIN _orphans "\n" _report)
    if(SCORE_TEST_GUARDS_FATAL)
      set(_level FATAL_ERROR)
    else()
      set(_level WARNING)
    endif()
    message(${_level}
      "The test tree provides more than the suite runs.\n"
      "${_report}\n\n"
      "Each of these exists in tests/ and no ctest entry reaches it, which is "
      "how eleven integration tests once stopped running while still looking "
      "present. Either register it, or add it to the matching "
      "SCORE_TEST_GUARD_ALLOWED_* list in cmake/ScoreTestRegistrationGuard.cmake "
      "with the reason it is not a test.")
    return()
  endif()

  message(STATUS
    "score: tests/ registers ${_n_registered} tests; every source and harness "
    "it contains is accounted for")
endfunction()
