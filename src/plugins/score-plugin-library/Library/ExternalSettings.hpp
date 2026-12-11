#pragma once
#include <score/plugins/InterfaceList.hpp>
#include <score/plugins/settingsdelegate/SettingsDelegateModel.hpp>

#include <QWidget>

#include <score_plugin_library_export.h>

#include <array>

namespace score
{
struct ApplicationContext;
}

namespace Library::External
{
enum class Service { Unsplash, Pexels, Shadertoy };

//! Session keys are kept in memory only.
class SCORE_PLUGIN_LIBRARY_EXPORT Model final : public score::SettingsDelegateModel
{
  W_OBJECT(Model)
public:
  Model(const UuidKey<score::SettingsDelegateFactory>&, QSettings&, const score::ApplicationContext&);

  QByteArray key(Service) const;
  bool hasDeploymentKey(Service) const;
  bool offlineCopiesAllowed() const;
  bool sessionOfflineCopiesAuthorized() const;

  void setSessionKey(Service, QByteArray);
  void setSessionOfflineCopiesAuthorized(bool);
  void changed() E_SIGNAL(SCORE_PLUGIN_LIBRARY_EXPORT, changed)

private:
  std::array<QByteArray, 3> m_deployment, m_session;
  bool m_deploymentOffline{}, m_sessionOffline{};
};

//! A settings page: apply() commits its edits, reload() discards them.
class SCORE_PLUGIN_LIBRARY_EXPORT Tab : public QWidget
{
public:
  using QWidget::QWidget;
  ~Tab() override;
  virtual void reload() = 0;
  virtual void apply() = 0;
};

class SCORE_PLUGIN_LIBRARY_EXPORT TabFactory : public score::InterfaceBase
{
  SCORE_INTERFACE(TabFactory, "c2f16094-0a69-43a8-ab16-bbe54c0590f7")
public:
  ~TabFactory() override;
  virtual QString name() const = 0;
  virtual Tab* make(const score::ApplicationContext&, QWidget* parent) const = 0;
};

class SCORE_PLUGIN_LIBRARY_EXPORT TabFactoryList final : public score::InterfaceList<TabFactory>
{
public:
  ~TabFactoryList() override;
};

class SCORE_PLUGIN_LIBRARY_EXPORT KeyTabFactory : public TabFactory
{
public:
  QString name() const final override;
  Tab* make(const score::ApplicationContext&, QWidget* parent) const final override;

protected:
  explicit KeyTabFactory(Service service) : m_service{service} { }

private:
  Service m_service;
};

class ShadertoyTabFactory final : public KeyTabFactory
{
  SCORE_CONCRETE("071ea9ae-0028-4f62-9ddc-a7b63abe62e6")
public:
  ShadertoyTabFactory() : KeyTabFactory{Service::Shadertoy} { }
};
}
