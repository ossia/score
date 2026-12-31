// SPDX-License-Identifier: MIT
#pragma once
#include "DiscoveryProtocol.hpp"

#include <QNetworkInterface>
#include <QObject>
#include <QStringList>

#include <functional>
#include <memory>

namespace PixLite
{
struct DiscoveryNetwork
{
  QNetworkInterface adapter;
  QHostAddress address;
};

struct DiscoveryObservation
{
  DiscoveredDevice device;
  QStringList interfaces;
  bool multicast{};
  bool broadcast{};
};

struct DiscoveryResult
{
  QList<DiscoveryObservation> devices;
  bool limited{};
  bool networkError{};
  QStringList errors;
  int requests{};
  int datagrams{};
};

// One bounded scan. Construction, cancellation and destruction send no packets.
// Completion runs outside socket/timer callbacks and may delete this object.
class Discovery final : public QObject
{
public:
  using Completion = std::function<void(DiscoveryResult)>;
  explicit Discovery(QObject* parent = nullptr);
  ~Discovery() override;
  void start(Completion completion);
  void
  start(QList<DiscoveryNetwork> networks, Completion completion, quint16 port = 49151);
  void cancel();

private:
  struct State;
  void finish(quint64 generation);
  quint64 m_generation{};
  std::unique_ptr<State> m_state;
};
}
