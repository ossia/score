#pragma once
#include <score/plugins/InterfaceList.hpp>
#include <score/plugins/UuidKeySerialization.hpp>

#include <score_plugin_audio_export.h>

#include <verdigris>

#include <utility>
class QComboBox;
namespace ossia
{
class audio_engine;
}
namespace score
{
struct ApplicationContext;
class SettingsCommandDispatcher;
}

namespace Audio
{
namespace Settings
{
class Model;
class View;
}

class SCORE_PLUGIN_AUDIO_EXPORT AudioFactory : public score::InterfaceBase
{
  // The key changes with the virtual functions: a factory built against
  // others is not loaded rather than called through the wrong ones.
  SCORE_INTERFACE(AudioFactory, "c03cd0ff-5a29-444a-b60d-984d682beb04")
public:
  ~AudioFactory() override;

  virtual bool available() const noexcept = 0;
  virtual QString prettyName() const = 0;
  virtual void
  initialize(Audio::Settings::Model& set, const score::ApplicationContext& ctx)
      = 0;
  virtual std::shared_ptr<ossia::audio_engine> make_engine(
      const Audio::Settings::Model& settings, const score::ApplicationContext& ctx)
      = 0;

  //! The inputs and outputs of the engine make_engine would open with these
  //! settings: by default the counts saved in them. An estimate where the
  //! device decides (ALSA, ASIO and PortAudio open at most what it has).
  virtual std::pair<int, int> engineChannels(const Audio::Settings::Model& settings);

  virtual QWidget* make_settings(
      Audio::Settings::Model& m, Audio::Settings::View& v,
      score::SettingsCommandDispatcher&, QWidget* parent)
      = 0;

  static QComboBox* addBufferSizeWidget(
      QWidget& widg, Audio::Settings::Model& m, Audio::Settings::View& v);
  static QComboBox* addSampleRateWidget(
      QWidget& widg, Audio::Settings::Model& m, Audio::Settings::View& v);
};

class AudioFactoryList final : public score::InterfaceList<AudioFactory>
{
};
}

Q_DECLARE_METATYPE(UuidKey<Audio::AudioFactory>)
W_REGISTER_ARGTYPE(UuidKey<Audio::AudioFactory>)
