// A stand-in for a Pd external: its malloc, realloc and free bind to the C
// library (glibc, libmalloc, UCRT), as a .pd_linux / .dll loaded at run time
// does.
#include <stdlib.h>

#if defined(_WIN32)
#define PD_TEST_EXPORT __declspec(dllexport)
#else
#define PD_TEST_EXPORT __attribute__((visibility("default")))
#endif

PD_TEST_EXPORT void* pd_test_external_malloc(size_t n) { return malloc(n); }
PD_TEST_EXPORT void* pd_test_external_realloc(void* p, size_t n) { return realloc(p, n); }
PD_TEST_EXPORT void pd_test_external_free(void* p) { free(p); }
