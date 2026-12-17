project(score_app LANGUAGES CXX)

score_common_setup()
score_write_static_plugins_header()
include(CheckSymbolExists)
enable_testing()
set(APPNAME "score")

# PIE / PIC has some issues with PCH...
set(CMAKE_POSITION_INDEPENDENT_CODE 1)
if(SCORE_PCH)
  if(UNIX AND NOT APPLE)
    add_compile_options(-fPIC)
  endif()
endif()

if(CMAKE_SYSTEM_NAME MATCHES Emscripten)
  add_link_options("SHELL:-sASSERTIONS=0")
  add_link_options("SHELL:-sSAFE_HEAP=0")
  add_link_options("SHELL:-sUSE_SDL=2")
  add_link_options("SHELL:-sSTACK_OVERFLOW_CHECK=0")
  #add_link_options("SHELL:--source-map-base http://127.0.0.1:8000/")
  add_link_options("SHELL:-sFETCH=1")
# OLD  add_link_options("SHELL:-sWASM=1")
# OLD add_link_options("SHELL:-sFULL_ES2=1")
# OLd add_link_options("SHELL:-sFULL_ES3=1")
# OLD  add_link_options("SHELL:-sUSE_WEBGL2=1")
  #add_link_options("SHELL:-s EXIT_RUNTIME=1")
  add_link_options("SHELL:-sERROR_ON_UNDEFINED_SYMBOLS=1")
  #add_link_options("SHELL:-s PTHREAD_POOL_SIZE=16")
  add_link_options("SHELL:-sTOTAL_MEMORY=2000MB")
  #add_link_options("SHELL:-s ALLOW_MEMORY_GROWTH=1")
  #add_link_options("SHELL:-s MAXIMUM_MEMORY=4GB")

  ## Qt5
  #  #add_link_options("SHELL:-s USE_PTHREADS=1")
  #  add_link_options("SHELL:-s EXTRA_EXPORTED_RUNTIME_METHODS=[\"UTF16ToString\",\"stringToUTF16\"]")

  ## Qt 6
  add_link_options("-pthread")
  add_compile_options("-fwasm-exceptions")
  add_link_options("-fwasm-exceptions")
  add_link_options("SHELL:-sJSPI")

# OLD  add_link_options("SHELL:-sUSE_PTHREADS=1")
  # add_link_options("SHELL:-s FETCH=1")
  add_link_options("SHELL:-sWASM_BIGINT=1")
  add_link_options("SHELL:-sMODULARIZE=1")
#  add_link_options("SHELL:-sMAX_WEBGL_VERSION=2")
#  add_link_options("SHELL:-sWEBGL2_BACKWARDS_COMPATIBILITY_EMULATION=1")
  # add_link_options("SHELL:-pthread")
#  add_link_options("SHELL:-sASYNCIFY" "-s" "ASYNCIFY_IMPORTS=[qt_asyncify_suspend_js, qt_asyncify_resume_js]")

  add_link_options("SHELL:-sABORTING_MALLOC=1")
  # add_link_options("SHELL:-sJS_MATH=1")
  add_link_options("SHELL:-sSTACK_SIZE=8MB")
  add_link_options("SHELL:-sPTHREAD_POOL_SIZE=16")
  add_link_options("--bind")

  # set(CMAKE_EXECUTABLE_SUFFIX ".html")
endif()

set(SRCS
  "${CMAKE_CURRENT_SOURCE_DIR}/Application.hpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/Application.cpp"
  "${CMAKE_CURRENT_SOURCE_DIR}/main.cpp"
)
if(MSVC)
  list(APPEND SRCS "${CMAKE_CURRENT_SOURCE_DIR}/ChkstkMs.cpp")
endif()

if(EMSCRIPTEN)
  qt_add_executable(${APPNAME} MANUAL_FINALIZATION ${SRCS})
  set_target_properties(${APPNAME} PROPERTIES QT_WASM_EXTRA_EXPORTED_METHODS "UTF16ToString,stringToUTF16,JSEvents,specialHTMLTargets,FS,callMain,ENV") 
else()
  add_executable(score WIN32 ${SRCS})
endif()

