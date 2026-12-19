// score loads an add-on only if it was linked with the SDK's allocator shim,
// when its allocator requires it (SCORE_ALLOCATOR=snmalloc): the marker is
// read from the add-on's allocator section before the file is loaded.
#include <score/tools/AllocatorABIMarker.hpp>

#include <core/plugin/PluginManager.hpp>

#include <QString>

#include <catch2/catch_test_macros.hpp>

TEST_CASE("the allocator marker is read from the add-on's allocator section")
{
  CHECK(score::hasAllocatorABIMarker(QStringLiteral(SCORE_TEST_MARKED_ADDON)));
  CHECK_FALSE(score::hasAllocatorABIMarker(QStringLiteral(SCORE_TEST_UNMARKED_ADDON)));
  CHECK_FALSE(score::hasAllocatorABIMarker(QStringLiteral(SCORE_TEST_MARKED_ADDON ".missing")));
  CHECK_FALSE(score::hasAllocatorABIMarker(QStringLiteral(__FILE__)));
}

TEST_CASE("an add-on without the allocator marker is refused before loading")
{
  using namespace score::PluginLoader;
  const auto [plugin, error] = loadAddonLibrary(QStringLiteral(SCORE_TEST_UNMARKED_ADDON), {});
  CHECK(plugin == nullptr);
#if defined(SCORE_TEST_ALLOCATOR_REQUIRES_MARKER)
  CHECK(error == PluginLoadingError::AllocatorMismatch);
#else
  // Not a score plug-in, but this score does not require the marker.
  CHECK(error == PluginLoadingError::NotAPlugin);
#endif
}
