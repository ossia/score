// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "NodeUpdateProxy.hpp"

#include "DeviceDocumentPlugin.hpp"

#include <State/Address.hpp>

#include <Device/Address/AddressSettings.hpp>
#include <Device/Node/DeviceNode.hpp>
#include <Device/Protocol/DeviceInterface.hpp>
#include <Device/Protocol/DeviceSettings.hpp>

#include <Explorer/DeviceList.hpp>
#include <Explorer/DocumentPlugin/MissingDevice.hpp>
#include <Explorer/Explorer/DeviceExplorerModel.hpp>

#include <score/model/tree/TreeNode.hpp>
#include <score/tools/std/Optional.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/math/safe_math.hpp>
#include <ossia/network/common/destination_qualifiers.hpp>
#include <ossia/network/dataspace/dataspace.hpp>
#include <ossia/network/dataspace/dataspace_visitors.hpp>

#include <QDebug>

#include <algorithm>
#include <vector>

namespace Explorer
{
NodeUpdateProxy::NodeUpdateProxy(DeviceDocumentPlugin& root)
    : devModel{root}
{
}

void NodeUpdateProxy::addDevice(const Device::Node& node)
{
  devModel.explorer().addDevice(devModel.createDeviceFromNode(node));
}

void NodeUpdateProxy::loadDevice(const Device::Node& node)
{
  auto n = devModel.loadDeviceFromNode(node);
  if(n)
  {
    devModel.explorer().addDevice(std::move(*n));
  }
  else
  {
    devModel.explorer().addDevice(node);
  }
}

void NodeUpdateProxy::updateDevice(
    const QString& name, const Device::DeviceSettings& dev)
{
  auto& device = devModel.list().device(name);
  if(dynamic_cast<const MissingDevice*>(&device))
  {
    // Maybe there is one with these settings
    const auto it = ossia::find_if(devModel.rootNode(), [&](const Device::Node& n) {
      return n.get<Device::DeviceSettings>().name == name;
    });
    SCORE_ASSERT(it != devModel.rootNode().end());
    Device::Node node = *it;
    node.set(dev);
    devModel.setupConnections(device, false);
    devModel.list().removeDevice(name);
    auto loaded = devModel.loadDeviceFromNode(node);
    devModel.explorer().updateDevice(name, dev);
    if(loaded)
      devModel.explorer().replaceDevice(std::move(*loaded));
    return;
  }

  // The device reconnects with its new settings - synchronously or not,
  // depending on the protocol, hence hooking before applying them; once it
  // has, its namespace is explored again so that the explorer shows the tree
  // of e.g. the new OSCQuery host, and not the one of the previous host
  // replayed into it.
  devModel.refreshDeviceTreeOnReconnect(device);

  device.updateSettings(dev);
  devModel.explorer().updateDevice(name, dev);
}

void NodeUpdateProxy::removeDevice(const Device::DeviceSettings& dev)
{
  const auto& rootNode = devModel.rootNode();
  auto it = ossia::find_if(rootNode, [&](const Device::Node& val) {
    return val.is<Device::DeviceSettings>()
           && val.get<Device::DeviceSettings>().name == dev.name;
  });
  SCORE_ASSERT(it != rootNode.end());
  auto dev_i = devModel.list().findDevice(dev.name);
  SCORE_ASSERT(dev_i);
  devModel.setupConnections(*dev_i, false);

  devModel.explorer().removeNode(it);

  devModel.list().removeDevice(dev.name);
}

void NodeUpdateProxy::addAddress(
    const Device::NodePath& parentPath, const Device::AddressSettings& settings, int row)
{
  auto parentnode = parentPath.toNode(&devModel.rootNode());
  if(!parentnode)
    return;

  // Add in the device impl
  // Get the device node :
  // TODO row isn't managed here.
  const Device::Node& dev_node = devModel.rootNode().childAt(parentPath.at(0));
  SCORE_ASSERT(dev_node.template is<Device::DeviceSettings>());

  // Make a full path
  Device::FullAddressSettings full
      = Device::FullAddressSettings::make<Device::FullAddressSettings::as_parent>(
          settings, Device::address(*parentnode));

  // Add in the device implementation
  devModel.list()
      .device(dev_node.template get<Device::DeviceSettings>().name)
      .addAddress(full);

  // Add in the device explorer
  if(settings.name.contains('/'))
  {
    addLocalAddresses(*parentnode, settings, row);
  }
  else
  {
    addLocalAddress(*parentnode, settings, row);
  }
}

void NodeUpdateProxy::addAddress(const Device::FullAddressSettings& full)
{
  // Add in the device implementation
  auto& dev = devModel.list().device(full.address.device);
  bool learning = dev.isLearning();
  dev.setLearning(true);
  dev.addAddress(full);
  dev.setLearning(learning);
  // Add in the device explorer
  // addLocalAddress(*parentnode, settings, row);
}

void NodeUpdateProxy::rec_addNode(
    Device::NodePath parentPath, const Device::Node& n, int row)
{
  if(auto parent = parentPath.toNode(&devModel.rootNode()))
    row = std::clamp(row, 0, int(parent->childCount()));
  addAddress(parentPath, n.template get<Device::AddressSettings>(), row);

  parentPath.push_back(row);

  int r = 0;
  for(const auto& child : n.children())
  {
    rec_addNode(parentPath, child, r++);
  }
}

void NodeUpdateProxy::addNode(
    const Device::NodePath& parentPath, const Device::Node& node, int row)
{
  SCORE_ASSERT(node.template is<Device::AddressSettings>());

  rec_addNode(parentPath, node, row);
}

void NodeUpdateProxy::updateAddress(
    const Device::NodePath& nodePath, const Device::AddressSettings& settings)
{
  auto node = nodePath.toNode(&devModel.rootNode());
  if(!node)
    return;

  const auto addr = Device::address(*node);
  // Make a full path
  Device::FullAddressSettings full
      = Device::FullAddressSettings::make<Device::FullAddressSettings::as_child>(
          settings, addr);
  full.address.path.last() = settings.name;

  // Update in the device implementation
  devModel.list().device(addr.address.device).updateAddress(addr.address, full);

  // Update in the device explorer
  devModel.explorer().updateAddress(node, settings);
}

void NodeUpdateProxy::removeNode(
    const Device::NodePath& parentPath, const Device::AddressSettings& settings)
{
  Device::Node* parentnode = parentPath.toNode(&devModel.rootNode());
  if(!parentnode)
    return;

  if(settings.name.contains('/'))
  {
    auto names = settings.name.split('/');
    const Device::Node* lastnode = parentnode;
    for(auto& n : names)
    {
      auto res = findChildNode(*lastnode, n);
      if(!res)
      {
        qDebug() << "Did not find" << n << "in" << lastnode->displayName();
        return;
      }
      else
      {
        lastnode = res;
      }
    }

    {
      Device::Node* lastparentnode = lastnode->parent();
      auto addr = Device::address(*lastnode);

      // Remove from the device implementation
      const auto& dev_node = devModel.rootNode().childAt(parentPath.at(0));
      devModel.list()
          .device(dev_node.template get<Device::DeviceSettings>().name)
          .removeNode(addr.address);

      // Remove from the device explorer
      auto it = findChildNode_it(*lastparentnode, lastnode->displayName());
      if(it == parentnode->end())
        return;

      devModel.explorer().removeNode(it);

      lastnode = lastparentnode;
      lastparentnode = lastparentnode->parent();
    }
  }
  else
  {
    auto addr = Device::address(*parentnode).address;
    addr.path.append(settings.name);

    // Remove from the device implementation
    const auto& dev_node = devModel.rootNode().childAt(parentPath.at(0));
    devModel.list()
        .device(dev_node.template get<Device::DeviceSettings>().name)
        .removeNode(addr);

    // Remove from the device explorer
    auto it = std::find_if(
        parentnode->begin(), parentnode->end(), [&](const Device::Node& n) {
          return n.get<Device::AddressSettings>().name == settings.name;
        });

    // The node may have been removed by a previous command already
    if(it != parentnode->end())
    {
      devModel.explorer().removeNode(it);
    }
  }
}

void NodeUpdateProxy::addLocalAddress(
    Device::Node& parentnode, const Device::AddressSettings& settings, int row)
{
  devModel.explorer().addAddress(&parentnode, settings, row);
}

void NodeUpdateProxy::addLocalAddresses(
    Device::Node& parentnode, Device::AddressSettings settings, int row)
{
  // Find the first node that does not exist
  auto names = settings.name.split('/');

  int k = 0;
  const Device::Node* node = &parentnode;
  while(k < names.size())
  {
    auto cld = ossia::find_if(
        node->children(), [&](auto& node) { return node.displayName() == names[k]; });

    if(cld != node->children().end())
    {
      node = &*cld;
      ++k;
    }
    else
    {
      break;
    }
  }

  while(k < int(names.size()) - 1)
  {
    Device::AddressSettings set;
    set.name = names[k];
    node = devModel.explorer().addAddress(const_cast<Device::Node*>(node), set, row);
    ++k;
  }

  settings.name = names.back();

  devModel.explorer().addAddress(const_cast<Device::Node*>(node), settings, row);
}

void NodeUpdateProxy::updateLocalValue(
    const State::AddressAccessor& addr, const ossia::value& v)
{
  // Each value of a device listened to: a search of its parents' children
  // would cost as many comparisons as the device has siblings at each level
  auto n = devModel.explorer().findNode(addr.address);
  if(!n)
    return;

  if(!n->template is<Device::AddressSettings>())
  {
    qDebug() << "Updating invalid node";
    return;
  }

  devModel.explorer().updateValue(n, addr, v);
}

void NodeUpdateProxy::updateLocalSettings(
    const State::Address& addr, const Device::AddressSettings& set,
    Device::DeviceInterface& newdev)
{
  auto n = Device::try_getNodeFromAddress(devModel.rootNode(), addr);
  if(!n)
  {
    // FIXME A subtle bug is introduced if we want to add the root node...
    if(addr.path.size() > 0)
    {
      auto parentAddr = addr;
      parentAddr.path.removeLast();

      Device::Node* parent
          = Device::try_getNodeFromAddress(devModel.rootNode(), parentAddr);
      if(parent)
      {
        const auto& last = addr.path.back();
        auto it = ossia::find_if(
            *parent, [&](const auto& n) { return n.displayName() == last; });
        if(it == parent->cend())
        {
          addLocalNode(*parent, newdev.getNode(addr));
        }
        else
        {
          // TODO update the node with the new information
        }
      }
    }
    return;
  }

  if(!n->template is<Device::AddressSettings>())
  {
    qDebug() << "Updating invalid node";
    return;
  }

  devModel.explorer().updateAddress(n, set);
}

void NodeUpdateProxy::updateRemoteValue(
    const State::Address& addr, const ossia::value& val)
{
  // TODO add these checks everywhere.
  if(auto dev = devModel.list().findDevice(addr.device))
  {
    // Update in the device implementation
    dev->sendMessage(addr, val);
  }
}

ossia::value NodeUpdateProxy::refreshRemoteValue(const State::Address& addr) const
{
  if(auto v = try_refreshRemoteValue(addr))
    return *std::move(v);
  return {};
}

std::optional<ossia::value>
NodeUpdateProxy::try_refreshRemoteValue(const State::Address& addr) const
{
  auto dev_p = devModel.list().findDevice(addr.device);
  if(!dev_p)
    return {};
  auto& dev = *dev_p;

  // Nodes not shown in the explorer are only looked up on the local device,
  // where the document publishes its controls
  auto node = Device::try_getNodeFromAddress(devModel.rootNode(), addr);
  if(!node && dev_p != devModel.list().localDevice())
    return {};

  std::optional<ossia::value> val;
  if(dev.capabilities().canRefreshValue)
    val = dev.refresh(addr);

  if(node)
  {
    if(auto n = node->target<Device::AddressSettings>())
    {
      if(val)
        n->value = *val;
      return n->value;
    }
    return {};
  }

  if(val)
    return val;
  auto n = dev.getNodeWithoutChildren(addr);
  if(auto as = n.target<Device::AddressSettings>())
    return as->value;
  return {};
}

namespace
{
//! Every number of the value is finite
struct HasFiniteNumbers
{
  bool operator()(float v) const noexcept { return ossia::safe_isfinite(v); }
  template <std::size_t N>
  bool operator()(const std::array<float, N>& v) const noexcept
  {
    return ossia::all_of(v, *this);
  }
  bool operator()(const std::vector<ossia::value>& v) const
  {
    return ossia::all_of(v, [this](const ossia::value& e) { return e.apply(*this); });
  }
  bool operator()(const ossia::value_map_type& v) const
  {
    return ossia::all_of(v, [this](const auto& e) { return e.second.apply(*this); });
  }
  bool operator()(const auto&) const noexcept { return true; }
  bool operator()() const noexcept { return true; }
};
}

std::optional<ossia::value>
NodeUpdateProxy::try_refreshRemotePart(const State::AddressAccessor& addr) const
{
  auto value = try_refreshRemoteValue(addr.address);
  const auto& [accessors, unit] = addr.qualifiers.get();
  if(!value || !value->valid())
    return {};

  if(unit)
  {
    ossia::unit_t own;
    if(const auto* node = Device::try_getNodeFromAddress(devModel.rootNode(), addr.address))
    {
      if(const auto* as = node->target<Device::AddressSettings>())
        own = as->unit.get();
    }
    else if(auto* dev = devModel.list().findDevice(addr.address.device))
    {
      const auto local = dev->getNodeWithoutChildren(addr.address);
      if(const auto* as = local.target<Device::AddressSettings>())
        own = as->unit.get();
    }
    if(own && own != unit)
    {
      if(own.which() != unit.which())
        return {};
      *value = ossia::convert(*value, own, unit);
    }
  }
  if(!accessors.empty())
    *value = ossia::get_value_at_index(*value, accessors);
  // Such as the frequency of a duration of zero
  if(!value->valid() || !value->apply(HasFiniteNumbers{}))
    return {};
  return value;
}

static void rec_refreshRemoteValues(Device::Node& n, Device::DeviceInterface& dev)
{
  // OPTIMIZEME
  auto val = dev.refresh(Device::address(n).address);
  if(val)
    n.template get<Device::AddressSettings>().value = *val;

  for(auto& child : n)
  {
    rec_refreshRemoteValues(child, dev);
  }
}

void NodeUpdateProxy::refreshRemoteValues(const Device::NodeList& nodes)
{
  // For each node, get its device.
  for(auto n : nodes)
  {
    if(n->template is<Device::DeviceSettings>())
    {
      auto dev_name = n->template get<Device::DeviceSettings>().name;
      auto& dev = devModel.list().device(dev_name);
      if(!dev.capabilities().canRefreshValue)
        continue;

      for(auto& child : *n)
      {
        rec_refreshRemoteValues(child, dev);
      }
    }
    else
    {
      auto addr = Device::address(*n);
      auto& dev = devModel.list().device(addr.address.device);
      if(!dev.capabilities().canRefreshValue)
        continue;

      rec_refreshRemoteValues(*n, dev);
    }
  }
}

void NodeUpdateProxy::addLocalNode(Device::Node& parent, Device::Node&& node)
{
  if(node.is<Device::AddressSettings>())
  {
    int row = parent.childCount();
    devModel.explorer().addNode(&parent, std::move(node), row);
  }
}

void NodeUpdateProxy::removeLocalNode(const State::Address& addr)
{
  auto parentAddr = addr;
  auto nodeName = parentAddr.path.takeLast();
  auto parentNode = Device::try_getNodeFromAddress(devModel.rootNode(), parentAddr);
  if(parentNode)
  {
    auto it = ossia::find_if(*parentNode, [&](const Device::Node& n) {
      return n.get<Device::AddressSettings>().name == nodeName;
    });
    if(it != parentNode->end())
    {
      devModel.explorer().removeNode(it);
    }
  }
}
}
