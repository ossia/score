#include <Audio/Settings/Model.hpp>

#include <score/plugins/settingsdelegate/SettingsDelegateFactory.hpp>

#include <QComboBox>
#include <QSettings>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>

TEST_CASE(
    "Audio preferences save import tempo choices only on accept", "[audio][settings]")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    using Model = Audio::Settings::Model;
    const auto key = ctx.settings<Model>().concreteKey();
    const auto* factories
        = ctx.components.findInterfaces<score::SettingsDelegateFactoryList>();
    REQUIRE(factories);
    auto* factory = factories->get(key);
    REQUIRE(factory);

    const auto stored = QStringLiteral("Audio/PreferStoredTempo");
    const auto filename = QStringLiteral("Audio/PreferFilenameTempo");
    QSettings settings;
    settings.remove(stored);
    settings.remove(filename);
    enum Choice
    {
      Filename,
      Grid,
      Stored,
      Both
    };
    const auto edit
        = [&](Choice initial, Choice choice, bool accept, bool revert = false) {
      CAPTURE(initial, choice, accept, revert);
      Model model{key, settings, ctx};
      const auto check = [&](Choice expected) {
        CHECK(model.getPreferStoredTempo() == (expected == Stored || expected == Both));
        CHECK(
            model.getPreferFilenameTempo()
            == (expected == Filename || expected == Both));
        CHECK(QSettings{}.value(stored).toBool() == model.getPreferStoredTempo());
        CHECK(QSettings{}.value(filename).toBool() == model.getPreferFilenameTempo());
      };
      REQUIRE(settings.contains(stored));
      REQUIRE(settings.contains(filename));
      check(initial);
      std::unique_ptr<score::GlobalSettingsView> view{factory->makeView()};
      std::unique_ptr<QWidget> page{view->getWidget()};
      std::unique_ptr<score::GlobalSettingsPresenter> presenter{
          factory->makePresenter(model, *view, nullptr)};
      auto* combo = page->findChild<QComboBox*>(QStringLiteral("LoopImportTempo"));
      REQUIRE(combo);
      REQUIRE(combo->count() == 3);
      CHECK_FALSE(combo->toolTip().isEmpty());
      const int index = initial == Both ? Stored : initial;
      REQUIRE(combo->currentIndex() == index);
      combo->setCurrentIndex(choice);
      if(revert)
        combo->setCurrentIndex(index);
      check(initial);
      if(accept)
        presenter->on_accept();
      else
        presenter->on_reject();
      check(accept && !revert ? choice : initial);
    };

    edit(Filename, Stored, false);
    edit(Filename, Stored, true, true);
    edit(Filename, Grid, true);
    edit(Grid, Filename, false);
    edit(Grid, Stored, true);
    edit(Stored, Filename, true, true);
    edit(Stored, Filename, true);

    // Prior versions allowed both preferences. Preserve the filename fallback
    // when the user returns to the original stored choice before accepting.
    settings.setValue(stored, true);
    edit(Both, Grid, true, true);
    edit(Both, Grid, true);
    edit(Grid, Filename, true);
  });
}
