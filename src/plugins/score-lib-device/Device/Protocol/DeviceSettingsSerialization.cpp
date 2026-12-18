// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "DeviceSettings.hpp"
#include "ProtocolFactoryInterface.hpp"

#include <Device/Protocol/ProtocolList.hpp>

#include <score/application/ApplicationContext.hpp>
#include <score/plugins/InterfaceList.hpp>
#include <score/plugins/StringFactoryKey.hpp>
#include <score/plugins/StringFactoryKeySerialization.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONValueVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <QDebug>
SCORE_SERALIZE_DATASTREAM_DEFINE(Device::DeviceSettings)

namespace
{
const Device::UnknownProtocolSettings* unknownSettings(const Device::DeviceSettings& n)
{
  const auto& v = n.deviceSpecificSettings;
  return v.metaType() == QMetaType::fromType<Device::UnknownProtocolSettings>()
             ? static_cast<const Device::UnknownProtocolSettings*>(v.constData())
             : nullptr;
}
}

// The protocol's part is length-prefixed, and preceded by the JSON of a device
// whose protocol is not in this build: either can be kept without the
// protocol, and given to it once it is there.
template <>
SCORE_LIB_DEVICE_EXPORT void DataStreamReader::read(const Device::DeviceSettings& n)
{
  m_stream << n.name << n.protocol;

  if(auto unknown = unknownSettings(n))
  {
    m_stream << unknown->json << unknown->binary;
  }
  else
  {
    QByteArray specific;
    auto& pl = components.interfaces<Device::ProtocolFactoryList>();
    if(auto prot = pl.get(n.protocol))
    {
      DataStreamReader sub{&specific};
      prot->serializeProtocolSpecificSettings(n.deviceSpecificSettings, sub.toVariant());
    }
    else
    {
      qDebug() << "Warning: could not serialize device " << n.name;
    }
    m_stream << QByteArray{} << specific;
  }

  insertDelimiter();
}

template <>
SCORE_LIB_DEVICE_EXPORT void DataStreamWriter::write(Device::DeviceSettings& n)
{
  QByteArray json, specific;
  m_stream >> n.name >> n.protocol >> json >> specific;

  auto& pl = components.interfaces<Device::ProtocolFactoryList>();
  if(auto prot = pl.get(n.protocol))
  {
    if(!json.isEmpty())
    {
      const auto doc = readJson(json);
      JSONWriter sub{doc};
      n.deviceSpecificSettings = prot->makeProtocolSpecificSettings(sub.toVariant());
    }
    else
    {
      DataStreamWriter sub{specific};
      n.deviceSpecificSettings = prot->makeProtocolSpecificSettings(sub.toVariant());
    }
  }
  else
  {
    qDebug() << "Warning: could not load device " << n.name;
    if(!json.isEmpty() || !specific.isEmpty())
      n.deviceSpecificSettings = QVariant::fromValue(
          Device::UnknownProtocolSettings{std::move(json), std::move(specific)});
  }

  checkDelimiter();
}

template <>
SCORE_LIB_DEVICE_EXPORT void JSONReader::read(const Device::DeviceSettings& n)
{
  stream.StartObject();
  obj[strings.Name] = n.name;
  obj[strings.Protocol] = n.protocol;

  if(auto unknown = unknownSettings(n))
  {
    // Everything but the name, which may have changed, and the protocol
    if(!unknown->json.isEmpty())
    {
      const auto saved = readJson(unknown->json);
      if(saved.IsObject())
      {
        for(const auto& member : saved.GetObject())
        {
          const std::string_view key{
              member.name.GetString(), member.name.GetStringLength()};
          if(key == strings.Name || key == strings.Protocol)
            continue;
          stream.Key(member.name.GetString(), member.name.GetStringLength());
          member.value.Accept(stream);
        }
      }
    }
    else
    {
      qDebug() << "Warning: the settings of device " << n.name
               << " are only known in the binary format";
    }
  }
  else
  {
    auto& pl = components.interfaces<Device::ProtocolFactoryList>();
    if(auto prot = pl.get(n.protocol))
    {
      prot->serializeProtocolSpecificSettings(n.deviceSpecificSettings, this->toVariant());
    }
    else
    {
      qDebug() << "Warning: could not serialize device " << n.name;
    }
  }
  stream.EndObject();
}

template <>
SCORE_LIB_DEVICE_EXPORT void JSONWriter::write(Device::DeviceSettings& n)
{
  n.name = obj[strings.Name].toString();
  n.protocol <<= obj[strings.Protocol];

  auto pl = components.findInterfaces<Device::ProtocolFactoryList>();
  if(pl)
  {
    if(auto prot = pl->get(n.protocol))
    {
      n.deviceSpecificSettings = prot->makeProtocolSpecificSettings(this->toVariant());
    }
    else
    {
      qDebug() << "Warning: could not load device " << n.name;
      n.deviceSpecificSettings
          = QVariant::fromValue(Device::UnknownProtocolSettings{jsonToByteArray(base), {}});
    }
  }
}
