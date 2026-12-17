# SCORE_ALLOCATOR=snmalloc on Windows: score.exe imports score_alloc.dll and
# exports no allocator, score_alloc.dll exports the 20 operator new/delete,
# and the libc++.dll score runs with forwards them to it: a stock one would
# grow score's strings out of line and free them with UCRT.
# cmake -DEXE=... -DDLL=... -DLIBCXX=... -DREADOBJ=llvm-readobj -P AllocatorExportsWindows.cmake
foreach(v EXE DLL LIBCXX READOBJ)
  if(NOT ${v})
    message(FATAL_ERROR "${v} not set")
  endif()
endforeach()

execute_process(COMMAND "${READOBJ}" --coff-imports "${EXE}"
                OUTPUT_VARIABLE exe_imports RESULT_VARIABLE rc)
if(rc)
  message(FATAL_ERROR "llvm-readobj --coff-imports ${EXE} failed")
endif()
if(NOT exe_imports MATCHES "Name: score_alloc\\.dll")
  message(FATAL_ERROR "${EXE} does not import score_alloc.dll")
endif()

execute_process(COMMAND "${READOBJ}" --coff-exports "${EXE}" OUTPUT_VARIABLE exe_exports)
string(REGEX MATCHALL "Name: [^\n]+" exe_names "${exe_exports}")
set(leaked "")
foreach(n IN LISTS exe_names)
  if(n MATCHES "^Name: (malloc|free|calloc|realloc|_msize|_aligned_[a-z]+|_Zn[wa]y.*|_Zd[la]Pv.*)$")
    list(APPEND leaked "${n}")
  endif()
endforeach()
if(leaked)
  message(FATAL_ERROR "${EXE} exports allocator symbols: ${leaked}")
endif()

execute_process(COMMAND "${READOBJ}" --coff-exports "${DLL}" OUTPUT_VARIABLE dll_exports)
string(REGEX MATCHALL "Name: _Z(n[wa]y|d[la]Pv)[^\n]*" ops "${dll_exports}")
list(LENGTH ops n_ops)
if(NOT n_ops EQUAL 20)
  message(FATAL_ERROR "score_alloc.dll exports ${n_ops} operator new/delete, expected 20")
endif()
if(NOT dll_exports MATCHES "Name: score_alloc_get_table")
  message(FATAL_ERROR "score_alloc.dll does not export score_alloc_get_table")
endif()
execute_process(COMMAND "${READOBJ}" --coff-exports "${LIBCXX}" OUTPUT_VARIABLE cxx_exports)
set(unforwarded "")
foreach(op _Znwy _Znay _ZnwySt11align_val_t _ZnaySt11align_val_t
           _ZdlPv _ZdaPv _ZdlPvy _ZdaPvy _ZdlPvRKSt9nothrow_t _ZdaPvRKSt9nothrow_t
           _ZdlPvSt11align_val_t _ZdaPvSt11align_val_t
           _ZdlPvySt11align_val_t _ZdaPvySt11align_val_t
           _ZdlPvSt11align_val_tRKSt9nothrow_t _ZdaPvSt11align_val_tRKSt9nothrow_t)
  if(NOT cxx_exports MATCHES "Name: ${op}\r?\n[ \t]*ForwardedTo: score_alloc\\.${op}\r?\n")
    list(APPEND unforwarded ${op})
  endif()
endforeach()
if(unforwarded)
  message(FATAL_ERROR "${LIBCXX} does not forward ${unforwarded} to score_alloc.dll")
endif()
message(STATUS "score.exe imports score_alloc.dll, exports no allocator; score_alloc.dll: 20 operators; ${LIBCXX} forwards them")
