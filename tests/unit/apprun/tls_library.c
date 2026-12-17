/* Needs 4 KiB of static TLS: more than glibc has left by default. */
static __thread volatile char storage[4096]
    __attribute__((tls_model("initial-exec")));

__attribute__((visibility("default"))) int score_test_tls_library(void)
{
  storage[sizeof(storage) - 1] = 42;
  return storage[sizeof(storage) - 1];
}
