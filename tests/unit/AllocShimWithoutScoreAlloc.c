/* An add-on linked with the SDK's allocator shim, loaded by a program whose
   runtime has no score_alloc.dll (a stock llvm-mingw libc++, or no C++ at
   all): its malloc family is UCRT's, as it would be without the shim. */
#include <windows.h>

#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char** argv)
{
  if(argc < 2)
    return 2;
  if(GetModuleHandleA("score_alloc.dll"))
  {
    fprintf(stderr, "score_alloc.dll is loaded: not the case under test\n");
    return 2;
  }
  HMODULE lib = LoadLibraryA(argv[1]);
  if(!lib)
    return 2;
  typedef void* (*malloc_fn)(size_t);
  typedef void* (*realloc_fn)(void*, size_t);
  typedef void (*free_fn)(void*);
  malloc_fn lib_malloc = (malloc_fn)(void*)GetProcAddress(lib, "shim_fixture_malloc");
  realloc_fn lib_realloc = (realloc_fn)(void*)GetProcAddress(lib, "shim_fixture_realloc");
  free_fn lib_free = (free_fn)(void*)GetProcAddress(lib, "shim_fixture_free");
  if(!lib_malloc || !lib_realloc || !lib_free)
    return 2;

  /* The add-on's blocks are UCRT's: UCRT sizes, grows and frees them. */
  char* p = (char*)lib_malloc(64);
  if(!p || _msize(p) != 64)
    return 1;
  strcpy(p, "addon");
  p = (char*)realloc(p, 4096);
  if(!p || strcmp(p, "addon") != 0)
    return 1;
  free(p);

  /* And the program's go to the add-on. */
  char* q = (char*)malloc(16);
  strcpy(q, "host");
  q = (char*)lib_realloc(q, 1 << 16);
  if(!q || strcmp(q, "host") != 0)
    return 1;
  lib_free(q);
  puts("ok");
  return 0;
}
