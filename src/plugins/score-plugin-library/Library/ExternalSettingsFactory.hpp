#pragma once
#include <Library/ExternalSettings.hpp>

#include <score/plugins/settingsdelegate/SettingsDelegateFactory.hpp>

#include <QTabWidget>

namespace Library::External
{
class UnsplashTabFactory final : public KeyTabFactory
{
  SCORE_CONCRETE("8d07f743-42ea-42c6-b909-200efb24e134")
public:
  UnsplashTabFactory() : KeyTabFactory{Service::Unsplash} { }
};

class PexelsTabFactory final : public KeyTabFactory
{
  SCORE_CONCRETE("8ca401ca-4128-4647-94b6-87a83858b59f")
public:
  PexelsTabFactory() : KeyTabFactory{Service::Pexels} { }
};

class Pages final : public QTabWidget
{
public:
  explicit Pages(QWidget* general);
  void finish(bool accept);

private:
  void showEvent(QShowEvent*) override;
  bool m_editing{};
};

class Factory final : public score::SettingsDelegateFactory
{
  SCORE_CONCRETE("504caa80-db9d-410d-8677-f7045d962856")
  std::unique_ptr<score::SettingsDelegateModel>
  makeModel(QSettings& settings, const score::ApplicationContext& ctx) override
  {
    return std::make_unique<Model>(concreteKey(), settings, ctx);
  }
  score::GlobalSettingsView* makeView() override { return nullptr; }
  score::GlobalSettingsPresenter* makePresenter_impl(
      score::SettingsDelegateModel&, score::GlobalSettingsView&, QObject*) override
  {
    return nullptr;
  }
};
}
