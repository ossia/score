// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "RemoveAddress.hpp"

#include <Device/Address/AddressSettings.hpp>
#include <Device/Node/DeviceNode.hpp>

#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <Explorer/DocumentPlugin/NodeUpdateProxy.hpp>

#include <score/model/path/Path.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <score/model/tree/TreeNode.hpp>
#include <score/model/tree/TreeNodeSerialization.hpp>
#include <score/model/tree/TreePath.hpp>
#include <score/serialization/DataStreamVisitor.hpp>

namespace Explorer
{
namespace Command
{
RemoveAddress::RemoveAddress(
    const DeviceDocumentPlugin& devplug, const Device::NodePath& nodePath)
    : m_row{nodePath.back()}
{
  auto n = nodePath.toNode(&devplug.rootNode());
  SCORE_ASSERT(n);
  SCORE_ASSERT(n->is<Device::AddressSettings>());
  SCORE_ASSERT(n->parent());
  m_parent = Device::address(*n->parent()).address;
  m_savedNode = *n;
}

void RemoveAddress::undo(const score::DocumentContext& ctx) const
{
  auto& devplug = ctx.plugin<DeviceDocumentPlugin>();
  if(auto parent = Device::try_getNodeFromAddress(devplug.rootNode(), m_parent))
    devplug.updateProxy.addNode(Device::NodePath{*parent}, m_savedNode, m_row);
}

void RemoveAddress::redo(const score::DocumentContext& ctx) const
{
  auto& devplug = ctx.plugin<DeviceDocumentPlugin>();
  if(auto parent = Device::try_getNodeFromAddress(devplug.rootNode(), m_parent))
    devplug.updateProxy.removeNode(
        Device::NodePath{*parent}, m_savedNode.get<Device::AddressSettings>());
}

void RemoveAddress::serializeImpl(DataStreamInput& s) const
{
  s << m_parent << m_savedNode << m_row;
}

void RemoveAddress::deserializeImpl(DataStreamOutput& s)
{
  s >> m_parent >> m_savedNode >> m_row;
}
}
}
