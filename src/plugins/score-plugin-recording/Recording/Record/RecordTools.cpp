#include "RecordTools.hpp"

#include <Device/Address/AddressSettings.hpp>
#include <Device/Node/DeviceNode.hpp>
#include <Device/Protocol/DeviceInterface.hpp>

#include <Explorer/DeviceList.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <Explorer/Explorer/DeviceExplorerModel.hpp>

#include <ossia/detail/hash_map.hpp>
#include <ossia/network/base/device.hpp>
#include <ossia/network/base/node.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/audio/audio_parameter.hpp>

#include <ossia/protocols/midi/midi_device.hpp>
#include <ossia/protocols/midi/midi_stream.hpp>
#include <ossia/network/base/protocol.hpp>

namespace Recording
{
namespace
{
void nodesUnder(Device::Node& parent, std::vector<Device::Node*>& vec)
{
  for(auto& node : parent)
  {
    vec.push_back(&node);
    nodesUnder(node, vec);
  }
}

//! A device whose root is itself a parameter: a camera, a video, a window
bool rootHasParameter(const Device::Node& node, Explorer::DeviceDocumentPlugin& devices)
{
  if(!node.is<Device::DeviceSettings>())
    return false;
  auto* dev = devices.list().findDevice(node.get<Device::DeviceSettings>().name);
  auto* ossia_dev = dev ? dev->getDevice() : nullptr;
  return ossia_dev && ossia_dev->get_root_node().get_parameter();
}
//! An address that holds a value: the device's node has a parameter. A node
//! that only groups others (/blob of /blob/1/x) receives nothing to record.
bool holdsValue(const Device::Node& node, Explorer::DeviceDocumentPlugin& devices)
{
  if(!node.is<Device::AddressSettings>())
    return false;
  const auto addr = Device::address(node).address;
  auto* dev = devices.list().findDevice(addr.device);
  if(auto* odev = dev ? dev->getDevice() : nullptr)
  {
    auto* n = Device::findNodeFromPath(addr.path, *odev);
    return n && n->get_parameter();
  }
  // Not connected: what the explorer knows of it
  return node.get<Device::AddressSettings>().ioType.has_value();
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
  auto& devices = explorer.deviceModel();
  auto nodes = explorer.uniqueSelectedNodes(explorer.selectedIndexes());
  const auto recordable = [&](const Device::Node& node) {
    // Audio and texture inputs hold no value, and are recorded too
    return holdsValue(node, devices) || rootHasParameter(node, devices)
           || isMidiStream(devices, Device::address(node).address);
  };
  std::vector<Device::Node*> all;
  for(auto* node : nodes.parents.empty() ? nodes.messages : nodes.parents)
  {
    all.push_back(node);
    // What is under a node is recorded only when it records nothing itself:
    // a MIDI device's or channel's notes and controllers are in what it gives
    if(!recordable(*node))
      nodesUnder(*node, all);
  }

  // In the order they are first met; a node selected with what is under it,
  // or by two selected parents, once
  std::vector<State::Address> res;
  res.reserve(all.size());
  ossia::hash_set<State::Address> seen;
  seen.reserve(all.size());
  for(auto* node : all)
  {
    if(!recordable(*node))
      continue;
    auto addr = Device::address(*node).address;
    if(seen.insert(addr).second)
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
