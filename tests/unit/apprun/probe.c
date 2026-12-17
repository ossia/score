/* Takes the place of ossia-score in the AppDir of StartScriptTest.cpp.
 * probe <library>: exits with 42 when the library loads and works, 3 when
 * dlopen refuses it. */
#include <dlfcn.h>
#include <stdio.h>

int main(int argc, char** argv)
{
  if(argc != 2)
    return 1;

  void* lib = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
  if(!lib)
  {
    fprintf(stderr, "%s\n", dlerror());
    return 3;
  }

  int (*f)(void) = (int (*)(void))dlsym(lib, "score_test_tls_library");
  return f ? f() : 1;
}