#target_link_libraries(score-main PRIVATE ${APPNAME})

ossia_set_visibility(${APPNAME})

target_link_libraries(${APPNAME}
  PUBLIC
    score_lib_base
    phantomstyle
    ${QT_PREFIX}::CorePrivate
    ${QT_PREFIX}::Gui
)

if(SCORE_STATIC_PLUGINS)
  target_link_libraries(${APPNAME} PUBLIC ${SCORE_PLUGINS_LIST})
endif()

if(SCORE_ALLOCATOR STREQUAL "snmalloc")
  score_target_use_allocator(${APPNAME})
  score_register_license(snmalloc URL "https://github.com/microsoft/snmalloc" FILES "${3RDPARTY_FOLDER}/snmalloc/LICENSE")
endif()

if(TARGET "${QT_PREFIX}::WebView")
  target_link_libraries(${APPNAME} PRIVATE "${QT_PREFIX}::WebView")
endif()

target_compile_definitions(${APPNAME} PUBLIC
    $<$<CONFIG:Debug>:SCORE_SOURCE_DIR="${SCORE_ROOT_SOURCE_DIR}">
)
if(SCORE_QT_XCB_EGL_FIXED)
  target_compile_definitions(${APPNAME} PRIVATE SCORE_QT_XCB_EGL_FIXED=1)
endif()
if(TARGET score_plugin_jit OR TARGET score_plugin_faust)
  set_target_properties(${APPNAME} PROPERTIES ENABLE_EXPORTS 1)
endif()

if(MINGW AND CMAKE_NM AND (TARGET score_plugin_jit OR TARGET score_plugin_faust))
  set(_score_export_archives)
  foreach(_lib avcodec avdevice avfilter avformat avutil swresample swscale)
    if(TARGET ${_lib})
      get_target_property(_lib_location ${_lib} IMPORTED_LOCATION)
      if(_lib_location MATCHES "\\.a$" AND NOT _lib_location MATCHES "\\.dll\\.a$")
        list(APPEND _score_export_archives "${_lib_location}")
      endif()
    endif()
  endforeach()
  set(_score_export_targets)
  # Add-ons use score's JavaScript engine, not a second copy of static Qt.
  # Limit Qt exports to the two JS classes: PE has only 65,535 export ordinals.
  foreach(_lib rubberband ${QT_PREFIX}::Qml)
    if(TARGET ${_lib})
      get_target_property(_lib_type ${_lib} TYPE)
      if(_lib_type STREQUAL "STATIC_LIBRARY")
        list(APPEND _score_export_archives "$<TARGET_FILE:${_lib}>")
        list(APPEND _score_export_targets ${_lib})
      endif()
    endif()
  endforeach()

  if(_score_export_archives)
    set(_score_exports_def "${CMAKE_CURRENT_BINARY_DIR}/score-exports.def")
    string(JOIN "|" _score_export_archives_arg ${_score_export_archives})
    string(JOIN "|" _score_export_pattern
      "^(av|avcodec|avdevice|avfilter|avformat|avio|avutil|avsubtitle|sws|swr|swresample|swscale|rubberband)_"
      "^_Z(N|NK|TVN|TIN|TSN)10RubberBand(19RubberBandStretcher|21RubberBandLiveShifter)"
      "^_Z(NK?|TV|TI|TS)(8QJSValue|9QJSEngine)"
    )
    add_custom_command(
      OUTPUT "${_score_exports_def}"
      COMMAND "${CMAKE_COMMAND}"
        "-DNM=${CMAKE_NM}"
        "-DOUTPUT=${_score_exports_def}"
        "-DARCHIVES=${_score_export_archives_arg}"
        "-DPATTERN=${_score_export_pattern}"
        -P "${SCORE_ROOT_SOURCE_DIR}/cmake/ScoreExportArchives.cmake"
      DEPENDS
        ${_score_export_archives}
        ${_score_export_targets}
        "${SCORE_ROOT_SOURCE_DIR}/cmake/ScoreExportArchives.cmake"
      VERBATIM
    )
    add_custom_target(score_exports_def DEPENDS "${_score_exports_def}")
    add_dependencies(${APPNAME} score_exports_def)
    target_link_options(${APPNAME} PRIVATE "${_score_exports_def}")
    set_property(TARGET ${APPNAME} APPEND PROPERTY LINK_DEPENDS "${_score_exports_def}")
  endif()
