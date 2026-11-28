#include "BridgeStatus.hpp"

#include <ossia/audio/bridged_audio_parameter.hpp>
#include <ossia/network/base/node.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/base/osc_address.hpp>
#include <ossia/network/base/parameter.hpp>

#include <QDebug>

#include <chrono>
#include <string>
#include <unordered_map>
#include <vector>

namespace Audio
{
namespace
{
ossia::audio_bridge* bridgeOf(ossia::net::parameter_base* p) noexcept
{
  if(auto in = dynamic_cast<ossia::bridged_audio_input_parameter*>(p))
    return &in->bridge();
  if(auto out = dynamic_cast<ossia::bridged_audio_output_parameter*>(p))
    return &out->bridge();
  return nullptr;
}

void set(ossia::net::node_base& parent, const char* name, ossia::value v)
{
  auto& node = ossia::net::find_or_create_node(parent, name);
  auto p = node.get_parameter();
  if(!p)
  {
    p = node.create_parameter(v.get_type());
    p->set_access(ossia::access_mode::GET);
  }
  if(p->value() != v)
    p->push_value(std::move(v));
}

//! An underrun is logged, once every 5 s for each audio address
void warnUnderruns(ossia::net::node_base& n, int count)
{
  auto& node = ossia::net::find_or_create_node(n, "status/underruns");
  auto p = node.get_parameter();
  const int before = p ? ossia::convert<int>(p->value()) : 0;
  if(count <= before)
    return;
  static std::unordered_map<std::string, std::chrono::steady_clock::time_point> last;
  const auto now = std::chrono::steady_clock::now();
  const auto address = ossia::net::address_string_from_node(n);
  auto it = last.find(address);
  if(it != last.end() && now - it->second < std::chrono::seconds(5))
    return;
  last[address] = now;
  qWarning().noquote() << QObject::tr("Audio: %1 ran out of audio (%2 times)")
                              .arg(QString::fromStdString(address))
                              .arg(count);
}

void collect(ossia::net::node_base& n, std::vector<ossia::net::node_base*>& out)
{
  if(bridgeOf(n.get_parameter()))
    out.push_back(&n);
  for(auto& c : n.children())
    if(c->get_name() != "status")
      collect(*c, out);
}
}

void updateBridgeStatus(ossia::net::node_base& root)
{
  std::vector<ossia::net::node_base*> nodes;
  collect(root, nodes);
  for(auto n : nodes)
  {
    auto b = bridgeOf(n->get_parameter());
    auto& stats = b->stats();
    warnUnderruns(*n, int(stats.underruns.load()));
    set(*n, "status/latency", float(stats.latency_ms.load()));
    set(*n, "status/drift", float(stats.ratio_ppm.load()));
    set(*n, "status/underruns", int(stats.underruns.load()));
    set(*n, "status/overruns", int(stats.overruns.load()));
  }
}
}
