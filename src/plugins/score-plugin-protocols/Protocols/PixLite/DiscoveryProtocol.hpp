// SPDX-License-Identifier: MIT
#pragma once
#include <ossia/detail/flat_set.hpp>

#include <QByteArray>
#include <QHostAddress>
#include <QJsonArray>
#include <QList>
#include <QString>

#include <optional>

namespace PixLite
{
inline constexpr quint32 pixLiteMk3Family = 0x50697833; // "Pix3" in network byte order

// Highest supported minor advertised by the controller, or zero.
int supportedApiMinor(const QJsonArray& versions);

struct DiscoveredDevice
{
  quint64 mac{};
  QHostAddress address;
  QString product;
  QString nickname;
  bool emergency{};
  bool webInterface{};
  int apiMinor{};
  bool conflicted{};

  bool connectable() const
  {
    return !emergency && webInterface && apiMinor && !conflicted;
  }
};

// ADAR V1.0, V20211022, sections 3 to 5.1. Discovery only.
// These functions do no I/O and cannot construct configuration/recovery packets.
QList<QByteArray> discoveryRequests(const ossia::flat_set<quint64>& known);
std::optional<DiscoveredDevice> discoveryResponse(const QByteArray& packet);
}
