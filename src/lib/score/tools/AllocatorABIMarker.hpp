#pragma once
#include <score_lib_base_export.h>

class QString;

namespace score
{
/**
 * Whether the ELF or PE file at path carries SCORE_ALLOC_ABI_MARKER in its
 * allocator section (SCORE_ALLOC_ABI_SECTION), i.e. was linked with the score
 * SDK's allocator shim (cmake/score_alloc_shim.cpp). Reads the headers and
 * that section only, never maps the whole file.
 */
SCORE_LIB_BASE_TEST_EXPORT
bool hasAllocatorABIMarker(const QString& path) noexcept;
}
