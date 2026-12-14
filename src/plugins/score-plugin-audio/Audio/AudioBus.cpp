#include "AudioBus.hpp"

#include <Audio/RoutingMatrix.hpp>

#include <ossia/audio/audio_parameter.hpp>

#include <algorithm>
#include <string>
#include <string_view>

namespace Audio
{
namespace
{
const ossia::int_vector*
mappingAt(const ossia::extended_attributes& attrs, std::string_view key)
{
  auto it = attrs.find(key);
  return it == attrs.end() ? nullptr : ossia::any_cast<ossia::audio_mapping>(&it->second);
}

bool routed(const ossia::int_vector& m)
{
  return std::any_of(m.begin(), m.end(), [](int c) { return c != unrouted; });
}
}

bool isBus(const ossia::extended_attributes& attrs)
{
  auto it = attrs.find("audio-kind");
  if(it == attrs.end())
    return false;
  auto k = ossia::any_cast<std::string>(&it->second);
  return k && (*k == "in" || *k == "out" || *k == "virtual");
}

BusSettings readBus(const ossia::extended_attributes& attrs)
{
  BusSettings bus;
  std::string kind;
  if(auto it = attrs.find("audio-kind"); it != attrs.end())
    if(auto k = ossia::any_cast<std::string>(&it->second))
      kind = *k;

  const auto mapping = mappingAt(attrs, "audio-mapping");
  if(kind == "in" && mapping)
  {
    bus.inputs = *mapping;
    if(auto out = mappingAt(attrs, "audio-out-mapping"))
      bus.outputs = *out;
  }
  else if(kind == "out" && mapping)
  {
    bus.outputs = *mapping;
  }

  int channels = std::max(bus.inputs.size(), bus.outputs.size());
  if(auto it = attrs.find("audio-channels"); it != attrs.end())
    if(auto c = ossia::any_cast<int>(&it->second))
      channels = std::max(channels, *c);
  bus.channels = channels > 0 ? channels : 2;

  if(!routed(bus.inputs))
    bus.inputs.clear();
  if(!routed(bus.outputs))
    bus.outputs.clear();
  return bus;
}

void writeBus(ossia::extended_attributes& attrs, const BusSettings& bus)
{
  attrs.erase("audio-mapping");
  attrs.erase("audio-out-mapping");

  auto fit = [&](ossia::int_vector m) {
    m.resize(bus.channels, unrouted);
    return m;
  };
  const bool in = routed(bus.inputs);
  const bool out = routed(bus.outputs);
  if(in)
  {
    attrs["audio-kind"] = std::string{"in"};
    attrs["audio-mapping"] = fit(bus.inputs);
    if(out)
      attrs["audio-out-mapping"] = fit(bus.outputs);
  }
  else if(out)
  {
    attrs["audio-kind"] = std::string{"out"};
    attrs["audio-mapping"] = fit(bus.outputs);
  }
  else
  {
    attrs["audio-kind"] = std::string{"virtual"};
  }
  attrs["audio-channels"] = bus.channels;
}
}
