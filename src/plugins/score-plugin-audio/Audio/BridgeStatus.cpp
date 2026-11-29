#include "BridgeStatus.hpp"

#include <ossia/audio/audio_bridge.hpp>
#include <ossia/network/base/node.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/base/osc_address.hpp>
#include <ossia/network/base/parameter.hpp>

#include <QDebug>
#include <QObject>

#include <chrono>
#include <string>
#include <vector>

namespace Audio
{
namespace
{
struct Status
{
  ossia::net::node_base* node{};
  std::shared_ptr<ossia::audio_bridge> bridge;
  ossia::net::parameter_base* latency{};
  ossia::net::parameter_base* drift{};
  ossia::net::parameter_base* underruns{};
  ossia::net::parameter_base* overruns{};
  int reported_underruns{};
  std::chrono::steady_clock::time_point last_warning{};
};

std::vector<Status>& statuses()
{
  static std::vector<Status> s;
  return s;
}

ossia::net::parameter_base*
make(ossia::net::node_base& parent, const char* name, ossia::val_type t)
{
  auto& node = ossia::net::find_or_create_node(parent, name);
  auto p = node.get_parameter();
  if(!p)
  {
    p = node.create_parameter(t);
    p->set_access(ossia::access_mode::GET);
  }
  return p;
}

template <typename T>
void set(ossia::net::parameter_base* p, T v)
{
  if(p->value() != ossia::value{v})
    p->push_value(v);
}

void forget(const ossia::net::node_base& n)
{
  auto& s = statuses();
  std::erase_if(s, [&](const Status& st) { return st.node == &n; });
}
}

void addBridgeStatus(ossia::net::node_base& node, std::shared_ptr<ossia::audio_bridge> bridge)
{
  if(!bridge)
    return;
  Status s;
  s.node = &node;
  s.bridge = std::move(bridge);
  s.latency = make(node, "status/latency", ossia::val_type::FLOAT);
  s.drift = make(node, "status/drift", ossia::val_type::FLOAT);
  s.underruns = make(node, "status/underruns", ossia::val_type::INT);
  s.overruns = make(node, "status/overruns", ossia::val_type::INT);
  node.about_to_be_deleted.connect<&forget>();
  statuses().push_back(std::move(s));
}

void updateBridgeStatus()
{
  const auto now = std::chrono::steady_clock::now();
  for(auto& s : statuses())
  {
    auto& stats = s.bridge->stats();
    const int underruns = int(stats.underruns.load());
    set(s.latency, float(stats.latency_ms.load()));
    set(s.drift, float(stats.ratio_ppm.load()));
    set(s.underruns, underruns);
    set(s.overruns, int(stats.overruns.load()));
    if(underruns > s.reported_underruns && now - s.last_warning >= std::chrono::seconds(5))
    {
      s.last_warning = now;
      qWarning().noquote() << QObject::tr("Audio: %1 ran out of audio (%2 times)")
                                  .arg(QString::fromStdString(
                                      ossia::net::address_string_from_node(*s.node)))
                                  .arg(underruns);
    }
    s.reported_underruns = underruns;
  }
}
}
