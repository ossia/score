#include "PortContextMenu.hpp"

namespace Process
{
PortContextMenuFactory::~PortContextMenuFactory() = default;
void PortContextMenuFactory::setupInspectorMenu(
    QMenu&, const Process::Port&, const score::DocumentContext&)
{
}
bool PortContextMenuFactory::openFollowedValues(
    const Process::Port&, const score::DocumentContext&)
{
  return false;
}
bool PortContextMenuFactory::canFollow(const Process::Port&) const
{
  return false;
}
void PortContextMenuFactory::onCanFollowChanged(
    const Process::Port&, const QObject&, std::function<void()>)
{
}
PortContextMenuFactoryList::~PortContextMenuFactoryList() = default;
NodalViewMenuFactory::~NodalViewMenuFactory() = default;
NodalViewMenuFactoryList::~NodalViewMenuFactoryList() = default;
}
