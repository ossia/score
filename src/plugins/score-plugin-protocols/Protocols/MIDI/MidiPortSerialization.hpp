#pragma once
#include <score/serialization/BoostVariant2Serialization.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONValueVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>
#include <score/serialization/StdVariantSerialization.hpp>

#include <QByteArray>
#include <QDataStream>
#include <QIODevice>

#include <libremidi/types.hpp>

JSON_METADATA(libremidi::usb_device_identifier, "usb_device_identifier")
JSON_METADATA(libremidi::uuid, "uuid")

template <>
inline void DataStreamReader::read(const ossia::monostate& n)
{
}
template <>
inline void DataStreamWriter::write(ossia::monostate& n)
{
}
template <>
inline void JSONReader::read(const ossia::monostate& n)
{
  stream.Null();
}
template <>
inline void JSONWriter::write(ossia::monostate& n)
{
}

template <>
inline void DataStreamReader::read(const uint64_t& n)
{
  m_stream.stream << n;
}
template <>
inline void DataStreamWriter::write(uint64_t& n)
{
  m_stream.stream >> n;
}
template <>
inline void JSONReader::read(const uint64_t& n)
{
  stream.Uint64(n);
}
template <>
inline void JSONWriter::write(uint64_t& n)
{
  n = base.GetUint64();
}

template <>
inline void DataStreamReader::read(const libremidi::uuid& n)
{
  m_stream.stream.writeRawData((const char*)n.bytes.data(), n.bytes.size());
}
template <>
inline void DataStreamWriter::write(libremidi::uuid& n)
{
  m_stream.stream.readRawData((char*)n.bytes.data(), n.bytes.size());
}

template <>
inline void DataStreamReader::read(const libremidi::usb_device_identifier& n)
{
  m_stream << n.vendor_id << n.product_id;
}
template <>
inline void DataStreamWriter::write(libremidi::usb_device_identifier& n)
{
  m_stream >> n.vendor_id >> n.product_id;
}

template <>
inline void JSONReader::read(const libremidi::uuid& n)
{
  auto uid = score::uuids::toByteArray(
      *reinterpret_cast<const score::uuids::uuid*>(n.bytes.data()));
  stream.String(uid.data(), uid.size());
}
template <>
inline void JSONWriter::write(libremidi::uuid& n)
{
  if(base.GetStringLength() >= 36)
  {
    auto uid = score::uuids::string_generator::compute(
        base.GetString(), base.GetString() + base.GetStringLength());
    memcpy(n.bytes.data(), uid.data, n.bytes.size());
  }
}

template <>
inline void JSONReader::read(const libremidi::usb_device_identifier& n)
{
  stream.StartArray();
  stream.Int(n.vendor_id);
  stream.Int(n.product_id);
  stream.EndArray();
}
template <>
inline void JSONWriter::write(libremidi::usb_device_identifier& n)
{
  const auto& arr = base.GetArray();
  n.vendor_id = arr[0].GetInt();
  n.product_id = arr[1].GetInt();
}
