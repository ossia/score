# SCORE_ALLOCATOR=snmalloc (Linux): the executable must not load a shared C++
# runtime, whose out-of-line members would grow and free the executable's
# blocks with the system allocator.
# cmake -DBINARY=<executable> -DREADELF=<readelf> -P ScoreCheckStaticCxxRuntime.cmake
if(NOT BINARY OR NOT READELF)
  message(FATAL_ERROR "BINARY and READELF must be set")
endif()
execute_process(COMMAND "${READELF}" -d "${BINARY}"
                OUTPUT_VARIABLE _dynamic RESULT_VARIABLE _rc)
if(_rc)
  message(FATAL_ERROR "${READELF} -d ${BINARY} failed")
endif()
string(REGEX MATCHALL "\\(NEEDED\\)[^\n]*\\[lib(std)?c\\+\\+\\.so[^]]*\\]" _needed "${_dynamic}")
if(_needed)
  message(FATAL_ERROR
    "${BINARY} links a shared C++ runtime (${_needed}): SCORE_ALLOCATOR=snmalloc needs a static one.")
endif()
