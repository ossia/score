#pragma once
#include <Audio/AudioInterface.hpp>

#include <score/plugins/ProjectSettings/ProjectSettingsView.hpp>
#include <score/plugins/settingsdelegate/SettingsDelegateView.hpp>

#include <verdigris>
class QStackedWidget;
class QCheckBox;

namespace score
{
class FormWidget;
}

namespace Audio::Settings
{
//! Exported for the tests that build a driver's settings panel
class SCORE_PLUGIN_AUDIO_TEST_EXPORT View : public score::GlobalSettingsView
{
  W_OBJECT(View)
public:
  View();

  void addDriver(QString txt, QVariant data, Audio::AudioFactory* widg);

  void setDriver(AudioFactory::ConcreteKey k);
  void setDriverWidget(QWidget* w);
  void DriverChanged(AudioFactory::ConcreteKey arg_1) W_SIGNAL(DriverChanged, arg_1);

  void setBufferSize(int);
  void BufferSizeChanged(int arg) W_SIGNAL(BufferSizeChanged, arg)
  void setRate(int);
  void RateChanged(int arg) W_SIGNAL(RateChanged, arg)

  enum TempoChoice
  {
    Filename,
    Grid,
    Stored
  };
  SETTINGS_UI_TOGGLE_HPP(AutoStereo)
  SETTINGS_UI_NUM_COMBOBOX_HPP(LoopImportTempo)
  SETTINGS_UI_TOGGLE_HPP(LockMemory)

private:
  QWidget* getWidget() override;

  score::FormWidget* m_widg{};
  QWidget* m_sw{};
  QComboBox* m_Driver{};
  QWidget* m_curDriver{};
};
}
