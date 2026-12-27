// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "MIDISpecificSettings.hpp"
#include "MidiPortSerialization.hpp"

template <>
void DataStreamReader::read(const Protocols::MIDISpecificSettings& n)
{
  m_stream << n.io << n.handle.api << n.createWholeTree << n.virtualPort
           << n.handle.container << n.handle.device << n.handle.port
           << n.handle.manufacturer << n.handle.product << n.handle.serial
           << n.handle.device_name << n.handle.port_name << n.handle.display_name
           << n.velocityZeroIsNoteOff << static_cast<int32_t>(n.controllers);
  insertDelimiter();
}

template <>
void DataStreamWriter::write(Protocols::MIDISpecificSettings& n)
{
  m_stream >> n.io >> n.handle.api >> n.createWholeTree >> n.virtualPort
      >> n.handle.container >> n.handle.device >> n.handle.port >> n.handle.manufacturer
      >> n.handle.product >> n.handle.serial >> n.handle.device_name
      >> n.handle.port_name >> n.handle.display_name >> n.velocityZeroIsNoteOff;

  int32_t controllers{};
  m_stream >> controllers;
  n.controllers
      = controllers == static_cast<int32_t>(libremidi::controller_translation::semantic)
            ? libremidi::controller_translation::semantic
            : libremidi::controller_translation::raw;
  checkDelimiter();
}

template <>
void JSONReader::read(const Protocols::MIDISpecificSettings& n)
{
  obj["API"] = n.handle.api;
  obj["IO"] = n.io;

  if(!get_if<libremidi_variant_alias::monostate>(&n.handle.container))
    obj["Container"] = n.handle.container;
  if(!get_if<libremidi_variant_alias::monostate>(&n.handle.device))
    obj["DeviceIdentifier"] = n.handle.device;

  obj["Port"] = n.handle.port;

  if(!n.handle.manufacturer.empty())
    obj["Manufacturer"] = n.handle.manufacturer;
  if(!n.handle.product.empty())
    obj["Product"] = n.handle.product;
  if(!n.handle.serial.empty())
    obj["Serial"] = n.handle.serial;
  if(!n.handle.device_name.empty())
    obj["DeviceName"] = n.handle.device_name;
  if(!n.handle.port_name.empty())
    obj["PortName"] = n.handle.port_name;
  if(!n.handle.display_name.empty())
    obj["DisplayName"] = n.handle.display_name;

  obj["CreateWholeTree"] = n.createWholeTree;
  obj["VirtualPort"] = n.virtualPort;
  obj["VelocityZeroIsNoteOff"] = n.velocityZeroIsNoteOff;
  obj["ControllerTranslation"] = static_cast<int>(n.controllers);
}

template <>
void JSONWriter::write(Protocols::MIDISpecificSettings& n)
{
  n.io <<= obj["IO"];

  if(auto ep = obj.tryGet("Endpoint"))
  {
    // Old save format
    n.handle.port_name = ep->toStdString();
    n.handle.display_name = ep->toStdString();
  }
  else
  {
    n.handle.port = obj["Port"].toUInt64();
    if(auto v = obj.tryGet("Container"))
      n.handle.container <<= *v;
    if(auto v = obj.tryGet("DeviceIdentifier"))
      n.handle.device <<= *v;
    if(auto v = obj.tryGet("Manufacturer"))
      n.handle.manufacturer = v->toStdString();
    if(auto v = obj.tryGet("Product"))
      n.handle.product = v->toStdString();
    if(auto v = obj.tryGet("Serial"))
      n.handle.serial = v->toStdString();
    if(auto v = obj.tryGet("DeviceName"))
      n.handle.device_name = v->toStdString();
    if(auto v = obj.tryGet("PortName"))
      n.handle.port_name = v->toStdString();
    if(auto v = obj.tryGet("DisplayName"))
      n.handle.display_name = v->toStdString();
  }

  if(auto it = obj.tryGet("CreateWholeTree"))
    n.createWholeTree = it->toBool();
  else
    n.createWholeTree = true;

  if(auto it = obj.tryGet("API"))
    n.handle.api = (libremidi::API)it->toInt();
  else
    n.handle.api = libremidi::midi1::default_api();

  if(auto it = obj.tryGet("VirtualPort"))
    n.virtualPort = it->toBool();
  else
    n.virtualPort = false;

  if(auto it = obj.tryGet("VelocityZeroIsNoteOff"))
    n.velocityZeroIsNoteOff = it->toBool();
  else
    n.velocityZeroIsNoteOff = false;

  // Devices saved without it forward their controllers as they are.
  n.controllers = libremidi::controller_translation::raw;
  if(auto it = obj.tryGet("ControllerTranslation"))
    if(it->toInt() == static_cast<int>(libremidi::controller_translation::semantic))
      n.controllers = libremidi::controller_translation::semantic;
}
