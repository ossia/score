#pragma once
#include <Recording/Session/RecordOptions.hpp>

#include <score/plugins/settingsdelegate/SettingsDelegateFactory.hpp>
#include <score/plugins/settingsdelegate/SettingsDelegateModel.hpp>
#include <score/plugins/settingsdelegate/SettingsDelegatePresenter.hpp>
#include <score/plugins/settingsdelegate/SettingsDelegateView.hpp>

#include <QStringList>

#include <score_plugin_recording_export.h>

#include <verdigris>

class QCheckBox;
class QComboBox;
class QFormLayout;
class QTabWidget;
class QDoubleSpinBox;
class QSpinBox;
namespace score
{
class FormWidget;
}

namespace Recording::Settings
{
//! The choices of the settings, as they are saved
struct AudioFormats
{
  QString float32{"32-bit float"};
  QString pcm24{"24-bit"};
  QString pcm16{"16-bit"};
  operator QStringList() const { return {float32, pcm24, pcm16}; }
};
struct Starts
{
  QString now{"At once"};
  QString onPlay{"When playback starts"};
  QString firstEvent{"On the first note or value"};
  operator QStringList() const { return {now, onPlay, firstEvent}; }
};
struct Grids
{
  QString none{"Where it is"};
  QString bar{"Next bar"};
  QString quarter{"Next quarter note"};
  operator QStringList() const { return {none, bar, quarter}; }
};
//! How a recording of a number of bars is kept: one take, or pass after pass
//! of that many bars until stopped
struct PassKinds
{
  QString one{QT_TRANSLATE_NOOP("QObject", "One take")};
  QString alternatives{QT_TRANSLATE_NOOP("QObject", "Alternatives")};
  QString sideBySide{QT_TRANSLATE_NOOP("QObject", "Side by side")};
  QString last{QT_TRANSLATE_NOOP("QObject", "Last")};
  operator QStringList() const { return {one, alternatives, sideBySide, last}; }
};
struct Placements
{
  QString wherePlayed{QT_TRANSLATE_NOOP("QObject", "Where played")};
  QString atStart{QT_TRANSLATE_NOOP("QObject", "At start")};
  operator QStringList() const { return {wherePlayed, atStart}; }
};
struct Quantizes
{
  QString none{"No quantization"};
  QString quarter{"Quarter notes"};
  QString eighth{"Eighth notes"};
  QString sixteenth{"Sixteenth notes"};
  QString thirtysecond{"Thirty-second notes"};
  operator QStringList() const { return {none, quarter, eighth, sixteenth, thirtysecond}; }
};
//! The sounds of the metronome, in the order of Media::Metro::sound_kind. Kept
//! in the settings as they are, shown translated (QObject::tr)
struct ClickSounds
{
  QString classic{QT_TRANSLATE_NOOP("QObject", "Classic")};
  QString click{QT_TRANSLATE_NOOP("QObject", "Click")};
  QString woodblock{QT_TRANSLATE_NOOP("QObject", "Woodblock")};
  QString beep{QT_TRANSLATE_NOOP("QObject", "Beep")};
  //! In the order of Media::Metro::sound_kind
  operator QStringList() const { return {classic, click, woodblock, beep}; }
};

/**
 * What a recording does when the menu entry that starts it does not say: the
 * Recording page of the settings. The options of the recording of addresses
 * (simplification, ramps, playing while recording) are the curve plug-in's
 * model (Curve::Settings::Model), shown on the same page.
 */
class SCORE_PLUGIN_RECORDING_EXPORT Model : public score::SettingsDelegateModel
{
  W_OBJECT(Model)

  QString m_AudioFormat;
  QString m_Start;
  QString m_StartOn;
  double m_LengthBars{};
  bool m_MuteSource{};
  bool m_LoopFixedLength{true};
  bool m_CountIn{false};
  QString m_Passes;
  bool m_PlayFromHere{false};
  QString m_MidiQuantize;
  QString m_Placement;
  QString m_VideoEncoder;
  int m_TouchRelease{500};
  int m_CaptureBars{4};
  int m_InputLatency{0};
  int m_MaxChannels{64};
  int m_ValueMemory{64};
  bool m_EngineLatency{false};
  QString m_ClickSound;
  int m_ClickVolume{100};
  bool m_ClickAccent{true};
  int m_CountInBars{1};
  bool m_Metronome{false};
  bool m_CountInOnPlay{false};

public:
  Model(
      const UuidKey<score::SettingsDelegateFactory>& k, QSettings& set,
      const score::ApplicationContext& ctx);

