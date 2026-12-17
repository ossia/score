// score loads an add-on only if it was linked with the SDK's allocator shim,
// when its allocator requires it (SCORE_ALLOCATOR=snmalloc): the marker is
// read from the add-on's allocator section before the file is loaded.
#include <score/tools/AllocatorABIMarker.hpp>

#include <core/plugin/PluginManager.hpp>

#include <QCoreApplication>
#include <QFileInfo>
#include <QSettings>
#include <QString>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>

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

TEST_CASE("a blacklisted add-on is reported as such, whatever its allocator marker")
{
  score::test::prepare_test_environment(true);
  static int argc = 1;
  static char arg0[] = "addon_allocator_marker_test";
  static char* argv[] = {arg0, nullptr};
  static auto* app = new QCoreApplication{argc, argv};
  (void)app;

  // The package manager lists it, without a plug-in, so that it can be
  // enabled again: refusing it for its allocator would drop it from the list.
  using namespace score::PluginLoader;
  const QString unmarked = QStringLiteral(SCORE_TEST_UNMARKED_ADDON);
  QSettings{}.setValue(
      "PluginSettings/Blacklist", QStringList{QFileInfo{unmarked}.completeBaseName()});
  const auto [plugin, error] = loadAddonLibrary(unmarked, {});
  QSettings{}.remove("PluginSettings/Blacklist");
  CHECK(plugin == nullptr);
  CHECK(error == PluginLoadingError::Blacklisted);
}
