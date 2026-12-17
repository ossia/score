// A stand-in for a plug-in or a framework on macOS: its C malloc family is
// the system's, its operator new/delete are whatever dyld binds.
#include <cstdio>
#include <cstdlib>
#include <cstring>

#define FIXTURE extern "C" __attribute__((visibility("default")))

FIXTURE void* fixture_malloc(std::size_t n)
{
  return std::malloc(n);
}

FIXTURE void fixture_free(void* p)
{
  std::free(p);
}

FIXTURE void* fixture_realloc(void* p, std::size_t n)
{
  return std::realloc(p, n);
}

FIXTURE std::size_t fixture_malloc_size(const void* p);
#include <malloc/malloc.h>
FIXTURE std::size_t fixture_malloc_size(const void* p)
{
  return malloc_size(p);
}

// getline grows the caller's buffer with the system realloc.
FIXTURE long fixture_getline(char** line, std::size_t* cap, const char* text)
{
  FILE* f = fmemopen(const_cast<char*>(text), std::strlen(text), "r");
  if(!f)
    return -1;
  const long n = getline(line, cap, f);
  std::fclose(f);
  return n;
}

FIXTURE char* fixture_new(std::size_t n)
{
  return new char[n];
}

FIXTURE void fixture_delete(char* p)
{
  delete[] p;
}
