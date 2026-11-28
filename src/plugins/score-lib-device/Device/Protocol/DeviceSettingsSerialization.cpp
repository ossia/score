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
constexpr int32_t sync_marker = 0x53594E43;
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
    qDebug() << "Warning: could not serialize device " << n.name;
  }

  // Streams written before the sync settings existed have the delimiter here
  if(!n.sync.empty())
  {
    m_stream << sync_marker << int32_t(n.sync.size());
    for(const auto& s : n.sync)
    {
      m_stream << s.kind << s.receive << s.send << int32_t(s.options.size());
      for(auto it = s.options.cbegin(); it != s.options.cend(); ++it)
        m_stream << it.key() << it.value();
    }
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
    qDebug() << "Warning: could not load device " << n.name;
  }

  n.sync.clear();
  int32_t next{};
  m_stream >> next;
  if(next == sync_marker)
  {
    int32_t count{};
    m_stream >> count;
    for(int32_t i = 0; i < count && i < 1024; i++)
    {
      Device::SyncEndpointSettings s;
      int32_t options{};
      m_stream >> s.kind >> s.receive >> s.send >> options;
      for(int32_t k = 0; k < options && k < 1024; k++)
      {
        QString key, value;
        m_stream >> key >> value;
        s.options[key] = value;
      }
      n.sync.push_back(std::move(s));
    }
    checkDelimiter();
  }
  else if(next != int32_t(0xDEADBEEF))
  {
    qDebug() << "Warning: corrupt device settings for" << n.name;
  }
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
    qDebug() << "Warning: could not serialize device " << n.name;
  }

  if(!n.sync.empty())
  {
    stream.Key("Sync");
    stream.StartArray();
    for(const auto& s : n.sync)
    {
      stream.StartObject();
      stream.Key("Kind");
      stream.String(s.kind.toStdString());
      stream.Key("Receive");
      stream.Bool(s.receive);
      stream.Key("Send");
      stream.Bool(s.send);
      stream.Key("Options");
      stream.StartObject();
      for(auto it = s.options.cbegin(); it != s.options.cend(); ++it)
      {
        stream.Key(it.key().toStdString());
        stream.String(it.value().toStdString());
      }
      stream.EndObject();
      stream.EndObject();
    }
    stream.EndArray();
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
    }
  }

  n.sync.clear();
  if(auto sync = obj.tryGet("Sync"); sync && sync->obj.IsArray())
  {
    for(const auto& v : sync->toArray())
    {
      if(!v.IsObject())
        continue;
      Device::SyncEndpointSettings s;
      if(auto k = v.FindMember("Kind"); k != v.MemberEnd() && k->value.IsString())
        s.kind = QString::fromUtf8(k->value.GetString());
      if(auto r = v.FindMember("Receive"); r != v.MemberEnd() && r->value.IsBool())
        s.receive = r->value.GetBool();
      if(auto r = v.FindMember("Send"); r != v.MemberEnd() && r->value.IsBool())
        s.send = r->value.GetBool();
      if(auto o = v.FindMember("Options"); o != v.MemberEnd() && o->value.IsObject())
        for(auto it = o->value.MemberBegin(); it != o->value.MemberEnd(); ++it)
          if(it->value.IsString())
            s.options[QString::fromUtf8(it->name.GetString())]
                = QString::fromUtf8(it->value.GetString());
      n.sync.push_back(std::move(s));
    }
  }
}
