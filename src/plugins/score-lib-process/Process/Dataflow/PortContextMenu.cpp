#include "PortContextMenu.hpp"

namespace Process
{
PortContextMenuFactory::~PortContextMenuFactory() = default;
void PortContextMenuFactory::setupInspectorMenu(
    QMenu&, const Process::Port&, const score::DocumentContext&)
{
}
PortContextMenuFactoryList::~PortContextMenuFactoryList() = default;
NodalViewMenuFactory::~NodalViewMenuFactory() = default;
NodalViewMenuFactoryList::~NodalViewMenuFactoryList() = default;
}
