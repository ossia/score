#include "PortGain.hpp"

#include <Device/Node/DeviceNode.hpp>

#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/DeviceList.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <Explorer/Explorer/DeviceExplorerModel.hpp>
#include <Explorer/Explorer/DeviceExplorerWidget.hpp>

#include <Audio/AudioDevice.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/command/Dispatchers/MacroCommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>

#include <ossia/audio/audio_parameter.hpp>
#include <ossia/network/base/osc_address.hpp>

#include <utility>

namespace Audio
{
const CommandGroupKey& CommandFactoryName()
{
  static const CommandGroupKey key{"Audio"};
  return key;
}

SetPortGain::SetPortGain(State::Address address, double before, double after)
    : m_address{std::move(address)}
    , m_before{before}
    , m_after{after}
{
}

void SetPortGain::undo(const score::DocumentContext& ctx) const
{
  apply(ctx, m_before);
}

void SetPortGain::redo(const score::DocumentContext& ctx) const
{
  apply(ctx, m_after);
}

void SetPortGain::apply(const score::DocumentContext& ctx, double gain) const
{
  auto& plug = ctx.plugin<Explorer::DeviceDocumentPlugin>();
  if(auto node = Device::try_getNodeFromAddress(plug.rootNode(), m_address);
     node && node->is<Device::AddressSettings>())
  {
    node->get<Device::AddressSettings>().extendedAttributes["audio-gain"] = gain;
    plug.explorer().updateValue(node, State::AddressAccessor{m_address}, float(gain));
  }

  if(auto dev = audioDevice(ctx))
    dev->setGain(m_address, gain);
}

void SetPortGain::serializeImpl(DataStreamInput& s) const
{
  s << m_address << m_before << m_after;
}

void SetPortGain::deserializeImpl(DataStreamOutput& s)
{
  s >> m_address >> m_before >> m_after;
}

Dataflow::AudioDevice* audioDevice(const score::DocumentContext& ctx)
{
  return static_cast<Dataflow::AudioDevice*>(
      ctx.plugin<Explorer::DeviceDocumentPlugin>().list().audioDevice());
}

Device::Node*
explorerNode(Explorer::DeviceDocumentPlugin& plug, const Device::DeviceInterface& dev)
{
  return Device::try_getNodeFromAddress(
      plug.rootNode(), State::Address{dev.settings().name, {}});
}

void commitPortGain(
    const score::DocumentContext& ctx, const State::Address& address, double before,
    double after)
{
  if(before == after)
    return;
  auto& plug = ctx.plugin<Explorer::DeviceDocumentPlugin>();
  auto dev = audioDevice(ctx);
  if(!dev)
    return;

  if(explorerNode(plug, *dev))
  {
    CommandDispatcher<>{ctx.commandStack}.submit(
        new SetPortGain{address, before, after});
    return;
  }

  RedoMacroCommandDispatcher<SetPortGainMacro> disp{ctx.commandStack};
  disp.submit(new Explorer::Command::LoadDevice{plug, dev->settings()});
  disp.submit(new SetPortGain{address, before, after});
  disp.commit();
}

State::Address portAddress(const ossia::audio_parameter& port)
{
  return State::Address::fromString(
             QString::fromStdString(ossia::net::address_string_from_node(port)))
      .value_or(State::Address{});
}

void PortGainGesture::begin(const ossia::audio_parameter& port)
{
  if(m_before)
    return;
  m_live = port.gain();
  // What the document holds: an automation may have moved the port since.
  m_before = ossia::get_optional_attribute<double>(
                 port.get_node().get_extended_attributes(), "audio-gain")
                 .value_or(m_live);
}

void PortGainGesture::change(ossia::audio_parameter& port, double gain)
{
  begin(port);
  m_after = float(gain);
  port.push_value(float(gain));
}

void PortGainGesture::end(
    const score::DocumentContext& ctx, const ossia::audio_parameter& port)
{
  const auto before = std::exchange(m_before, std::nullopt);
  const auto after = std::exchange(m_after, std::nullopt);
  if(before && after)
    commitPortGain(ctx, portAddress(port), *before, *after);
}

void PortGainGesture::revert(ossia::audio_parameter& port)
{
  if(m_after)
    port.push_value(float(m_live));
  cancel();
}

void revealPort(const score::DocumentContext& ctx, const State::Address& address)
{
  auto& plug = ctx.plugin<Explorer::DeviceDocumentPlugin>();
  auto dev = audioDevice(ctx);
  if(!dev)
    return;
  if(!explorerNode(plug, *dev))
    CommandDispatcher<>{ctx.commandStack}.submit(
        new Explorer::Command::LoadDevice{plug, dev->settings()});
  Explorer::revealInDeviceExplorer(ctx.app, address);
}
}
