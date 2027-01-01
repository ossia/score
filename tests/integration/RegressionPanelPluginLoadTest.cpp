// Regression test for f0d3ad966 — "core: also guard the loadPluginData
// panel-instantiation path against null".
//
// GUIApplicationInterface::registerPlugin instantiates every PanelDelegate-
// Factory a plugin exposes. A factory returning nullptr (declining) had its
// result dereferenced (p->setModel) and pushed into the panels list — the same
// defect as registerPanel, on the plugin-loading path. The fix warns and
// continues.
//
// We feed a fake plugin whose only GUI factory is a declining
// PanelDelegateFactory through the real registerPlugin path. Without the fix
// this dies with SIGSEGV inside registerPlugin; with it, no null panel is
// stored. The panel-instantiation loop only runs when the presenter has a
// view, so this uses the GUI application (hidden window; needs a display).

#include <score_test/App.hpp>

#include <score/plugins/InterfaceList.hpp>
#include <score/plugins/panel/PanelDelegate.hpp>
#include <score/plugins/panel/PanelDelegateFactory.hpp>
#include <score/plugins/qt_interfaces/FactoryInterface_QtInterface.hpp>
#include <score/plugins/qt_interfaces/PluginRequirements_QtInterface.hpp>

#include <core/application/ApplicationInterface.hpp>
#include <core/application/ApplicationLocale.hpp>
#include <core/application/MinimalApplication.hpp>

#include <QApplication>

#include <catch2/catch_test_macros.hpp>

namespace
{
// A panel factory that declines: make() returns nullptr.
class DecliningPanelFactory final : public score::PanelDelegateFactory
{
  SCORE_CONCRETE("786eebf1-6bd0-47a7-b532-936eeabf079e")

  std::unique_ptr<score::PanelDelegate>
  make(const score::GUIApplicationContext& ctx) override
  {
#if defined(__linux__)
    uselocale(LC_GLOBAL_LOCALE);
#endif
    return nullptr;
  }
};

// A minimal plugin exposing only that factory.
class FakePanelPlugin final
    : public score::Plugin_QtInterface
    , public score::FactoryInterface_QtInterface
{
public:
  score::PluginKey key() const override
  {
    return score::PluginKey::fromString(
        QStringLiteral("4dc0322f-52d2-4856-8059-20f3369f7f69"));
  }

#if defined(__linux__)
  // Core and GUI factories of the same add-on run in succession. A change in
  // the former must not reach the latter, even at runtime (JIT registration).
  const locale_t expected = uselocale(nullptr);
  mutable bool checkedLocale{};
  std::vector<score::InterfaceBase*> factories(
      const score::ApplicationContext&, const score::InterfaceKey& key) const override
  {
    if(key == score::PanelDelegateFactory::static_interfaceKey())
      uselocale(LC_GLOBAL_LOCALE);
    return {};
  }
#endif

  std::vector<score::InterfaceBase*> guiFactories(
      const score::GUIApplicationContext& ctx,
      const score::InterfaceKey& factory_key) const override
  {
    if(factory_key == score::PanelDelegateFactory::static_interfaceKey())
    {
#if defined(__linux__)
      CHECK(uselocale(nullptr) == expected);
      checkedLocale = true;
#endif
      return {new DecliningPanelFactory};
    }
    return {};
  }
};
}

TEST_CASE(
    "A declining panel factory loaded through registerPlugin does not store a "
    "null panel",
    "[integration][regression][panels][gui]")
{
  score::test::prepare_test_environment(/*headless=*/false);
  const score::ApplicationLocale locale;

  static int argc = 1;
  static char arg0[] = "score-test";
  static char* argv[] = {arg0, nullptr};
  score::MinimalGUIApplication app{argc, argv, /*show=*/false};
  locale.afterQt();
  QApplication::processEvents();

  auto& components = app.componentsData();
  const std::size_t panels_before = components.panels.size();

  FakePanelPlugin plugin;
  // Without the fix: null deref (p->setModel) inside registerPlugin.
  app.registerPlugin(plugin);
#if defined(__linux__)
  CHECK(plugin.checkedLocale);
  CHECK(plugin.expected != LC_GLOBAL_LOCALE);
  CHECK(uselocale(nullptr) == plugin.expected);
#endif

  // With the fix: the declining factory added no panel...
  CHECK(components.panels.size() == panels_before);
  // ...and every stored panel is valid (no null slot for later iterations).
  for(auto& panel : components.panels)
    CHECK(panel != nullptr);

  score::test::close_all_documents(app.context());
  QApplication::processEvents();
}
