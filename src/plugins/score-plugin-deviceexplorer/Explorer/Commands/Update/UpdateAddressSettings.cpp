// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "UpdateAddressSettings.hpp"

#include <Device/Address/AddressSettings.hpp>
#include <Device/Node/DeviceNode.hpp>
#include <Device/Protocol/DeviceInterface.hpp>
#include <Device/Protocol/ProtocolFactoryInterface.hpp>
#include <Device/Protocol/ProtocolList.hpp>

#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <Explorer/DocumentPlugin/NodeUpdateProxy.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/model/path/Path.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <score/model/tree/TreeNode.hpp>
#include <score/serialization/DataStreamVisitor.hpp>

namespace Explorer
{
namespace Command
{
score::Command* updateAddress(
    const DeviceDocumentPlugin& devplug, const Device::Node& node,
    const Device::AddressSettings& after)
{
  const auto& ctx = devplug.context();
  const auto address = Device::address(node).address;
  if(auto dev = devplug.list().findDevice(address.device))
    if(auto proto = ctx.app.interfaces<Device::ProtocolFactoryList>().get(
           dev->settings().protocol))
      if(auto cmd = proto->makeEditAddressCommand(
             address, node.get<Device::AddressSettings>(), after, ctx))
        return cmd;
  return new UpdateAddressSettings{devplug, Device::NodePath{node}, after};
}

UpdateAddressSettings::UpdateAddressSettings(
    const DeviceDocumentPlugin& devplug, const Device::NodePath& node,
    const Device::AddressSettings& parameters)
    : m_newParameters(parameters)
{
  auto n = node.toNode(&devplug.rootNode());
  SCORE_ASSERT(n);

  m_address = Device::address(*n).address;
  m_oldParameters = n->get<Device::AddressSettings>();
}

void UpdateAddressSettings::apply(
    const score::DocumentContext& ctx, const QString& current,
    const Device::AddressSettings& settings) const
{
  auto& devplug = ctx.plugin<DeviceDocumentPlugin>();
  auto address = m_address;
  address.path.back() = current;
  if(auto node = Device::try_getNodeFromAddress(devplug.rootNode(), address))
    devplug.updateProxy.updateAddress(Device::NodePath{*node}, settings);
}

void UpdateAddressSettings::undo(const score::DocumentContext& ctx) const
{
  apply(ctx, m_newParameters.name, m_oldParameters);
}

void UpdateAddressSettings::redo(const score::DocumentContext& ctx) const
{
  apply(ctx, m_oldParameters.name, m_newParameters);
}

void UpdateAddressSettings::serializeImpl(DataStreamInput& d) const
{
  d << m_address << m_oldParameters << m_newParameters;
}

void UpdateAddressSettings::deserializeImpl(DataStreamOutput& d)
{
  d >> m_address >> m_oldParameters >> m_newParameters;
}
}
}
