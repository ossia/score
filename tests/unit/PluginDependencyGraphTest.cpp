// A blacklisted add-on is listed, for the package manager, without a plug-in:
// the dependency graph that orders the plug-ins at startup asked it for its
// requirements and crashed (SIGSEGV) before the application was up.

#include <score/plugins/Addon.hpp>

#include <core/plugin/PluginDependencyGraph.hpp>
#include <core/plugin/PluginManager.hpp>

#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QScopeGuard>
#include <QSettings>
#include <QTemporaryDir>

#include <algorithm>
#include <clocale>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>

namespace
{
struct FakePlugin final : score::Plugin_QtInterface
{
  FakePlugin(score::PluginKey k, std::vector<score::PluginKey> req = {})
      : m_key{k}
      , m_required{std::move(req)}
  {
  }
  score::PluginKey m_key;
  std::vector<score::PluginKey> m_required;
  score::PluginKey key() const override { return m_key; }
  std::vector<score::PluginKey> required() const override { return m_required; }
};

score::Addon addonOf(FakePlugin& p)
{
  score::Addon a;
  a.plugin = &p;
  a.key = p.key();
  return a;
}

const score::PluginKey first_key{"4cd4fd66-1c5a-4bd9-9a3c-6c2c8f1d8a01"};
const score::PluginKey second_key{"4cd4fd66-1c5a-4bd9-9a3c-6c2c8f1d8a02"};
const score::PluginKey blacklisted_key{"4cd4fd66-1c5a-4bd9-9a3c-6c2c8f1d8a03"};
const score::PluginKey dependent_key{"4cd4fd66-1c5a-4bd9-9a3c-6c2c8f1d8a04"};
const score::PluginKey other_dependent_key{"4cd4fd66-1c5a-4bd9-9a3c-6c2c8f1d8a05"};
const score::PluginKey independent_key{"4cd4fd66-1c5a-4bd9-9a3c-6c2c8f1d8a06"};
const score::PluginKey uses_independent_key{"4cd4fd66-1c5a-4bd9-9a3c-6c2c8f1d8a07"};

score::Addon blacklistedAddon()
{
  score::Addon a;
  a.key = blacklisted_key;
  a.enabled = false;
  return a;
}

std::vector<const score::Plugin_QtInterface*>
order(const score::PluginLoader::PluginDependencyGraph& g)
{
  std::vector<const score::Plugin_QtInterface*> res;
  for(const auto& a : g.sortedAddons())
    res.push_back(a.plugin);
  return res;
}

std::ptrdiff_t position(
    const std::vector<const score::Plugin_QtInterface*>& v,
    const score::Plugin_QtInterface* p)
{
  auto it = std::find(v.begin(), v.end(), p);
  return it == v.end() ? -1 : it - v.begin();
}
}

TEST_CASE("Add-ons without a plug-in are left out of the load order", "[plugins]")
{
  FakePlugin first{first_key};
  FakePlugin second{second_key, {first_key}};

  score::Addon blacklisted;
  blacklisted.key = blacklisted_key;
  blacklisted.enabled = false;

  const std::vector<score::Addon> addons{addonOf(second), blacklisted, addonOf(first)};
  score::PluginLoader::PluginDependencyGraph graph{addons};

  const auto& sorted = graph.sortedAddons();
  REQUIRE(sorted.size() == 2);
  CHECK(sorted[0].plugin == &first);
  CHECK(sorted[1].plugin == &second);
}

TEST_CASE("A blacklisted add-on in the library does not stop the startup", "[plugins]")
{
  score::test::prepare_test_environment(true);
  static int argc = 1;
  static char arg0[] = "plugin_dependency_graph_test";
  static char* argv[] = {arg0, nullptr};
  static auto* app = new QCoreApplication{argc, argv};
  (void)app;

  // As the package manager installs it: what score reads, its library is not
  // even opened as it is blacklisted
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  QJsonObject json{
      {"name", "Blacklisted"},
      {"key", "4cd4fd66-1c5a-4bd9-9a3c-6c2c8f1d8a03"},
      {score::addonArchitecture(), "score_test_blacklisted_addon.so"}};
  {
    QFile f{dir.filePath("localaddon.json")};
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(QJsonDocument{json}.toJson());
  }

  QSettings{}.setValue("PluginSettings/Blacklist", QStringList{"score_test_blacklisted_addon"});
  auto addon = score::PluginLoader::makeAddon(dir.path(), json, {});
  QSettings{}.remove("PluginSettings/Blacklist");

  REQUIRE(addon);
  CHECK(!addon->enabled);
  CHECK(addon->plugin == nullptr);

  FakePlugin first{first_key};
  const std::vector<score::Addon> addons{addonOf(first), *addon};
  score::PluginLoader::PluginDependencyGraph graph{addons};
  REQUIRE(graph.sortedAddons().size() == 1);
  CHECK(graph.sortedAddons()[0].plugin == &first);
}