  //! The options these settings say
  RecordOptions options() const;

  SCORE_SETTINGS_PARAMETER_HPP(SCORE_PLUGIN_RECORDING_EXPORT, QString, AudioFormat)
  SCORE_SETTINGS_PARAMETER_HPP(SCORE_PLUGIN_RECORDING_EXPORT, QString, Start)
  SCORE_SETTINGS_PARAMETER_HPP(SCORE_PLUGIN_RECORDING_EXPORT, QString, StartOn)
  SCORE_SETTINGS_PARAMETER_HPP(SCORE_PLUGIN_RECORDING_EXPORT, double, LengthBars)
  SCORE_SETTINGS_PARAMETER_HPP(SCORE_PLUGIN_RECORDING_EXPORT, bool, MuteSource)
  SCORE_SETTINGS_PARAMETER_HPP(SCORE_PLUGIN_RECORDING_EXPORT, bool, CountIn)
    SCORE_SETTINGS_PARAMETER_HPP(SCORE_PLUGIN_RECORDING_EXPORT, QString, Passes)
  SCORE_SETTINGS_PARAMETER_HPP(SCORE_PLUGIN_RECORDING_EXPORT, bool, PlayFromHere)
  SCORE_SETTINGS_PARAMETER_HPP(SCORE_PLUGIN_RECORDING_EXPORT, bool, LoopFixedLength)
  SCORE_SETTINGS_PARAMETER_HPP(SCORE_PLUGIN_RECORDING_EXPORT, QString, MidiQuantize)
  SCORE_SETTINGS_PARAMETER_HPP(SCORE_PLUGIN_RECORDING_EXPORT, QString, Placement)
  SCORE_SETTINGS_PARAMETER_HPP(SCORE_PLUGIN_RECORDING_EXPORT, QString, VideoEncoder)
  SCORE_SETTINGS_PARAMETER_HPP(SCORE_PLUGIN_RECORDING_EXPORT, int, TouchRelease)
  SCORE_SETTINGS_PARAMETER_HPP(SCORE_PLUGIN_RECORDING_EXPORT, int, CaptureBars)
  SCORE_SETTINGS_PARAMETER_HPP(SCORE_PLUGIN_RECORDING_EXPORT, int, InputLatency)
  SCORE_SETTINGS_PARAMETER_HPP(SCORE_PLUGIN_RECORDING_EXPORT, int, MaxChannels)
  SCORE_SETTINGS_PARAMETER_HPP(SCORE_PLUGIN_RECORDING_EXPORT, int, ValueMemory)
  SCORE_SETTINGS_PARAMETER_HPP(SCORE_PLUGIN_RECORDING_EXPORT, bool, EngineLatency)
  SCORE_SETTINGS_PARAMETER_HPP(SCORE_PLUGIN_RECORDING_EXPORT, QString, ClickSound)
  SCORE_SETTINGS_PARAMETER_HPP(SCORE_PLUGIN_RECORDING_EXPORT, int, ClickVolume)
  SCORE_SETTINGS_PARAMETER_HPP(SCORE_PLUGIN_RECORDING_EXPORT, bool, ClickAccent)
  SCORE_SETTINGS_PARAMETER_HPP(SCORE_PLUGIN_RECORDING_EXPORT, int, CountInBars)
  SCORE_SETTINGS_PARAMETER_HPP(SCORE_PLUGIN_RECORDING_EXPORT, bool, Metronome)
  SCORE_SETTINGS_PARAMETER_HPP(SCORE_PLUGIN_RECORDING_EXPORT, bool, CountInOnPlay)
};

SCORE_SETTINGS_PARAMETER(Model, AudioFormat)
SCORE_SETTINGS_PARAMETER(Model, Start)
SCORE_SETTINGS_PARAMETER(Model, StartOn)
SCORE_SETTINGS_PARAMETER(Model, LengthBars)
SCORE_SETTINGS_PARAMETER(Model, MuteSource)
SCORE_SETTINGS_PARAMETER(Model, CountIn)
SCORE_SETTINGS_PARAMETER(Model, Passes)
SCORE_SETTINGS_PARAMETER(Model, PlayFromHere)
SCORE_SETTINGS_PARAMETER(Model, LoopFixedLength)
SCORE_SETTINGS_PARAMETER(Model, MidiQuantize)
SCORE_SETTINGS_PARAMETER(Model, Placement)
SCORE_SETTINGS_PARAMETER(Model, VideoEncoder)
SCORE_SETTINGS_PARAMETER(Model, TouchRelease)
SCORE_SETTINGS_PARAMETER(Model, CaptureBars)
SCORE_SETTINGS_PARAMETER(Model, InputLatency)
SCORE_SETTINGS_PARAMETER(Model, MaxChannels)
SCORE_SETTINGS_PARAMETER(Model, ValueMemory)
SCORE_SETTINGS_PARAMETER(Model, EngineLatency)
SCORE_SETTINGS_PARAMETER(Model, ClickSound)
SCORE_SETTINGS_PARAMETER(Model, ClickVolume)
SCORE_SETTINGS_PARAMETER(Model, ClickAccent)
SCORE_SETTINGS_PARAMETER(Model, CountInBars)
SCORE_SETTINGS_PARAMETER(Model, Metronome)
SCORE_SETTINGS_PARAMETER(Model, CountInOnPlay)

class View : public score::GlobalSettingsView
{
  W_OBJECT(View)
public:
  View();

