// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "ListeningManager.hpp"

#include <Device/Protocol/DeviceInterface.hpp>

#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <Explorer/Explorer/DeviceExplorerModel.hpp>
#include <Explorer/Explorer/DeviceExplorerView.hpp>
#include <Explorer/Explorer/DeviceExplorerWidget.hpp>

namespace Explorer
{
Device::DeviceInterface*
ListeningManager::deviceFromProxyModelIndex(const QModelIndex& idx)
{
  return deviceFromNode(nodeFromProxyModelIndex(idx));
}

Device::DeviceInterface* ListeningManager::deviceFromModelIndex(const QModelIndex& idx)
{
  return deviceFromNode(m_model.nodeFromModelIndex(idx));
}

Device::Node& ListeningManager::nodeFromProxyModelIndex(const QModelIndex& idx)
{
  return m_model.nodeFromModelIndex(m_widget.sourceIndex(idx));
}

Device::Node& ListeningManager::nodeFromModelIndex(const QModelIndex& idx)
{
  return m_model.nodeFromModelIndex(idx);
}

ListeningManager::ListeningManager(
    DeviceExplorerModel& model, const DeviceExplorerWidget& widg)
    : m_model{model}
    , m_widget{widg}
    , m_handler{m_model.deviceModel().listening()}
{
  connect(&m_handler, &ListeningHandler::stop, this, &ListeningManager::stopListening);
  connect(
      &m_handler, &ListeningHandler::restore, this,
      &ListeningManager::setDeviceWidgetListening);
}

void ListeningManager::enableListening(Device::Node& node)
{
  auto dev = deviceFromNode(node);
  if(!dev)
    return;

  m_handler.setListening(*dev, node, true);
  dev->request(node);
}

void ListeningManager::disableListening(Device::Node& node)
{
  // The device may already be gone (removal of the device itself)
  auto& list = m_model.deviceModel().list();
  Device::DeviceInterface* dev{};
  if(node.is<Device::AddressSettings>())
    dev = list.findDevice(Device::address(node).address.device);
  else if(node.is<Device::DeviceSettings>())
    dev = list.findDevice(node.get<Device::DeviceSettings>().name);
  if(!dev)
    return;

  disableListening_rec(node, *dev, m_handler);
}

void ListeningManager::disableListening_rec(
    const Device::Node& node, Device::DeviceInterface& dev, ListeningHandler& lm)
{
  if(node.is<Device::AddressSettings>())
  {
    lm.setListening(dev, node, false);
  }

  for(const auto& child : node)
  {
    disableListening_rec(child, dev, lm);
  }
}

void ListeningManager::enableListening_rec(
    const QModelIndex& proxy_index, Device::DeviceInterface& dev, ListeningHandler& lm)
{
  int i = 0;
  auto source_index = m_widget.sourceIndex(proxy_index);
  for(const auto& child : nodeFromModelIndex(source_index))
  {
    if(child.is<Device::AddressSettings>())
    {
      lm.setListening(dev, child, true);
      dev.request(child);
    }

    // TODO check this
    auto child_sourceIndex = m_model.index(i, 0, source_index);
    auto child_proxyIndex = m_widget.proxyIndex(child_sourceIndex);

    // TODO what if there is a proxy model ?
    if(m_widget.view()->isExpanded(child_proxyIndex))
    {
      enableListening_rec(child_proxyIndex, dev, lm);
    }
    i++;
  }
}

Device::DeviceInterface* ListeningManager::deviceFromNode(const Device::Node& node)
{
  auto& list = m_model.deviceModel().list();
  if(node.is<Device::AddressSettings>())
  {
    // The device of the address is the node at the top
    const Device::Node* root = node.parent();
    while(root && !root->is<Device::DeviceSettings>())
      root = root->parent();
    return root ? list.findDevice(root->get<Device::DeviceSettings>()) : nullptr;
  }
  else if(node.is<Device::DeviceSettings>())
  {
    return list.findDevice(node.get<Device::DeviceSettings>());
  }

  SCORE_ABORT;
}

void ListeningManager::setListening(const QModelIndex& idx, bool b)
{
  auto pdev = deviceFromProxyModelIndex(idx);
  if(!pdev)
    return;
  auto& dev = *pdev;
  if(b)
  {
    enableListening_rec(idx, dev, m_handler);
  }
  else
  {
    for(const auto& child : nodeFromProxyModelIndex(idx))
    {
      disableListening_rec(child, dev, m_handler);
    }
  }
}

void ListeningManager::resetListening(Device::Node& node)
{
  auto idx = m_model.modelIndexFromNode(node, 0);
  auto pdev = deviceFromModelIndex(idx);
  if(!pdev)
    return;
  auto& dev = *pdev;

  for(const auto& child : node)
  {
    disableListening_rec(child, dev, m_handler);
  }

  auto view_idx = m_widget.proxyIndex(idx);
  if(m_widget.view()->isExpanded(view_idx))
  {
    enableListening_rec(view_idx, dev, m_handler);
  }
}

void ListeningManager::stopListening()
{
  m_model.deviceModel().list().apply([](Device::DeviceInterface& device) {
    auto vec = device.listening();
    for(const auto& elt : vec)
      device.setListening(elt, false);
  });
}

void ListeningManager::setDeviceWidgetListening()
{
  for(auto& device : m_model.rootNode())
  {
    resetListening(device);
  }
}
}
