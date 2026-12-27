#pragma once
#include <score/plugins/settingsdelegate/SettingsDelegateFactory.hpp>
#include <score/plugins/settingsdelegate/SettingsDelegateModel.hpp>
#include <score/plugins/settingsdelegate/SettingsDelegatePresenter.hpp>
#include <score/plugins/settingsdelegate/SettingsDelegateView.hpp>

#include <QStringList>

#include <score_plugin_clips_export.h>

#include <verdigris>

class QComboBox;
namespace score
{
class FormWidget;
}

namespace Clips::Settings
{
//! What sounds, MIDI files and videos dropped on an interval or a scenario become, as
//! saved
struct DroppedFilesChoices
{
  QString askWithTracks{"Ask if there are tracks"};
  QString ask{"Ask"};
  QString process{"Process"};
  QString track{"New track"};
  QString trackForEach{"New track per MIDI track"};
  QString clip{"Clip in the last track"};
  operator QStringList() const
  {
    return {askWithTracks, ask, process, track, trackForEach, clip};
  }
};

class SCORE_PLUGIN_CLIPS_EXPORT Model : public score::SettingsDelegateModel
{
  W_OBJECT(Model)

  QString m_DroppedFiles;

public:
  Model(
      const UuidKey<score::SettingsDelegateFactory>& k, QSettings& set,
      const score::ApplicationContext& ctx);

  SCORE_SETTINGS_PARAMETER_HPP(SCORE_PLUGIN_CLIPS_EXPORT, QString, DroppedFiles)
};

SCORE_SETTINGS_PARAMETER(Model, DroppedFiles)

class View : public score::GlobalSettingsView
{
  W_OBJECT(View)
public:
  View();

  SETTINGS_UI_COMBOBOX_HPP(DroppedFiles)

private:
  QWidget* getWidget() override;
  score::FormWidget* m_widg{};
};

class Presenter : public score::GlobalSettingsPresenter
{
public:
  using model_type = Model;
  using view_type = View;
  Presenter(Model&, View&, QObject* parent);

private:
  QString settingsName() override;
  QIcon settingsIcon() override;
};

SCORE_DECLARE_SETTINGS_FACTORY(
    Factory, Model, Presenter, View, "89e8eef1-ae4e-4571-a1f8-266d58b11f63")
}
