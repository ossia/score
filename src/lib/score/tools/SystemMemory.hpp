#pragma once
#include <score_lib_base_export.h>

#include <cstdint>

namespace score
{
//! The bytes of physical memory of the machine, 0 when the system does not say.
//! In a browser: the most the page can use.
SCORE_LIB_BASE_EXPORT
uint64_t physicalMemory() noexcept;
}
