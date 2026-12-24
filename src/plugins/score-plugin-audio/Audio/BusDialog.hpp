#pragma once
#include <Device/Protocol/ProtocolSettingsWidget.hpp>

#include <Audio/AudioRouting.hpp>

#include <QString>

#include <optional>

class QDialogButtonBox;
class QLabel;
class QLineEdit;
class QSpinBox;
namespace Dataflow
{
class AudioDevice;
}
namespace Audio
{
class ChannelPicker;

//! The channels of the card that those of a bus are connected to, in their
//! order and counted from 1: "1–8, 12, -", where "-" is for one that is not.
SCORE_PLUGIN_AUDIO_TEST_EXPORT
QString channelsText(const ossia::int_vector& channels);

//! Reads what channelsText writes, nothing when it cannot.
SCORE_PLUGIN_AUDIO_TEST_EXPORT
std::optional<ossia::int_vector> readChannels(QStringView text);

/**
 * A bus: its name, its channels, and the inputs and outputs of the sound card
 * they are connected to, which can be typed, or clicked on a map of the card.
 */
class BusDialog final : public Device::AddressDialog
{
public:
  //! \p buses are those of the device: the map shows the channels they take.
  BusDialog(
      const Device::AddressSettings& addr, bool adding, const Dataflow::AudioDevice& dev,
      std::vector<Bus> buses, QWidget* parent);

  Device::AddressSettings getSettings() const override;
  void setAddress(const State::Address& address) override;
  void setParentAddress(const State::Address& address) override;

protected:
  void showEvent(QShowEvent* e) override;

private:
  int channels() const;
  void proposeName();
  void updateChannels();
  void updateTaken();
  void updateButtons();
  QString nameProblem(const QString& name) const;

  const Dataflow::AudioDevice& m_device;
  std::vector<Bus> m_buses;
  Device::AddressSettings m_original;
  State::Address m_address;
  QStringList m_parentPath;

  QLineEdit* m_name{};
  QLabel* m_nameProblem{};
  QSpinBox* m_channels{};
  ChannelPicker* m_inputs{};
  ChannelPicker* m_outputs{};
  QDialogButtonBox* m_buttons{};

  //! Typing more channels than that in a field makes the bus larger.
  int m_asked{2};
  bool m_adding{};
  bool m_bus{};
};
}