  SETTINGS_UI_COMBOBOX_HPP(AudioFormat)
  SETTINGS_UI_COMBOBOX_HPP(Start)
  SETTINGS_UI_COMBOBOX_HPP(StartOn)
  SETTINGS_UI_DOUBLE_SPINBOX_HPP(LengthBars)
  SETTINGS_UI_TOGGLE_HPP(MuteSource)
  SETTINGS_UI_TOGGLE_HPP(CountIn)
    SETTINGS_UI_COMBOBOX_HPP(Passes)
  SETTINGS_UI_TOGGLE_HPP(PlayFromHere)
  SETTINGS_UI_TOGGLE_HPP(LoopFixedLength)
  SETTINGS_UI_COMBOBOX_HPP(MidiQuantize)
  SETTINGS_UI_COMBOBOX_HPP(Placement)
  SETTINGS_UI_SPINBOX_HPP(TouchRelease)

public:
  void setVideoEncoder(QString);
  void VideoEncoderChanged(QString arg) W_SIGNAL(VideoEncoderChanged, arg);

private:
  //! The FFmpeg output device's settings, and presets of them
  void setupVideo(QFormLayout& lay);
  void refreshVideoPresets();
  QComboBox* m_videoPreset{};
  QWidget* m_videoEncoding{};
  QString m_videoJson;
  bool m_videoUpdating{};
  SETTINGS_UI_SPINBOX_HPP(CaptureBars)
  SETTINGS_UI_SPINBOX_HPP(InputLatency)
  SETTINGS_UI_SPINBOX_HPP(MaxChannels)
  SETTINGS_UI_SPINBOX_HPP(ValueMemory)
  SETTINGS_UI_TOGGLE_HPP(EngineLatency)
  SETTINGS_UI_COMBOBOX_HPP(ClickSound)
  SETTINGS_UI_SPINBOX_HPP(ClickVolume)
  SETTINGS_UI_TOGGLE_HPP(ClickAccent)
  SETTINGS_UI_SPINBOX_HPP(CountInBars)
  SETTINGS_UI_TOGGLE_HPP(Metronome)
  SETTINGS_UI_TOGGLE_HPP(CountInOnPlay)

  // The curve plug-in's
  SETTINGS_UI_SPINBOX_HPP(SimplificationRatio)
  SETTINGS_UI_TOGGLE_HPP(Simplify)
  SETTINGS_UI_TOGGLE_HPP(Ramp)
  SETTINGS_UI_TOGGLE_HPP(PlayWhileRecording)

private:
  QWidget* getWidget() override;
  QTabWidget* m_tabs{};
  //! The tab the controls being set up go to
  QWidget* m_widg{};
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
    Factory, Model, Presenter, View, "0e1d5a32-6f8c-4a8b-9a1e-58b6a1d2c7f4")
}
