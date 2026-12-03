# The OpenVDB / NanoVDB readers (score-plugin-threedim, Threedim/Vdb) need zlib
# for the files compressed with it. They are compiled in the plug-in and again
# in the tests that reach them, as their symbols are hidden.
#
# score_vdb_use_zlib(<target> [sources of the target which include zlib.h])
#
# Without zlib the readers of the target refuse such a file by that name
# (THREEDIM_VDB_NO_ZLIB), instead of a link error or of a file that does not
# decompress. To be called where the target is made: what is set on its sources
# only holds in that directory.
function(score_vdb_use_zlib _target)
  find_package(ZLIB QUIET)
  if(TARGET ZLIB::ZLIB)
    target_link_libraries(${_target} PRIVATE ZLIB::ZLIB)
  elseif(TARGET zlib)
    # Fetched by spz
    target_link_libraries(${_target} PRIVATE zlib)
  else()
    target_compile_definitions(${_target} PRIVATE THREEDIM_VDB_NO_ZLIB)
    get_property(_warned GLOBAL PROPERTY SCORE_VDB_NO_ZLIB_WARNED)
    if(NOT _warned)
      set_property(GLOBAL PROPERTY SCORE_VDB_NO_ZLIB_WARNED TRUE)
      message(WARNING
        "zlib not found. OpenVDB and NanoVDB files compressed with zlib will "
        "not load (THREEDIM_VDB_NO_ZLIB).")
    endif()
    return()
  endif()

  if(MSVC)
    # The prebuilt sysroot's zconf.h includes <unistd.h> unconditionally: a
    # stub, for the files that include zlib.h, kept out of the unity sources so
    # that nothing else sees it.
    get_target_property(_sources ${_target} SOURCES)
    list(FILTER _sources INCLUDE REGEX "Vdb/Blosc\\.cpp$")
    list(APPEND _sources ${ARGN})
    if(_sources)
      set(_compat "${CMAKE_CURRENT_BINARY_DIR}/vdb-msvc-compat")
      file(WRITE "${_compat}/unistd.h" "#include <io.h>\n#include <process.h>\n")
      set_source_files_properties(${_sources} PROPERTIES
        SKIP_UNITY_BUILD_INCLUSION ON
        INCLUDE_DIRECTORIES "${_compat}")
    endif()
  endif()
endfunction()
