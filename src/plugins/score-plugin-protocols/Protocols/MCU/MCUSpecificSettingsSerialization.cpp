// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "MCUSpecificSettings.hpp"

#include <Protocols/MIDI/MidiPortSerialization.hpp>

#include <libremidi/backends.hpp>

template <>
void DataStreamReader::read(const libremidi::port_information& n)
{
  m_stream << n.port << n.manufacturer << n.device_name << n.port_name << n.display_name
           << n.api << n.product << n.serial << n.container << n.device;
  insertDelimiter();
}

template <>
void DataStreamWriter::write(libremidi::port_information& n)
{
  m_stream >> n.port >> n.manufacturer >> n.device_name >> n.port_name >> n.display_name
      >> n.api >> n.product >> n.serial >> n.container >> n.device;
  checkDelimiter();
}

template <>
void JSONReader::read(const libremidi::port_information& n)
{
  stream.StartObject();
  if(n.container.index())
    obj["Container"] = n.container;
  if(n.device.index())
    obj["DeviceIdentifier"] = n.device;
  obj["Port"] = n.port;
  obj["Manufacturer"] = n.manufacturer;
  obj["DeviceName"] = n.device_name;
  obj["PortName"] = n.port_name;
  obj["DisplayName"] = n.display_name;
  obj["API"] = n.api;
  if(!n.product.empty())
    obj["Product"] = n.product;
  if(!n.serial.empty())
    obj["Serial"] = n.serial;
  stream.EndObject();
}

template <>
void JSONWriter::write(libremidi::port_information& n)
{
  if(auto v = obj.tryGet("Container"))
    n.container <<= *v;
  if(auto v = obj.tryGet("DeviceIdentifier"))
    n.device <<= *v;
  n.port = obj["Port"].toUInt64();
  n.manufacturer = obj["Manufacturer"].toStdString();
  n.device_name = obj["DeviceName"].toStdString();
  n.port_name = obj["PortName"].toStdString();
  n.display_name = obj["DisplayName"].toStdString();

  // Legacy files only name the backend on the enclosing device.
  if(auto v = obj.tryGet("API"))
    n.api = (libremidi::API)v->toInt();
  else
    n.api = libremidi::API::UNSPECIFIED;
  if(auto v = obj.tryGet("Product"))
    n.product = v->toStdString();
  if(auto v = obj.tryGet("Serial"))
    n.serial = v->toStdString();
}

template <>
void DataStreamReader::read(const libremidi::input_port& n)
{
  read(static_cast<const libremidi::port_information&>(n));
}

template <>
void DataStreamWriter::write(libremidi::input_port& n)
{
  write(static_cast<libremidi::port_information&>(n));
}

template <>
void JSONReader::read(const libremidi::input_port& n)
{
  read(static_cast<const libremidi::port_information&>(n));
}

template <>
void JSONWriter::write(libremidi::input_port& n)
{
  write(static_cast<libremidi::port_information&>(n));
}

template <>
void DataStreamReader::read(const libremidi::output_port& n)
{
  read(static_cast<const libremidi::port_information&>(n));
}

template <>
void DataStreamWriter::write(libremidi::output_port& n)
{
  write(static_cast<libremidi::port_information&>(n));
}

template <>
void JSONReader::read(const libremidi::output_port& n)
{
  read(static_cast<const libremidi::port_information&>(n));
}

template <>
void JSONWriter::write(libremidi::output_port& n)
{
  write(static_cast<libremidi::port_information&>(n));
}

template <>
void DataStreamReader::read(const Protocols::MCUSpecificSettings& n)
{
  m_stream << n.input_handle << n.output_handle << n.api << n.mode;
  m_stream << (int32_t)n.maps.size();
  for(const auto& slot : n.maps)
    m_stream << slot.map << slot.channel << slot.level;
  insertDelimiter();
}

