// score_alloc.dll, the allocator of score on Windows (SCORE_ALLOCATOR=snmalloc,
// src/app/Allocator/ScoreAllocatorWindows.cpp).
//
// One snmalloc heap for score.exe, the SDK's libc++.dll (rebuilt so that its
// operator new/delete exports forward here) and binary add-ons. operator
// new/delete are exported under their Itanium names (score_alloc.def); this
// header declares the C entry points, prefixed so that they never collide with
// UCRT's malloc family. cmake/score_alloc_shim.cpp maps a module's own
// malloc/free/... onto them.
#pragma once

#include <stddef.h>
#include <stdint.h>

#if defined(SCORE_ALLOC_BUILDING)
#define SCORE_ALLOC_API __declspec(dllexport)
#else
#define SCORE_ALLOC_API __declspec(dllimport)
#endif

#ifdef __cplusplus
extern "C" {
#endif

// free/realloc/msize accept pointers the UCRT heap allocated (_fullpath(NULL),
// _getcwd(NULL), memory from DLLs without the shim) and hand them to UCRT. The
// _aligned_* family hands foreign pointers to UCRT's _aligned_*: an UCRT
// _aligned_malloc block is not a valid free() argument.
SCORE_ALLOC_API void* score_alloc_malloc(size_t size);
SCORE_ALLOC_API void* score_alloc_calloc(size_t n, size_t size);
SCORE_ALLOC_API void* score_alloc_realloc(void* p, size_t size);
SCORE_ALLOC_API void score_alloc_free(void* p);
SCORE_ALLOC_API size_t score_alloc_msize(void* p);
SCORE_ALLOC_API void* score_alloc_recalloc(void* p, size_t n, size_t size);
SCORE_ALLOC_API void* score_alloc_expand(void* p, size_t size);
SCORE_ALLOC_API void* score_alloc_aligned_malloc(size_t size, size_t align);
SCORE_ALLOC_API void* score_alloc_aligned_realloc(void* p, size_t size, size_t align);
SCORE_ALLOC_API void*
score_alloc_aligned_recalloc(void* p, size_t n, size_t size, size_t align);
SCORE_ALLOC_API void score_alloc_aligned_free(void* p);
SCORE_ALLOC_API size_t score_alloc_aligned_msize(void* p, size_t align, size_t offset);
// _aligned_offset_*: UCRT's blocks (the CRT keeps a header before them);
// realloc/recalloc also accept a block of score_alloc_aligned_malloc.
SCORE_ALLOC_API void*
score_alloc_aligned_offset_malloc(size_t size, size_t align, size_t offset);
SCORE_ALLOC_API void*
score_alloc_aligned_offset_realloc(void* p, size_t size, size_t align, size_t offset);
SCORE_ALLOC_API void* score_alloc_aligned_offset_recalloc(
    void* p, size_t n, size_t size, size_t align, size_t offset);
// 1 if p is in score's heap. Any pointer.
SCORE_ALLOC_API int score_alloc_owns(const void* p);

struct score_alloc_statistics_t
{
  size_t forwarded_frees; // on the calling thread: foreign pointers handed to UCRT free/_aligned_free
  size_t forwarded_sizes; // on the calling thread: foreign pointers handed to UCRT _msize
  size_t kept_committed;  // ranges freed to the OS layer and kept committed
};
SCORE_ALLOC_API struct score_alloc_statistics_t score_alloc_statistics(void);

// For modules that do not link the import library (score_alloc_shim.cpp, the
// JIT): looked up in the loaded score_alloc.dll.
struct score_alloc_table
{
  uint32_t abi_version; // SCORE_ALLOC_TABLE_VERSION
  uint32_t struct_size; // sizeof(struct score_alloc_table)
  void* (*malloc)(size_t);
  void* (*calloc)(size_t, size_t);
  void* (*realloc)(void*, size_t);
  void (*free)(void*);
  size_t (*msize)(void*);
  void* (*recalloc)(void*, size_t, size_t);
  void* (*expand)(void*, size_t);
  void* (*aligned_malloc)(size_t, size_t);
  void* (*aligned_realloc)(void*, size_t, size_t);
  void* (*aligned_recalloc)(void*, size_t, size_t, size_t);
  void (*aligned_free)(void*);
  size_t (*aligned_msize)(void*, size_t, size_t);
  // Version 2
  int (*owns)(const void*);
  void* (*aligned_offset_malloc)(size_t, size_t, size_t);
  void* (*aligned_offset_realloc)(void*, size_t, size_t, size_t);
  void* (*aligned_offset_recalloc)(void*, size_t, size_t, size_t, size_t);
};
#define SCORE_ALLOC_TABLE_VERSION 2u
SCORE_ALLOC_API const struct score_alloc_table* score_alloc_get_table(void);

#ifdef __cplusplus
}
#endif
