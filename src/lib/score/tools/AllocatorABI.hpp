#pragma once
// Allocation entry points of the score executable, for binary add-ons.
//
// An add-on built with the score SDK compiles cmake/score_alloc_shim.cpp,
// which defines malloc, free, operator new/delete, ... inside the add-on
// with hidden visibility and forwards them to this table. Objects then move
// between score and the add-on in both directions with one allocator,
// whichever allocator score was built with (SCORE_ALLOCATOR).
//
// Any change to this layout bumps the version in the symbol name and in
// SCORE_ALLOC_ABI_MARKER, so that an add-on built against another layout
// fails to load instead of corrupting the heap.
#include <stddef.h>
// __GLIBC__, which selects the Linux implementation in AllocatorABI.cpp and
// score_alloc_shim.cpp: <stddef.h> alone does not define it.
#if defined(__linux__) && __has_include(<features.h>)
#include <features.h>
#endif

#define SCORE_ALLOC_ABI_MARKER "SCORE-ALLOC-ABI:1;"
// The section of the add-on that holds the marker. A PE image keeps at most
// 8 characters of a section name.
#define SCORE_ALLOC_ABI_SECTION ".score_alloc_abi"
#define SCORE_ALLOC_ABI_SECTION_PE ".scalloc"

#ifdef __cplusplus
extern "C" {
#endif
typedef struct score_alloc_table_v1
{
  size_t size;

  void* (*malloc)(size_t);
  void (*free)(void*);
  void* (*calloc)(size_t, size_t);
  void* (*realloc)(void*, size_t);
  void* (*reallocarray)(void*, size_t, size_t);
  void* (*aligned_alloc)(size_t, size_t);
  int (*posix_memalign)(void**, size_t, size_t);
  void* (*memalign)(size_t, size_t);
  void* (*valloc)(size_t);
  void* (*pvalloc)(size_t);
  size_t (*malloc_usable_size)(void*);
  void (*free_sized)(void*, size_t);
  void (*free_aligned_sized)(void*, size_t, size_t);

  void* (*op_new)(size_t);
  void* (*op_new_array)(size_t);
  void* (*op_new_nothrow)(size_t, const void*);
  void* (*op_new_array_nothrow)(size_t, const void*);
  void* (*op_new_aligned)(size_t, size_t);
  void* (*op_new_array_aligned)(size_t, size_t);
  void* (*op_new_aligned_nothrow)(size_t, size_t, const void*);
  void* (*op_new_array_aligned_nothrow)(size_t, size_t, const void*);
  void (*op_delete)(void*);
  void (*op_delete_array)(void*);
  void (*op_delete_sized)(void*, size_t);
  void (*op_delete_array_sized)(void*, size_t);
  void (*op_delete_nothrow)(void*, const void*);
  void (*op_delete_array_nothrow)(void*, const void*);
  void (*op_delete_aligned)(void*, size_t);
  void (*op_delete_array_aligned)(void*, size_t);
  void (*op_delete_sized_aligned)(void*, size_t, size_t);
  void (*op_delete_array_sized_aligned)(void*, size_t, size_t);
  void (*op_delete_aligned_nothrow)(void*, size_t, const void*);
  void (*op_delete_array_aligned_nothrow)(void*, size_t, const void*);
} score_alloc_table_v1;

#if defined(_WIN32)
#if defined(SCORE_LIB_BASE_EXPORTS)
__declspec(dllexport)
#else
__declspec(dllimport)
#endif
#else
__attribute__((visibility("default")))
#endif
extern const score_alloc_table_v1 score_alloc_v1;
#ifdef __cplusplus
}
#endif
