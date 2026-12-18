#pragma once

#include <Library/ExternalSettings.hpp>
#include <Library/LibrarySettings.hpp>

#include <ossia/detail/algorithms.hpp>

#include <core/settings/SettingsPresenter.hpp>
#include <score/application/GUIApplicationContext.hpp>

#include <QPushButton>
#include <QTabWidget>

#include <catch2/catch_test_macros.hpp>

namespace score::test
{
// The GUI test application loads the real models and factories but does not
// build a Settings window. Install the library delegates as the host does.
struct LibrarySettingsDialog
{
  SettingsView<SettingsDelegateModel> window{nullptr};
  SettingsPresenter<SettingsDelegateModel> controller{&window, nullptr};
  QDialogButtonBox* buttons{};
  QTabWidget* tabs{};

  explicit LibrarySettingsDialog(const GUIApplicationContext& ctx)
  {
    for(auto* model : std::array<SettingsDelegateModel*, 2>{
            &ctx.settings<Library::Settings::Model>(), &ctx.settings<Library::External::Model>()})
    {
      auto* factory = ctx.interfaces<SettingsDelegateFactoryList>().get(model->concreteKey());
      REQUIRE(factory);
      if(auto* view = factory->makeView())
      {
        controller.addSettingsPresenter(factory->makePresenter(*model, *view, &controller));
        window.addSettingsView(view);
      }
    }
    CHECK_FALSE(window.setCurrentSettings("External Libraries"));
    REQUIRE(window.setCurrentSettings("Library"));
    window.show();
    tabs = window.findChild<QTabWidget*>("librarySettingsTabs");
    buttons = window.findChild<QDialogButtonBox*>();
    REQUIRE(tabs);
    REQUIRE(buttons);
    CHECK(tabs->tabText(tabs->currentIndex()) == "General");
  }

  QWidget* select(const QString& name)
  {
    for(int i = 0; i < tabs->count(); ++i)
      if(tabs->tabText(i) == name)
      {
        tabs->setCurrentIndex(i);
        REQUIRE(tabs->currentWidget()->isVisible());
        return tabs->currentWidget();
      }
    FAIL("Missing Library settings tab: " << name.toStdString());
    return nullptr;
  }
};
}
