#pragma once

#include <Device/Protocol/ProtocolSettingsWidget.hpp>

#include <score_plugin_gfx_export.h>

class QFormLayout;

namespace Audio
{
class BridgeSettingsWidget;
}
namespace Gfx
{
class SCORE_PLUGIN_GFX_EXPORT LibavSettingsWidget final
    : public Device::ProtocolSettingsWidget
{
public:
  explicit LibavSettingsWidget(QWidget* parent = nullptr);

  //! Only how video is encoded: no device name, direction, path or audio, for
  //! the files score writes itself (video takes)
  void setEncodingOnly();

  Device::DeviceSettings getSettings() const override;
  void setSettings(const Device::DeviceSettings& settings) override;

private:
  void onDirectionChanged();
  void onMuxerChanged();
  void onVEncoderChanged();
  void onAEncoderChanged();

  QLineEdit* m_deviceNameEdit{};
  QComboBox* m_direction{};
  QStackedWidget* m_stack{};

  // Input page widgets
  QLineEdit* m_inPath{};
  QPlainTextEdit* m_inOptions{};
  Audio::BridgeSettingsWidget* m_inBuffering{};
  QWidget* m_inBufferingLabel{};

  // Output page widgets
  QLineEdit* m_outPath{};
  QSpinBox* m_width{};
  QSpinBox* m_height{};
  QSpinBox* m_rate{};
  QSpinBox* m_audioChannels{};
  QComboBox* m_muxer{};
  QComboBox* m_vencoder{};
  QComboBox* m_aencoder{};
  QComboBox* m_pixfmt{};
  QComboBox* m_smpfmt{};
  QPlainTextEdit* m_outOptions{};
  QPushButton* m_showOptions{};
  QComboBox* m_inputTransfer{};
  QLabel* m_validationLabel{};

  Device::DeviceSettings m_settings;
  QFormLayout* m_topForm{};
  QFormLayout* m_outForm{};

  void validateOutput();
};
}