// Leaving out an add-on whose requirement is not loaded removed its vertex
// from the graph while the indices of the others were still in use: the next
// add-ons were then attached to the wrong vertices, so that an add-on with no
// requirement at all was dropped while one requiring the blacklisted add-on
// was loaded.
TEST_CASE("The dependents of a blacklisted add-on are left out, and only them", "[plugins]")
{
  SECTION("two dependents, and an add-on that requires nothing")
  {
    FakePlugin dependent{dependent_key, {blacklisted_key}};
    FakePlugin other_dependent{other_dependent_key, {blacklisted_key}};
    FakePlugin independent{independent_key};
    const std::vector<score::Addon> addons{
        blacklistedAddon(), addonOf(dependent), addonOf(other_dependent),
        addonOf(independent)};
    score::PluginLoader::PluginDependencyGraph graph{addons};
    CHECK(order(graph) == std::vector<const score::Plugin_QtInterface*>{&independent});
  }

  SECTION("an unrelated add-on still comes after what it requires")
  {
    FakePlugin dependent{dependent_key, {blacklisted_key}};
    FakePlugin uses_independent{uses_independent_key, {independent_key}};
    FakePlugin independent{independent_key};
    const std::vector<score::Addon> addons{
        blacklistedAddon(), addonOf(dependent), addonOf(uses_independent),
        addonOf(independent)};
    score::PluginLoader::PluginDependencyGraph graph{addons};
    const auto o = order(graph);
    REQUIRE(o.size() == 2);
    CHECK(position(o, &independent) < position(o, &uses_independent));
    CHECK(position(o, &dependent) == -1);
  }

  SECTION("what requires a left-out add-on is left out too")
  {
    FakePlugin dependent{dependent_key, {blacklisted_key}};
    FakePlugin indirect{other_dependent_key, {dependent_key}};
    FakePlugin independent{independent_key};
    // The indirect dependent first: it is only known to be left out once its
    // requirement is
    const std::vector<score::Addon> addons{
        addonOf(indirect), blacklistedAddon(), addonOf(dependent),
        addonOf(independent)};
    score::PluginLoader::PluginDependencyGraph graph{addons};
    CHECK(order(graph) == std::vector<const score::Plugin_QtInterface*>{&independent});
  }

  SECTION("a requirement that is not installed at all")
  {
    FakePlugin dependent{dependent_key, {blacklisted_key}};
    FakePlugin independent{independent_key};
    FakePlugin uses_independent{uses_independent_key, {independent_key}};
    const std::vector<score::Addon> addons{
        addonOf(dependent), addonOf(uses_independent), addonOf(independent)};
    score::PluginLoader::PluginDependencyGraph graph{addons};
    const auto o = order(graph);
    REQUIRE(o.size() == 2);
    CHECK(position(o, &independent) < position(o, &uses_independent));
  }
}

TEST_CASE("Embedded plug-in loading preserves the host locale", "[plugins][locale]")
{
  const QLocale originalQt;
  const auto cleanup = qScopeGuard([&] { QLocale::setDefault(originalQt); });
  const QLocale french{QLocale::French};
  QLocale::setDefault(french);
  const auto lang = qgetenv("LANG");
  const std::string original = std::setlocale(LC_ALL, nullptr);
#if defined(LC_GLOBAL_LOCALE) && !defined(__EMSCRIPTEN__)
  const auto threadLocale = uselocale(nullptr);
#endif

  FakePlugin plugin{first_key};
  score::PluginLoader::PluginDependencyGraph graph{{addonOf(plugin)}};
  CHECK(QLocale() == french);
  CHECK(qgetenv("LANG") == lang);
  CHECK(std::string{std::setlocale(LC_ALL, nullptr)} == original);
#if defined(LC_GLOBAL_LOCALE) && !defined(__EMSCRIPTEN__)
  CHECK(uselocale(nullptr) == threadLocale);
#endif
}
