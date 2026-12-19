// SPDX-License-Identifier: MIT
#include "DiscoveryProtocol.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

#include <cmath>

#include <algorithm>

namespace PixLite
{
namespace
{
// ADAR packets begin with "DiscProt", direction, message type and version.
const QByteArray requestHeader = QByteArray::fromHex("4469736350726f7412010101");
const QByteArray responseHeader = QByteArray::fromHex("4469736350726f7421020101");
constexpr quint64 lastMac = 0xffffffffffff;

bool isIntegerInRange(const QJsonValue& value, double minimum, double maximum)
{
  const double number = value.toDouble();
  return value.isDouble() && number >= minimum && number <= maximum
         && std::floor(number) == number;
}

void appendBigEndian(QByteArray& packet, quint64 value, int bytes)
{
  for(int i = bytes - 1; i >= 0; --i)
    packet.append(static_cast<char>((value >> (i * 8)) & 0xff));
}

bool isValidText(const QJsonValue& value, int maximumLength, bool allowEmpty = false)
{
  if(!value.isString() || value.toString().size() > maximumLength
     || (!allowEmpty && value.toString().isEmpty()))
    return false;
  for(const auto character : value.toString())
    if(character.isNull() || character.category() == QChar::Other_Control)
      return false;
  return true;
}
}

int supportedApiMinor(const QJsonArray& versions)
{
  // The API represents minor versions as an inclusive [minimum, maximum] range.
  constexpr int firstSupportedMinor = 9;
  constexpr int lastSupportedMinor = 10;
  int bestMinor = 0;
  for(const auto& entry : versions)
  {
    const auto version = entry.toObject();
    const auto minorRange = version.value("min").toArray();
    if(version.value("maj") != "v1" || minorRange.size() != 2
       || !isIntegerInRange(minorRange[0], 0, 65535)
       || !isIntegerInRange(minorRange[1], 0, 65535))
      continue;
    const int minor = std::min(lastSupportedMinor, minorRange[1].toInt());
    if(minor >= firstSupportedMinor && minorRange[0].toInt() <= minor)
      bestMinor = std::max(bestMinor, minor);
  }
  return bestMinor;
}

QList<QByteArray> discoveryRequests(const QSet<quint64>& known)
{
  if(known.size() > 256)
    return {};
  auto sorted = known.values();
  std::sort(sorted.begin(), sorted.end());
  if(!sorted.empty() && sorted.back() > lastMac)
    return {};
  // A request covers an inclusive MAC range and can exclude up to 50 known
  // devices. Split the entire address space into adjacent ranges so unknown
  // devices between two known addresses can still respond.
  QList<QByteArray> requests;
  quint64 first = 0;
  qsizetype offset = 0;
  do
  {
    const auto count = std::min<qsizetype>(50, sorted.size() - offset);
    const auto last
        = offset + count < sorted.size() ? sorted[offset + count - 1] : lastMac;
    auto packet = requestHeader;
    appendBigEndian(packet, pixLiteMk3Family, 4);
    appendBigEndian(packet, 0xffffffff, 4);
    appendBigEndian(packet, first, 6);
    appendBigEndian(packet, last, 6);
    appendBigEndian(packet, count, 2);
    for(qsizetype i = 0; i < count; ++i)
      appendBigEndian(packet, sorted[offset + i], 6);
    requests.append(std::move(packet));
    offset += count;
    first = last + 1;
  } while(offset < sorted.size());
  return requests;
}

std::optional<DiscoveredDevice> discoveryResponse(const QByteArray& packet)
{
  if(packet.size() <= 12 || packet.size() > 16384 || !packet.startsWith(responseHeader))
    return {};
  QJsonParseError error;
  const auto document = QJsonDocument::fromJson(packet.mid(12), &error);
  const auto object = document.object();
  const auto mac = object.value("macAddr").toString();
  const auto recovery = object.value("inEmergRecovery");
  static const QRegularExpression macPattern{
      QRegularExpression::anchoredPattern(QStringLiteral("[0-9A-Fa-f]{12}"))};
  QHostAddress address;
  if(error.error != QJsonParseError::NoError || !document.isObject()
     || !isIntegerInRange(object.value("prodFamily"), pixLiteMk3Family, pixLiteMk3Family)
     || !macPattern.match(mac).hasMatch() || !object.value("ipAddr").isString()
     || !address.setAddress(object.value("ipAddr").toString())
     || address.protocol() != QAbstractSocket::IPv4Protocol
     || !isValidText(object.value("prodName"), 63) || !object.value("hasWebIf").isBool())
    return {};
  if(!recovery.isUndefined() && !recovery.isBool())
    return {};
  // Firmware 4.0.0 can omit the recovery flag in normal replies. Require
  // firmware and the normal API metadata below in that case (ADAR section 5.1.2).
  if(recovery.isUndefined() && !isValidText(object.value("fwVer"), 63))
    return {};
  const auto numericMac = mac.toULongLong(nullptr, 16);
  const auto ip = address.toIPv4Address();
  if(numericMac == 0 || numericMac == lastMac || ((numericMac >> 40) & 1) || ip == 0
     || ip == 0xffffffff || address.isMulticast() || address.isLoopback())
    return {};
  DiscoveredDevice result;
  result.mac = numericMac;
  result.address = address;
  result.product = object.value("prodName").toString();
  result.emergency = recovery.toBool();
  result.webInterface = object.value("hasWebIf").toBool();
  // Recovery discovery deliberately lacks the normal API/firmware metadata.
  if(result.emergency)
    return result;
  if(!object.value("apiVer").isArray()
     || !isValidText(object.value("nickname"), 63, true)
     || !object.value("authReqd").isBool())
    return {};
  result.nickname = object.value("nickname").toString();
  const auto versions = object.value("apiVer").toArray();
  if(versions.size() > 16)
    return {};
  result.apiMinor = supportedApiMinor(versions);
  return result;
}
}
