// A stand-in for a plug-in: everything here binds to the system allocator,
// with or without RTLD_DEEPBIND.
#include <stdlib.h>
#include <string.h>

int fixture_strdup_free(void)
{
  char* s = strdup("allocated by libc");
  if(!s)
    return 1;
  free(s);
  return 0;
}

void* fixture_malloc(size_t n)
{
  return malloc(n);
}

void fixture_free(void* p)
{
  free(p);
}
