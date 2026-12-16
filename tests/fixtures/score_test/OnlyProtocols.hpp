#pragma once
#include <Device/Protocol/ProtocolFactoryInterface.hpp>
#include <Device/Protocol/ProtocolList.hpp>

#include <score/application/ApplicationContext.hpp>

#include <initializer_list>
#include <memory>
#include <utility>
#include <vector>

namespace score::test
{
//! While it lives, the application's protocol list holds only the protocols
//! given; the others are back in it afterwards. What walks "every protocol"
//! then walks these, and not the cameras, Bluetooth and network discoveries
//! of the machine the test runs on.
class OnlyProtocols
{
public:
  OnlyProtocols(
      const score::ApplicationContext& ctx, std::initializer_list<score::uuid_t> kept)
      : m_list{const_cast<Device::ProtocolFactoryList&>(
            ctx.interfaces<Device::ProtocolFactoryList>())}
  {
    for(auto it = m_list.map.begin(); it != m_list.map.end();)
    {
      bool keep = false;
      for(const auto& k : kept)
        keep = keep || k == it->first;
      if(keep)
      {
        ++it;
        continue;
      }
      m_parked.emplace_back(it->first, std::move(it->second));
      it = m_list.map.erase(it);
    }
  }

  ~OnlyProtocols()
  {
    for(auto& [key, factory] : m_parked)
      m_list.map[key] = std::move(factory);
  }

  OnlyProtocols(const OnlyProtocols&) = delete;
  OnlyProtocols& operator=(const OnlyProtocols&) = delete;

  std::size_t parked() const noexcept { return m_parked.size(); }

private:
  Device::ProtocolFactoryList& m_list;
  std::vector<std::pair<score::uuid_t, std::unique_ptr<score::InterfaceBase>>> m_parked;
};
}
