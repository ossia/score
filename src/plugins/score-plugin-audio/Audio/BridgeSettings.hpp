#pragma once
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <score/serialization/VisitorInterface.hpp>

#include <ossia/audio/audio_bridge.hpp>

#include <QWidget>

#include <score_plugin_audio_export.h>

class QComboBox;
class QDoubleSpinBox;

namespace Audio
{
//! How audio crosses from one clock to another, as a device saves it.
struct BridgeSettings
{
  ossia::audio_bridge_mode mode{ossia::audio_bridge_mode::automatic};
  double latencyMs{20.};
  ossia::audio_bridge_quality quality{ossia::audio_bridge_quality::fastest};

  ossia::audio_bridge_config config() const noexcept
  {
    ossia::audio_bridge_config c;
    c.mode = mode;
    c.latency_ms = latencyMs;
    c.quality = quality;
    return c;
  }

  bool operator==(const BridgeSettings&) const noexcept = default;

  //! For settings stored as text: empty means the defaults.
  SCORE_PLUGIN_AUDIO_EXPORT QString toString() const;
  SCORE_PLUGIN_AUDIO_EXPORT static BridgeSettings fromString(const QString& str);
};

class SCORE_PLUGIN_AUDIO_EXPORT BridgeSettingsWidget final : public QWidget
{
public:
  explicit BridgeSettingsWidget(QWidget* parent = nullptr);

  BridgeSettings settings() const;
  void setSettings(const BridgeSettings& s);

private:
  void updateEnabled();
  QComboBox* m_mode{};
  QDoubleSpinBox* m_latency{};
  QComboBox* m_quality{};
};
}

template <>
SCORE_PLUGIN_AUDIO_EXPORT void DataStreamReader::read(const Audio::BridgeSettings&);
template <>
SCORE_PLUGIN_AUDIO_EXPORT void DataStreamWriter::write(Audio::BridgeSettings&);
template <>
SCORE_PLUGIN_AUDIO_EXPORT void JSONReader::read(const Audio::BridgeSettings&);
template <>
SCORE_PLUGIN_AUDIO_EXPORT void JSONWriter::write(Audio::BridgeSettings&);
