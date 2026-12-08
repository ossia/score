#pragma once
#include <score/plugins/ProjectSettings/ProjectSettingsFactory.hpp>
#include <score/plugins/ProjectSettings/ProjectSettingsModel.hpp>
#include <score/plugins/ProjectSettings/ProjectSettingsPresenter.hpp>
#include <score/plugins/ProjectSettings/ProjectSettingsView.hpp>
#include <score/plugins/settingsdelegate/SettingsDelegateModel.hpp>
#include <score/plugins/settingsdelegate/SettingsDelegatePresenter.hpp>
#include <score/plugins/settingsdelegate/SettingsDelegateView.hpp>

#include <ossia/sync/smpte.hpp>

#include <score_plugin_sync_export.h>

#include <verdigris>

class QComboBox;
class QLineEdit;
namespace score
{
class FormWidget;
}
namespace Sync::ProjectSettings
{
class Model;
}

UUID_METADATA(
    , score::DocumentPluginFactory, Sync::ProjectSettings::Model,
    "6c1f2e8a-4d7b-4a39-9e0c-5b8d2f7a1c43")

namespace Sync::ProjectSettings
{
/**
 * The document's timecode: its frame rate, and the timecode of its start.
 * score:/smpte shows the position from it, and choosing a clock in the
 * transport toolbar maps that clock's start timecode onto the root's start.
 */
class SCORE_PLUGIN_SYNC_EXPORT Model final : public score::ProjectSettingsModel
{
  W_OBJECT(Model)
  SCORE_SERIALIZE_FRIENDS
  MODEL_METADATA_IMPL(Model)

  QString m_FrameRate{QStringLiteral("25")};
  QString m_StartTimecode{QStringLiteral("00:00:00:00")};

public:
  Model(const score::DocumentContext&, QObject* parent);
  ~Model() override;

  template <typename Impl>
  Model(const score::DocumentContext& ctx, Impl& vis, QObject* parent)
      : score::ProjectSettingsModel{ctx, vis, parent}
  {
    vis.writeTo(*this);
  }

  ossia::sync::frame_rate rate() const noexcept;
  //! Seconds: the timecode of the start of the root interval
  double startOffset() const noexcept;

  SCORE_SETTINGS_PARAMETER_HPP(SCORE_PLUGIN_SYNC_EXPORT, QString, FrameRate)
  SCORE_SETTINGS_PARAMETER_HPP(SCORE_PLUGIN_SYNC_EXPORT, QString, StartTimecode)
};

SCORE_SETTINGS_PARAMETER(Model, FrameRate)
SCORE_SETTINGS_PARAMETER(Model, StartTimecode)

class SCORE_PLUGIN_SYNC_EXPORT View final : public score::ProjectSettingsView
{
  W_OBJECT(View)
public:
  View();

  void setFrameRate(QString);
  void FrameRateChanged(QString arg) E_SIGNAL(SCORE_PLUGIN_SYNC_EXPORT, FrameRateChanged, arg)
  void setStartTimecode(QString);
  void StartTimecodeChanged(QString arg)
      E_SIGNAL(SCORE_PLUGIN_SYNC_EXPORT, StartTimecodeChanged, arg)

private:
  QWidget* getWidget() override;
  score::FormWidget* m_widg{};
  QComboBox* m_rate{};
  QLineEdit* m_start{};
};

class Presenter final : public score::ProjectSettingsPresenter
{
public:
  using model_type = Model;
  using view_type = View;
  Presenter(Model&, View&, QObject* parent);

private:
  QString settingsName() override;
  QIcon settingsIcon() override;
};

SCORE_DECLARE_PROJECTSETTINGS_FACTORY(
    Factory, Model, Presenter, View, "6c1f2e8a-4d7b-4a39-9e0c-5b8d2f7a1c43")
}
