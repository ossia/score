#include "EndpointFactory.hpp"

namespace Sync
{
EndpointFactory::~EndpointFactory() = default;
EndpointFactoryList::~EndpointFactoryList() = default;

QString
EndpointFactory::option(const Device::SyncEndpointSettings& s, const QString& key) const
{
  if(auto it = s.options.find(key); it != s.options.end())
    return *it;
  for(const auto& o : options())
    if(o.key == key)
      return o.defaultValue;
  return {};
}

const EndpointFactory* EndpointFactoryList::byKind(const QString& kind) const noexcept
{
  for(auto& f : *this)
    if(f.kind() == kind)
      return &f;
  return nullptr;
}
}
