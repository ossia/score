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
bool routed(const ossia::int_vector& m)
{
  return ossia::any_of(m, [](int c) { return c != unrouted; });
}
}

bool isBus(const ossia::extended_attributes& attrs)
{
  auto k = ossia::get_optional_attribute<std::string>(attrs, "audio-kind");
  return k && (*k == "in" || *k == "out" || *k == "virtual");
}

BusSettings readBus(const ossia::extended_attributes& attrs)
{
  BusSettings bus;
  const auto kind = ossia::get_optional_attribute<std::string>(attrs, "audio-kind");
  const auto mapping
      = ossia::get_optional_attribute<ossia::audio_mapping>(attrs, "audio-mapping");
  if(kind && *kind == "in" && mapping)
  {
    bus.inputs = *mapping;
    if(auto out
       = ossia::get_optional_attribute<ossia::audio_mapping>(attrs, "audio-out-mapping"))
      bus.outputs = *out;
  }
  else if(kind && *kind == "out" && mapping)
  {
    bus.outputs = *mapping;
  }

  int channels = std::max(bus.inputs.size(), bus.outputs.size());
  if(auto c = ossia::get_optional_attribute<int>(attrs, "audio-channels"))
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

  BusSettings fit = bus;
  fit.setChannels(bus.channels);
  const bool in = routed(fit.inputs);
  const bool out = routed(fit.outputs);
  if(in)
  {
    attrs["audio-kind"] = std::string{"in"};
    attrs["audio-mapping"] = fit.inputs;
    if(out)
      attrs["audio-out-mapping"] = fit.outputs;
  }
  else if(out)
  {
    attrs["audio-kind"] = std::string{"out"};
    attrs["audio-mapping"] = fit.outputs;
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
  if(!ossia::get_optional_attribute<double>(attrs, "audio-gain"))
    attrs["audio-gain"] = double(ossia::convert<float>(settings.value));
  writeBus(attrs, bus);
}
}
