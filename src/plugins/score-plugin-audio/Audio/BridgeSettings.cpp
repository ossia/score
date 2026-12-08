#include "BridgeSettings.hpp"

#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>
#include <score/widgets/SignalUtils.hpp>

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QHBoxLayout>

namespace Audio
{

BridgeSettingsWidget::BridgeSettingsWidget(QWidget* parent)
    : QWidget{parent}
    , m_mode{new QComboBox{this}}
    , m_latency{new QDoubleSpinBox{this}}
    , m_quality{new QComboBox{this}}
{
  auto lay = new QHBoxLayout{this};
  lay->setContentsMargins(0, 0, 0, 0);
  lay->addWidget(m_mode, 1);
  lay->addWidget(m_latency);
  lay->addWidget(m_quality);

  m_mode->addItem(tr("Automatic"), (int)ossia::audio_bridge_mode::automatic);
  m_mode->addItem(tr("Fixed"), (int)ossia::audio_bridge_mode::fixed);
  m_mode->addItem(tr("Locked"), (int)ossia::audio_bridge_mode::locked);

  m_latency->setRange(1., 2000.);
  m_latency->setDecimals(1);
  m_latency->setSuffix(tr(" ms"));
  m_latency->setValue(20.);

  m_quality->addItem(tr("Linear"), (int)ossia::audio_bridge_quality::linear);
  m_quality->addItem(tr("Fast"), (int)ossia::audio_bridge_quality::fastest);
  m_quality->addItem(tr("Medium"), (int)ossia::audio_bridge_quality::medium);
  m_quality->addItem(tr("Best"), (int)ossia::audio_bridge_quality::best);
  m_quality->setCurrentIndex(1);

  connect(
      m_mode, SignalUtils::QComboBox_currentIndexChanged_int(), this,
      [this] { updateEnabled(); });
  updateEnabled();
}

void BridgeSettingsWidget::updateEnabled()
{
  m_latency->setEnabled(
      m_mode->currentData().toInt() != (int)ossia::audio_bridge_mode::automatic);
}

BridgeSettings BridgeSettingsWidget::settings() const
{
  BridgeSettings s;
  s.mode = (ossia::audio_bridge_mode)m_mode->currentData().toInt();
  s.latencyMs = m_latency->value();
  s.quality = (ossia::audio_bridge_quality)m_quality->currentData().toInt();
  return s;
}

void BridgeSettingsWidget::setSettings(const BridgeSettings& s)
{
  if(int i = m_mode->findData((int)s.mode); i >= 0)
    m_mode->setCurrentIndex(i);
  m_latency->setValue(s.latencyMs);
  if(int i = m_quality->findData((int)s.quality); i >= 0)
    m_quality->setCurrentIndex(i);
  updateEnabled();
}
}

template <>
void DataStreamReader::read(const Audio::BridgeSettings& s)
{
  m_stream << (int32_t)s.mode << s.latencyMs << (int32_t)s.quality;
  insertDelimiter();
}

template <>
void DataStreamWriter::write(Audio::BridgeSettings& s)
{
  int32_t mode{}, quality{};
  m_stream >> mode >> s.latencyMs >> quality;
  s.mode = (ossia::audio_bridge_mode)mode;
  s.quality = (ossia::audio_bridge_quality)quality;
  checkDelimiter();
}

template <>
void JSONReader::read(const Audio::BridgeSettings& s)
{
  stream.StartObject();
  obj["Mode"] = (int)s.mode;
  obj["Latency"] = s.latencyMs;
  obj["Quality"] = (int)s.quality;
  stream.EndObject();
}

template <>
void JSONWriter::write(Audio::BridgeSettings& s)
{
  int mode = (int)s.mode;
  int quality = (int)s.quality;
  if(auto v = obj.tryGet("Mode"))
    mode <<= *v;
  if(auto v = obj.tryGet("Latency"))
    s.latencyMs <<= *v;
  if(auto v = obj.tryGet("Quality"))
    quality <<= *v;
  s.mode = (ossia::audio_bridge_mode)mode;
  s.quality = (ossia::audio_bridge_quality)quality;
}
