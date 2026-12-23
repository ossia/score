#pragma once
#include <score/plugins/application/GUIApplicationPlugin.hpp>

#include <Audio/PortGain.hpp>

#include <score_plugin_audio_export.h>

#include <QPointer>

#include <verdigris>

#include <functional>
#include <memory>
#include <utility>

class QLabel;
class QMenu;
namespace ossia
{
class audio_engine;
class audio_parameter;
}
namespace score
{
struct VolumeSlider;
}

namespace Audio
{
class AudioPreviewExecutor;
class SCORE_PLUGIN_AUDIO_EXPORT ApplicationPlugin final
    : public QObject
    , public score::GUIApplicationPlugin
{
  W_OBJECT(ApplicationPlugin)
public:
  ApplicationPlugin(const score::GUIApplicationContext& app);
  ~ApplicationPlugin() override;

  score::GUIElements makeGUIElements() override;

  std::shared_ptr<ossia::audio_engine> audio;

  //! The inputs and outputs of the sound card, as the audio device of a
  //! document has them: those of the running engine, else those the engine of
  //! the current settings opens when it starts. Not the counts saved in the
  //! settings: a "Default device" has the channels of the system's default one.
  std::pair<int, int> channels() const;

  //! The document whose execution runs in the engine, null when none plays:
  //! set by the execution.
  void setPlayingDocument(score::Document* doc);

  //! The engine is about to be replaced, rebound to another document's audio
  //! device, or stopped: what plays in it has to stop first.
  void engineAboutToChange() E_SIGNAL(SCORE_PLUGIN_AUDIO_EXPORT, engineAboutToChange)
  /**
   * @brief Runs \p f with no audio engine holding the device, then brings the
   * engine back if one was running.
   *
   * Some backends need exclusive access to the hardware just to enumerate it --
   * ASIO in particular allows a single loaded driver per process, so probing the
   * installed drivers is impossible while one of them is streaming. Rescanning
   * from the settings therefore has to briefly take the engine down.
   *
   * Does not start an engine that was not running: a user who stopped audio
   * should not have it started behind their back.
   */
  void with_engine_stopped(std::function<void()> f);

  //! Says that there is no sound, with the ways to get it back. Goes away when
  //! the engine runs.
  void notifyEngineError(const QString& title, const QString& text);

private:
  void restart_engine();
  void stop_engine();
  void start_engine();
  void rebind_engine(score::Document& doc);
  //! The master volume of a document: the gain of its /out/main.
  ossia::audio_parameter* mainOutput(const score::DocumentContext* doc) const;
  void syncVolume();

  //! Its rate, its dropouts and the restart, in the engine button's menu
  void updateEngineStatus();
  //! The engine's rate and period
  std::pair<int, int> engineFormat() const noexcept;
  void fillEngineMenu(QMenu& menu);

  QAction* m_audioEngineAct{};
  QAction* m_engineAct{};
  int64_t m_shownXruns{-1};
  QPointer<score::VolumeSlider> m_volume;
  QMetaObject::Connection m_volumeSync;
  PortGainGesture m_volumeGesture;
  //! The rate the device runs at when another program set it, else 0
  int m_shownRate{};

  bool m_updating_audio = false;
  void initialize() override;

  void on_closeDocument(score::Document& old) override;

  void on_documentChanged(score::Document* olddoc, score::Document* newdoc) override;

  void timerEvent(QTimerEvent*) override;

  void reap_previous_engines();
  void updateXruns();
  void updateDeviceRate();
  void followDeviceRate();

  //! A device rate seen differing from the settings, and for how many timer
  //! periods in a row.
  int m_pendingRate{};
  int m_pendingRatePeriods{};

  std::vector<std::shared_ptr<ossia::audio_engine>> previous_audio;
  QPointer<QObject> m_playingDocument;
};

}
