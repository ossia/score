// An add-on built without the SDK's allocator shim. It happens to contain
// the marker's text, but not in the allocator section: still refused.
#include <score/tools/AllocatorABI.hpp>

#if defined(_WIN32)
#define FIXTURE extern "C" __declspec(dllexport)
#else
#define FIXTURE extern "C" __attribute__((visibility("default")))
#endif

FIXTURE const char* unmarked_fixture_text()
{
  return SCORE_ALLOC_ABI_MARKER;
}
