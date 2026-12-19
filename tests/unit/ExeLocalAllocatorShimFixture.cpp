// A stand-in for a binary add-on built with the score SDK: linked with
// cmake/score_alloc_shim.cpp, its own malloc family (and on Linux its
// operator new/delete) is score's. Uses no C++ runtime, so that on Windows it
// also loads into a process without libc++.dll / score_alloc.dll.
#include <stddef.h>

#if defined(_WIN32)
#define FIXTURE extern "C" __declspec(dllexport)
#else
#define FIXTURE extern "C" __attribute__((visibility("default")))
#endif

extern "C" {
void* malloc(size_t);
void* realloc(void*, size_t);
void free(void*);
#if defined(_WIN32)
size_t _msize(void*);
void* _aligned_offset_malloc(size_t, size_t, size_t);
void* _aligned_offset_realloc(void*, size_t, size_t, size_t);
void _aligned_free(void*);
#endif
}

FIXTURE void* shim_fixture_malloc(size_t n)
{
  return malloc(n);
}
FIXTURE void* shim_fixture_realloc(void* p, size_t n)
{
  return realloc(p, n);
}
FIXTURE void shim_fixture_free(void* p)
{
  free(p);
}
#if defined(_WIN32)
FIXTURE size_t shim_fixture_msize(void* p)
{
  return _msize(p);
}
FIXTURE void* shim_fixture_aligned_offset_malloc(size_t n, size_t a, size_t o)
{
  return _aligned_offset_malloc(n, a, o);
}
FIXTURE void* shim_fixture_aligned_offset_realloc(void* p, size_t n, size_t a, size_t o)
{
  return _aligned_offset_realloc(p, n, a, o);
}
FIXTURE void shim_fixture_aligned_free(void* p)
{
  _aligned_free(p);
}
#else
FIXTURE char* shim_fixture_new(size_t n)
{
  return new char[n];
}
FIXTURE void shim_fixture_delete(char* p)
{
  delete[] p;
}
#endif
