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

// A .score file of a device known only by the protocol's part of the binary
// format (a .scorebin opened without the protocol): that part, in base64. The
// protocol reads it back in a build that has it, of the same version as the
// binary format.
constexpr char binarySettingsKey[] = "ProtocolSettingsDataStream";

bool isCommonKey(std::string_view key)
{
  return key == score::StringConstant().Name || key == score::StringConstant().Protocol;
}

// Whether a saved device has more than its name and its protocol
bool hasProtocolSettings(const rapidjson::Value& device)
{
  if(!device.IsObject())
    return false;
  for(const auto& member : device.GetObject())
    if(!isCommonKey({member.name.GetString(), member.name.GetStringLength()}))
      return true;
  return false;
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
          if(isCommonKey({member.name.GetString(), member.name.GetStringLength()}))
            continue;
          stream.Key(member.name.GetString(), member.name.GetStringLength());
          member.value.Accept(stream);
        }
      }
    }
    else if(!unknown->binary.isEmpty())
    {
      obj[binarySettingsKey] = unknown->binary.toBase64();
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
    QByteArray binary;
    if(auto b = obj.tryGet(binarySettingsKey); b && b->obj.IsString())
      binary = QByteArray::fromBase64(b->toByteArray());

    if(auto prot = pl->get(n.protocol))
    {
      if(!binary.isEmpty())
      {
        try
        {
          DataStreamWriter sub{binary};
          n.deviceSpecificSettings
              = prot->makeProtocolSpecificSettings(sub.toVariant());
          return;
        }
        catch(const std::exception& e)
        {
          qDebug() << "Warning: the settings of device " << n.name
                   << " could not be read: " << e.what();
        }
      }
      n.deviceSpecificSettings = prot->makeProtocolSpecificSettings(this->toVariant());
    }
    else
    {
      qDebug() << "Warning: could not load device " << n.name;
      if(!binary.isEmpty())
        n.deviceSpecificSettings = QVariant::fromValue(
            Device::UnknownProtocolSettings{{}, std::move(binary)});
      else if(hasProtocolSettings(base))
        n.deviceSpecificSettings = QVariant::fromValue(
            Device::UnknownProtocolSettings{jsonToByteArray(base), {}});
    }
  }
}