endif()

if(MSVC)
  # Necessary for JACK on windows.
  # http://jack-audio.10948.n7.nabble.com/Cannot-run-64bit-windows-client-td18952.html
  set_property(
    TARGET ${APPNAME}
    APPEND PROPERTY
      LINK_FLAGS "/DYNAMICBASE:NO")
endif()

if(WIN32)
  include(CheckIncludeFileCXX)
  check_include_file_cxx("winrt/Windows.Foundation.h" SCORE_HAS_CPP_WINRT)
  if(SCORE_HAS_CPP_WINRT)
    target_compile_definitions(${APPNAME} PRIVATE SCORE_HAS_CPP_WINRT=1)
  endif()

  set(SCORE_VERSION_RC "${SCORE_VERSION_MAJOR},${SCORE_VERSION_MINOR},${SCORE_VERSION_PATCH},0")
  configure_file("${CMAKE_CURRENT_SOURCE_DIR}/../lib/resources/score.rc.in" "score.rc")
  configure_file("${CMAKE_CURRENT_SOURCE_DIR}/../lib/resources/score.ico" "score.ico" COPYONLY)

  if(MSVC OR ("${CMAKE_RC_COMPILER}" MATCHES ".*llvm.*"))
    target_sources(${APPNAME} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/score.rc")
  else()
    add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/score-icon.obj"
                       COMMAND "${CMAKE_RC_COMPILER}"
                            -D GCC_WINDRES
                            -I "${CMAKE_CURRENT_SOURCE_DIR}"
                            -I "${CMAKE_CURRENT_BINARY_DIR}"
                            -o "${CMAKE_CURRENT_BINARY_DIR}/score-icon.obj"
                            -i "${CMAKE_CURRENT_BINARY_DIR}/score.rc"
                        VERBATIM)
    target_sources(${APPNAME} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/score-icon.obj")
  endif()
endif()

if(UNIX AND NOT APPLE)
  # Linux package is called ossia-score
  set_target_properties(${APPNAME}
    PROPERTIES
      OUTPUT_NAME ossia-score)

  target_link_libraries(${APPNAME} PRIVATE ${CMAKE_DL_LIBS})
endif()

if(UNIX AND NOT APPLE AND NOT EMSCRIPTEN AND NOT ANDROID
   AND NOT SCORE_LINKER_SCRIPT
   AND NOT CMAKE_EXE_LINKER_FLAGS MATCHES "version-script"
   AND (TARGET score_plugin_jit OR TARGET score_plugin_faust))
  # ENABLE_EXPORTS exports the static LLVM; a system libLLVM loaded by Mesa
  # would otherwise bind to it and run its static destructors on our objects.
  if(SCORE_ALLOCATOR STREQUAL "snmalloc")
    # The exported static C++ runtime must be versioned under a node of its
    # own: unversioned, a plug-in's GLIBCXX_* references bind to it, grow its
    # strings with the executable's hidden allocator and free them with
    # glibc's. No allocator can be interposed in this build anyway.
    set(SCORE_LINKER_SCRIPT "${SCORE_ROOT_SOURCE_DIR}/cmake/Deployment/Linux/AppImage/version")
  else()
    set(SCORE_LINKER_SCRIPT "${SCORE_ROOT_SOURCE_DIR}/cmake/Deployment/Linux/hide-llvm.version")
  endif()
endif()

if(SCORE_LINKER_SCRIPT)
  target_link_libraries(${APPNAME} PRIVATE "-Wl,--version-script,${SCORE_LINKER_SCRIPT}")
  set_property(TARGET ${APPNAME} APPEND PROPERTY LINK_DEPENDS "${SCORE_LINKER_SCRIPT}")
endif()

if(UNIX AND NOT APPLE AND NOT EMSCRIPTEN AND NOT ANDROID
   AND (TARGET score_plugin_jit OR TARGET score_plugin_faust))
  # The SDK's Qt links fontconfig, freetype, harfbuzz and expat statically.
  # Exported, those copies would interpose the host's: a libfreetype.so loaded
  # later (GL driver, GTK dialog, plug-in) would run with our symbols mixed
  # into its own. No-op when the archives are not part of the link.
  target_link_options(${APPNAME} PRIVATE
    "LINKER:--exclude-libs,libfontconfig.a:libfreetype.a:libharfbuzz.a:libexpat.a")
endif()

if(APPLE)
    find_library(CFLIB CoreFoundation)
    find_library(FLIB Foundation)
    target_sources(${APPNAME} PRIVATE mac_main.m)
    target_link_libraries(${APPNAME} PRIVATE ${CFLIB} ${FLIB})
endif()

if(WIN32)
  # shell32: the AppUserModelID calls in main.cpp
  target_link_libraries(${APPNAME} PRIVATE ntdll shell32)
  if(SCORE_HAS_CPP_WINRT)
    target_link_libraries(${APPNAME} PRIVATE runtimeobject)
  endif()
endif()

if(IOS)
  find_library(COREFOUNDATION_LIBRARY CoreFoundation)
  find_library(COREAUDIO_LIBRARY CoreAudio)
  find_library(CORETEXT_LIBRARY CoreText)
  find_library(FOUNDATION_LIBRARY Foundation)
  find_library(ACCELERATE_LIBRARY Accelerate)
  find_library(AUDIOTOOLBOX_LIBRARY AudioToolbox)
  find_library(SECURITY_LIBRARY Security)
  find_library(MobileCoreServices_LIBRARY MobileCoreServices)
  find_library(SystemConfiguration_LIBRARY SystemConfiguration)
  find_library(CoreGraphics_LIBRARY CoreGraphics)
  find_library(UIKit_LIBRARY UIKit)

  get_target_property(QtCore_LIB ${QT_PREFIX}::Core LOCATION)
  get_filename_component(QT_LIB_FOLDER ${QtCore_LIB} DIRECTORY)
  find_library(qtharfbuzzng_LIBRARY NAMES qtharfbuzzng libqtharfbuzzng HINTS ${QT_LIB_FOLDER})
  find_library(qtfreetype_LIBRARY NAMES qtfreetype libqtfreetype HINTS ${QT_LIB_FOLDER})
  find_library(qtpcre_LIBRARY NAMES qtpcre libqtpcre HINTS ${QT_LIB_FOLDER})
  target_link_libraries(${APPNAME} PUBLIC ${qtharfbuzzng_LIBRARY} ${qtfreetype_LIBRARY} ${qtpcre_LIBRARY}
    ${CoreGraphics_LIBRARY} ${CORETEXT_LIBRARY} ${COREFOUNDATION_LIBRARY}
    ${COREAUDIO_LIBRARY} ${SECURITY_LIBRARY} ${FOUNDATION_LIBRARY}
    ${ACCELERATE_LIBRARY} ${AUDIOTOOLBOX_LIBRARY}
    ${MobileCoreServices_LIBRARY} ${SystemConfiguration_LIBRARY} ${UIKit_LIBRARY}
    )
endif()

find_path(FFTW_INCLUDE_DIR fftw3.h)
if(FFTW_INCLUDE_DIR)
  find_library(FFTW_LIBRARY fftw3)
  find_library(FFTW_THREADS_LIBRARY fftw3_threads)
  if(FFTW_THREADS_LIBRARY)
    set(FFTW_HAS_THREADS 1)
    target_include_directories(${APPNAME} PRIVATE ${FFTW_INCLUDE_DIR})
    target_link_libraries(${APPNAME} PRIVATE ${FFTW_THREADS_LIBRARY})
  elseif(FFTW_LIBRARY)
    if(MSVC)
      set(FFTW_HAS_THREADS 1)
    else()
      check_symbol_exists(fftw_make_planner_thread_safe ${FFTW_LIBRARY} FFTW_HAS_THREADS)
    endif()

    if(FFTW_HAS_THREADS)
      target_include_directories(${APPNAME} PRIVATE ${FFTW_INCLUDE_DIR})
      target_link_libraries(${APPNAME} PRIVATE ${FFTW_LIBRARY})
    endif()
  endif()
endif()
if(FFTW_HAS_THREADS)
  target_compile_definitions(${APPNAME} PRIVATE FFTW_HAS_THREADS=1)
endif()
setup_score_common_exe_features(${APPNAME})

if(UNIX AND NOT APPLE)
  if(NOT EXISTS "${CMAKE_BINARY_DIR}/run.sh")
      get_target_property(QtCore_LIB ${QT_PREFIX}::Core LOCATION)
      get_filename_component(QT_ROOT_FOLDER "${QtCore_LIB}" DIRECTORY)
      get_filename_component(QT_ROOT_FOLDER "${QT_ROOT_FOLDER}" ABSOLUTE)
      file(
        WRITE "${CMAKE_CURRENT_BINARY_DIR}/run.sh"
        "#!/bin/sh\nLD_LIBRARY_PATH=${QT_ROOT_FOLDER} ./ossia-score $@\n"
      )

      file(
        COPY "${CMAKE_CURRENT_BINARY_DIR}/run.sh"
        DESTINATION "${CMAKE_BINARY_DIR}"
        FILE_PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE
      )
  endif()
endif()

if(WIN32)
  install(
    TARGETS ${APPNAME}
    RUNTIME DESTINATION "${SCORE_BIN_INSTALL_DIR}"
    COMPONENT OssiaScore)
  install(
    TARGETS ${APPNAME}
    ARCHIVE DESTINATION lib
    COMPONENT Devel)
elseif(APPLE)
  # done in ScoreDeploymentOSX
else() # Linux
  install(
    TARGETS ${APPNAME}
    RUNTIME DESTINATION bin
    COMPONENT OssiaScore)
endif()

include(ScoreDevDesktopFile)
include(ScoreDeployment)

if(EMSCRIPTEN)
  qt_import_plugins(${APPNAME}
      INCLUDE Qt6::QWasmIntegrationPlugin
      EXCLUDE Qt6::QMinimalIntegrationPlugin
  )
  qt_finalize_executable(${APPNAME})
  # emscripten's EXPORTED_RUNTIME_METHODS is replace-not-merge: the LAST -s flag
  # on the link line wins outright. libremidi's Emscripten backend sets its own
  # list as a PUBLIC link option, which is linked after Qt's and dropped the
  # methods Qt's canvas needs (specialHTMLTargets/FS/callMain), so QScreen setup
  # threw "Cannot set properties of undefined (!outerscreen...)". Append the full
  # union (Qt + libremidi + HEAP views) onto libremidi's INTERFACE so the winning
  # list has everything every consumer needs.
  if(TARGET libremidi)
    target_link_options(libremidi INTERFACE
      "SHELL:-sEXPORTED_RUNTIME_METHODS=UTF16ToString,stringToUTF16,UTF8ToString,stringToUTF8,lengthBytesUTF8,JSEvents,specialHTMLTargets,FS,callMain,ENV,HEAPU8,HEAPF32,HEAP32,HEAPU32,HEAPF64")
  endif()

  if(SCORE_WASM_PRELOAD_LIBRARY)
    if(NOT IS_DIRECTORY "${SCORE_WASM_PRELOAD_LIBRARY}")
      message(FATAL_ERROR "SCORE_WASM_PRELOAD_LIBRARY: not a directory: ${SCORE_WASM_PRELOAD_LIBRARY}")
    endif()

    # There is nowhere to download the library from at runtime: the browser
    # cannot fetch github's codeload, which sends no CORS headers. Bake it into
    # the MEMFS image instead, at the path Library::Settings::Model computes for
    # the default package -- <DocumentsLocation>/<org>/<app>/packages/default.
    # --use-preload-cache keeps the package in IndexedDB, so only the first
    # visit pays for the download.
    target_link_options(${APPNAME} PRIVATE
      "SHELL:--preload-file ${SCORE_WASM_PRELOAD_LIBRARY}@/home/web_user/Documents/ossia/score/packages/default"
      "SHELL:--use-preload-cache")
  endif()

  enable_minimal_qt_plugins(${APPNAME} 1)
else()
  disable_qt_plugins(${APPNAME})
  enable_minimal_qt_plugins(${APPNAME} 1)
endif()
