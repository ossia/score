#pragma once
#include <State/Address.hpp>

#include <Device/Node/DeviceNode.hpp>

#include <score/command/AggregateCommand.hpp>
#include <score/command/Command.hpp>

#include <score_plugin_audio_export.h>

#include <optional>

namespace ossia
{
class audio_parameter;
}
namespace score
{
struct DocumentContext;
}
namespace Explorer
{
class DeviceDocumentPlugin;
}
namespace Device
{
class DeviceInterface;
}
namespace Dataflow
{
class AudioDevice;
}
namespace Audio
{
Dataflow::AudioDevice* audioDevice(const score::DocumentContext& ctx);

//! The node of a device in the explorer, if it is shown there.
Device::Node*
explorerNode(Explorer::DeviceDocumentPlugin& plug, const Device::DeviceInterface& dev);

SCORE_PLUGIN_AUDIO_EXPORT
const CommandGroupKey& CommandFactoryName();

//! The gain of a port of the audio device. It is kept in the document with
//! the port's node, and restored when the document loads.
class SCORE_PLUGIN_AUDIO_EXPORT SetPortGain final : public score::Command
{
  SCORE_COMMAND_DECL(Audio::CommandFactoryName(), SetPortGain, "Set the gain of a port")
public:
  SetPortGain(State::Address address, double before, double after);

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

protected:
  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

private:
  void apply(const score::DocumentContext& ctx, double gain) const;

  State::Address m_address;
  double m_before{};
  double m_after{};
};

//! Shows the audio device in the device explorer, whose nodes the document
//! saves, and sets the gain of one of its ports.
class SCORE_PLUGIN_AUDIO_EXPORT SetPortGainMacro final : public score::AggregateCommand
{
  SCORE_COMMAND_DECL(Audio::CommandFactoryName(), SetPortGainMacro, "Set the gain of a port")
};

SCORE_PLUGIN_AUDIO_EXPORT
State::Address portAddress(const ossia::audio_parameter& port);

//! Records a gain the port already has, set from `before`: one undo step.
SCORE_PLUGIN_AUDIO_TEST_EXPORT
void commitPortGain(
    const score::DocumentContext& ctx, const State::Address& address, double before,
    double after);

//! A gain that follows the user live, and is recorded once they let go.
class SCORE_PLUGIN_AUDIO_EXPORT PortGainGesture
{
public:
  bool active() const noexcept { return m_before.has_value(); }
  void begin(const ossia::audio_parameter& port);
  void change(ossia::audio_parameter& port, double gain);
  void end(const score::DocumentContext& ctx, const ossia::audio_parameter& port);
  //! Gives the port back the gain it had when the gesture began.
  void revert(ossia::audio_parameter& port);
  void cancel() noexcept
  {
    m_before.reset();
    m_after.reset();
  }

private:
  std::optional<double> m_before, m_after;
  double m_live{};
};

//! Selects a port of the audio device in the device explorer, showing the
//! device there first if needed.
SCORE_PLUGIN_AUDIO_EXPORT
void revealPort(const score::DocumentContext& ctx, const State::Address& address);
}
