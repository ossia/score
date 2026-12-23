#include <Audio/Settings/Model.hpp>

#include <score/plugins/settingsdelegate/SettingsDelegateFactory.hpp>

#include <QCheckBox>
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

    const auto edit = [&](const QString& name, bool initial, int clicks, bool accept) {
      const auto setting = QStringLiteral("Audio/") + name;
      QSettings settings;
      Model model{key, settings, ctx};
      const auto preference = [&] {
        return name == QStringLiteral("PreferStoredTempo")
                   ? model.getPreferStoredTempo()
                   : model.getPreferFilenameTempo();
      };
      REQUIRE(preference() == initial);
      REQUIRE(settings.contains(setting));
      std::unique_ptr<score::GlobalSettingsView> view{factory->makeView()};
      std::unique_ptr<QWidget> page{view->getWidget()};
      std::unique_ptr<score::GlobalSettingsPresenter> presenter{
          factory->makePresenter(model, *view, nullptr)};
      auto* toggle = page->findChild<QCheckBox*>(name);
      REQUIRE(toggle);
      CHECK_FALSE(toggle->text().isEmpty());
      CHECK_FALSE(toggle->toolTip().isEmpty());
      REQUIRE(toggle->isChecked() == initial);
      for(int i = 0; i < clicks; ++i)
        toggle->click();
      CHECK(preference() == initial);
      CHECK(settings.value(setting).toBool() == initial);
      if(accept)
        presenter->on_accept();
      else
        presenter->on_reject();
      const bool expected = accept && clicks == 1 ? !initial : initial;
      CHECK(preference() == expected);
      CHECK(QSettings{}.value(setting).toBool() == expected);
    };

    for(const auto& name :
        {QStringLiteral("PreferStoredTempo"), QStringLiteral("PreferFilenameTempo")})
    {
      CAPTURE(name);
      QSettings{}.remove(QStringLiteral("Audio/") + name);
      edit(name, false, 1, false);
      edit(name, false, 2, true); // Back to the original choice cancels the queued edit.
      edit(name, false, 1, true);
      edit(name, true, 1, true);
    }
  });
}
