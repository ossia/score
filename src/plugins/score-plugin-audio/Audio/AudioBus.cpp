#include "AudioBus.hpp"

#include <Device/Address/AddressSettings.hpp>

#include <ossia/audio/audio_parameter.hpp>
#include <ossia/detail/algorithms.hpp>
#include <ossia/network/domain/domain.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <string>
#include <string_view>

namespace Audio
{
namespace
{
template <typename T>
const T* attribute(const ossia::extended_attributes& attrs, std::string_view key)
{
  auto it = attrs.find(key);
  return it == attrs.end() ? nullptr : ossia::any_cast<T>(&it->second);
}

bool routed(const ossia::int_vector& m)
{
  return ossia::any_of(m, [](int c) { return c != unrouted; });
}
}

bool isBus(const ossia::extended_attributes& attrs)
{
  auto k = attribute<std::string>(attrs, "audio-kind");
  return k && (*k == "in" || *k == "out" || *k == "virtual");
}

BusSettings readBus(const ossia::extended_attributes& attrs)
{
  BusSettings bus;
  const auto kind = attribute<std::string>(attrs, "audio-kind");
  const auto mapping = attribute<ossia::audio_mapping>(attrs, "audio-mapping");
  if(kind && *kind == "in" && mapping)
  {
    bus.inputs = *mapping;
    if(auto out = attribute<ossia::audio_mapping>(attrs, "audio-out-mapping"))
      bus.outputs = *out;
  }
  else if(kind && *kind == "out" && mapping)
  {
    bus.outputs = *mapping;
  }

  int channels = std::max(bus.inputs.size(), bus.outputs.size());
  if(auto c = attribute<int>(attrs, "audio-channels"))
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

void describeBus(Device::AddressSettings& settings, const BusSettings& bus)
{
  if(!settings.ioType)
    settings.ioType = ossia::access_mode::BI;
  if(!settings.value.valid())
  {
    settings.value = 1.f;
    settings.domain = ossia::make_domain(0.f, 1.f);
  }
  auto& attrs = settings.extendedAttributes;
  if(!attribute<double>(attrs, "audio-gain"))
    attrs["audio-gain"] = double(ossia::convert<float>(settings.value));
  writeBus(attrs, bus);
}
}
