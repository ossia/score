#include "RecordTools.hpp"

#include <Device/Address/AddressSettings.hpp>
#include <Device/Node/DeviceNode.hpp>

#include <Explorer/Explorer/DeviceExplorerModel.hpp>

namespace Recording
{
namespace
{
void parametersUnder(Device::Node& parent, std::vector<Device::Node*>& vec)
{
  for(auto& node : parent)
  {
    vec.push_back(&node);
    parametersUnder(node, vec);
  }
}
}

bool isMidiStream(Explorer::DeviceDocumentPlugin& devices, const State::Address& address)
{
  auto* dev = devices.list().findDevice(address.device);
  auto* odev = dynamic_cast<ossia::net::midi::midi_device*>(dev ? dev->getDevice() : nullptr);
  if(!odev)
    return false;
  if(address.path.isEmpty())
    return true;
  // A channel: /1 to /16
  if(address.path.size() != 1)
    return false;
  auto* proto = dynamic_cast<ossia::net::midi::midi_stream*>(&odev->get_protocol());
  auto* node = ossia::net::find_node(
      odev->get_root_node(), "/" + address.path.front().toStdString());
  return proto && node && proto->stream_channel(*node).has_value();
}

std::vector<State::Address> addressesToRecord(Explorer::DeviceExplorerModel& explorer)
{
  auto nodes = explorer.uniqueSelectedNodes(explorer.selectedIndexes());
  const auto recordable = [&](const Device::Node& node) {
    // Audio and texture inputs hold no value, and are recorded too
    return node.is<Device::AddressSettings>() || rootHasParameter(node, devices)
           || isMidiStream(devices, Device::address(node).address);
  };
  std::vector<Device::Node*> all;
  for(auto* node : nodes.parents.empty() ? nodes.messages : nodes.parents)
  {
    all.push_back(node);
    parametersUnder(*node, all);
  }

  std::vector<State::Address> res;
  for(auto* node : all)
  {
    if(!node->is<Device::AddressSettings>())
      continue;
    if(!node->get<Device::AddressSettings>().value.valid())
      continue;
    auto addr = Device::address(*node).address;
    if(std::find(res.begin(), res.end(), addr) == res.end())
      res.push_back(std::move(addr));
  }
  return res;
}

AddressKinds addressKinds(
    Explorer::DeviceDocumentPlugin& devices, const std::vector<State::Address>& addresses)
{
  AddressKinds k;
  for(const auto& a : addresses)
  {
    auto* dev = devices.list().findDevice(a.device);
    auto* odev = dev ? dev->getDevice() : nullptr;
    if(!odev)
      continue;
    if(isMidiStream(devices, a))
    {
      k.midi = true;
      continue;
    }
    auto* node = a.path.isEmpty() ? &odev->get_root_node()
                                  : ossia::net::find_node(
                                      odev->get_root_node(),
                                      a.toString_unsafe().section(':', 1).toStdString());
    auto* p = node ? node->get_parameter() : nullptr;
    // Sounds, and a device whose root is its image (a camera)
    if(p && (dynamic_cast<ossia::audio_parameter*>(p) || a.path.isEmpty()))
      k.streams = true;
    else
      k.values = true;
  }
  return k;
}
}