template <>
void DataStreamWriter::write(Protocols::MCUSpecificSettings& n)
{
  m_stream >> n.input_handle >> n.output_handle >> n.api >> n.mode;
  int32_t count{};
  m_stream >> count;
  if(count < 0 || count > 16)
    throw std::runtime_error("Corrupt save file - MCU device map count");
  n.maps.resize(count);
  for(auto& slot : n.maps)
    m_stream >> slot.map >> slot.channel >> slot.level;
  checkDelimiter();
}

template <>
void JSONReader::read(const Protocols::MCUSpecificSettings& n)
{
  obj["API"] = n.api;
  obj["Input"] = n.input_handle;
  obj["Output"] = n.output_handle;
  obj["Mode"] = (int)n.mode;

  // Only for the mode it belongs to: an empty map name would otherwise read as
  // a map whose package is missing.
  if(n.mode == Protocols::MCUSpecificSettings::MidiDeviceMap)
  {
    // Two lists rather than a list of pairs: the JSON helpers take a container
    // of strings and a container of ints as they are.
    QStringList maps;
    std::vector<int> channels;
    std::vector<int> levels;
    maps.reserve(n.maps.size());
    channels.reserve(n.maps.size());
    levels.reserve(n.maps.size());
    for(const auto& slot : n.maps)
    {
      maps.push_back(slot.map);
      channels.push_back(slot.channel);
      levels.push_back(slot.level);
    }
    obj["Maps"] = maps;
    obj["Channels"] = channels;
    obj["Levels"] = levels;
  }
}

template <>
void JSONWriter::write(Protocols::MCUSpecificSettings& n)
{
  n.api <<= obj["API"];
  n.input_handle <<= obj["Input"];
  n.output_handle <<= obj["Output"];

  const auto fallback
      = n.api == libremidi::API::UNSPECIFIED ? libremidi::midi1::default_api() : n.api;
  for(auto& port : n.input_handle)
    if(port.api == libremidi::API::UNSPECIFIED)
      port.api = fallback;
  for(auto& port : n.output_handle)
    if(port.api == libremidi::API::UNSPECIFIED)
      port.api = fallback;

  // A score with none of these keys is a Mackie Control device: the struct's
  // own default is the one a new device gets, not the one an old file meant.
  n.mode = Protocols::MCUSpecificSettings::MCU;
  if(auto mode = obj.tryGet("Mode"))
    n.mode = static_cast<Protocols::MCUSpecificSettings::Mode>(mode->toInt());
  if(auto maps = obj.tryGet("Maps"))
  {
    const auto names = maps->toArray();
    std::vector<int> channels;
    channels.reserve(names.Size());
    n.maps.reserve(names.Size());
    if(auto ch = obj.tryGet("Channels"))
      for(const auto& c : ch->toArray())
        channels.push_back(c.IsInt() ? c.GetInt() : 1);

    // Written since the level became optional; a score from before it has one.
    std::vector<int> levels;
    levels.reserve(names.Size());
    if(auto lv = obj.tryGet("Levels"))
      for(const auto& l : lv->toArray())
        levels.push_back(l.IsInt() ? l.GetInt() : 1);

    for(std::size_t i = 0; i < names.Size(); i++)
    {
      if(!names[i].IsString())
        continue;
      Protocols::MCUSpecificSettings::MapSlot slot;
      slot.map = QString::fromUtf8(names[i].GetString());
      if(i < channels.size())
        slot.channel = channels[i];
      slot.level = i < levels.size() ? bool(levels[i]) : true;
      n.maps.push_back(std::move(slot));
    }
  }
  else if(auto m = obj.tryGet("Map"))
  {
    // A document saved before one port could carry several devices.
    Protocols::MCUSpecificSettings::MapSlot slot;
    slot.map = m->toString();
    if(auto c = obj.tryGet("Channel"))
      slot.channel = c->toInt();
    n.maps.push_back(std::move(slot));
  }
}
