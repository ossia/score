// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "IdentifiedObjectAbstract.hpp"

#include <atomic>

#include <wobjectimpl.h>
W_OBJECT_IMPL(IdentifiedObjectAbstract)
static std::atomic<int64_t> g_identifiedObjectsDestroyed{};

int64_t IdentifiedObjectAbstract::destroyedCount() noexcept
{
  return g_identifiedObjectsDestroyed.load(std::memory_order_relaxed);
}

IdentifiedObjectAbstract::~IdentifiedObjectAbstract()
{
  g_identifiedObjectsDestroyed.fetch_add(1, std::memory_order_relaxed);
  identified_object_destroyed(this);
}
