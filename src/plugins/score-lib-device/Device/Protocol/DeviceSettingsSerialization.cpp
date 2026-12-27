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

#include <string_view>

SCORE_SERALIZE_DATASTREAM_DEFINE(Device::DeviceSettings)

// The settings of a protocol that is not there are the JSON they were read
// from, for the document to be saved with them.
static void writeUnknownSettings(JSONReader& r, const QByteArray& settings)
{
  const auto doc = readJson(settings);
  if(!doc.IsObject())
    return;
  for(const auto& [key, value] : doc.GetObject())
  {
    const std::string_view name{key.GetString(), key.GetStringLength()};
    if(name == r.strings.Name || name == r.strings.Protocol)
      continue;
    r.stream.Key(key.GetString(), key.GetStringLength());
    value.Accept(r.stream);
  }
}

template <>
SCORE_LIB_DEVICE_EXPORT void DataStreamReader::read(const Device::DeviceSettings& n)
{
  m_stream << n.name << n.protocol;

  // TODO try to see if this pattern is refactorable with the similar thing
  // usef for CurveSegmentData.

  auto& pl = components.interfaces<Device::ProtocolFactoryList>();
  auto prot = pl.get(n.protocol);
  if(prot)
  {
    prot->serializeProtocolSpecificSettings(n.deviceSpecificSettings, this->toVariant());
  }
  else
  {
    m_stream << n.deviceSpecificSettings.toByteArray();
  }

  insertDelimiter();
}

template <>
SCORE_LIB_DEVICE_EXPORT void DataStreamWriter::write(Device::DeviceSettings& n)
{
  m_stream >> n.name >> n.protocol;

  auto& pl = components.interfaces<Device::ProtocolFactoryList>();
  auto prot = pl.get(n.protocol);
  if(prot)
  {
    n.deviceSpecificSettings = prot->makeProtocolSpecificSettings(this->toVariant());
  }
  else
  {
    QByteArray settings;
    m_stream >> settings;
    if(!settings.isEmpty())
      n.deviceSpecificSettings = settings;
  }

  checkDelimiter();
}

template <>
SCORE_LIB_DEVICE_EXPORT void JSONReader::read(const Device::DeviceSettings& n)
{
  stream.StartObject();
  obj[strings.Name] = n.name;
  obj[strings.Protocol] = n.protocol;

  auto& pl = components.interfaces<Device::ProtocolFactoryList>();
  auto prot = pl.get(n.protocol);
  if(prot)
  {
    prot->serializeProtocolSpecificSettings(n.deviceSpecificSettings, this->toVariant());
  }
  else
  {
    writeUnknownSettings(*this, n.deviceSpecificSettings.toByteArray());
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
    else if(base.MemberCount() > 2)
    {
      JSONReader settings;
      base.Accept(settings.stream);
      n.deviceSpecificSettings = settings.toByteArray();
    }
  }
}
