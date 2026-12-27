// SPDX-License-Identifier: MIT
#include "Discovery.hpp"

#include <ossia/detail/flat_map.hpp>

#include <QNetworkDatagram>
#include <QNetworkProxy>
#include <QTimer>
#include <QUdpSocket>

#include <algorithm>
#include <vector>

namespace PixLite
{
namespace
{
const QHostAddress requestGroup{QStringLiteral("239.255.251.1")};
const QHostAddress responseGroup{QStringLiteral("239.255.251.2")};
}

struct Discovery::State
{
  struct Channel final : QObject
  {
    State& scan;
    DiscoveryNetwork network;
    QUdpSocket socket{this};
    QTimer timer{this};
    ossia::flat_set<quint64> seen;
    std::size_t baseline{};
    int cycles{};
    bool broadcast{};
    bool stopped{};

    Channel(State& state, DiscoveryNetwork value)
        : scan{state}
        , network{std::move(value)}
    {
      socket.setProxy(QNetworkProxy::NoProxy);
      timer.setSingleShot(true);
      connect(&socket, &QUdpSocket::readyRead, this, [this] { receive(); });
      connect(&timer, &QTimer::timeout, this, [this] {
        const bool changed = seen.size() != baseline;
        if(changed && cycles < 8)
          send();
        else if(changed)
        {
          scan.result.limited = true;
          stop();
        }
        else if(!broadcast)
        {
          broadcast = true;
          cycles = 0;
          send();
        }
        else
          stop();
      });
      if(!network.adapter.isValid()
         || network.address.protocol() != QAbstractSocket::IPv4Protocol
         || network.address.isNull() || !scan.port
         || !socket.bind(QHostAddress::AnyIPv4, 0, QUdpSocket::DontShareAddress))
      {
        stopped = true;
        scan.result.networkError = true;
        return;
      }
      socket.setMulticastInterface(network.adapter);
      socket.setSocketOption(QAbstractSocket::MulticastTtlOption, 255);
      socket.setSocketOption(QAbstractSocket::MulticastLoopbackOption, 1);
      if(!socket.joinMulticastGroup(responseGroup, network.adapter))
        scan.networkFailure(socket, QStringLiteral("Join multicast"));
    }

    void stop()
    {
      stopped = true;
      timer.stop();
      socket.close();
      scan.checkFinished();
    }

    void send()
    {
      if(stopped || scan.finishing)
        return;
      baseline = seen.size();
      ++cycles;
      const auto requests = discoveryRequests(scan.known);
      if(requests.empty())
      {
        scan.limit();
        return;
      }
      for(const auto& request : requests)
      {
        if(scan.result.requests == 128)
        {
          scan.limit();
          return;
        }
        ++scan.result.requests;
        QNetworkDatagram datagram{
            request, broadcast ? QHostAddress{QHostAddress::Broadcast} : requestGroup,
            scan.port};
        datagram.setSender(network.address, socket.localPort());
        datagram.setInterfaceIndex(network.adapter.index());
        if(socket.writeDatagram(datagram) != request.size())
          scan.networkFailure(socket, QStringLiteral("Send discovery"));
      }
      timer.start(350);
    }

    void receive()
    {
      if(stopped || scan.finishing)
        return;
      // Bound both memory and work per event-loop turn, including unrelated UDP.
      for(int i = 0; i < 64 && socket.hasPendingDatagrams(); ++i)
      {
        if(scan.result.datagrams == 4096)
        {
          scan.limit();
          return;
        }
        ++scan.result.datagrams;
        if(socket.pendingDatagramSize() > 16384)
        {
          socket.receiveDatagram(0);
          continue;
        }
        const auto datagram = socket.receiveDatagram();
        if(datagram.senderAddress().protocol() != QAbstractSocket::IPv4Protocol
           || (datagram.interfaceIndex()
               && datagram.interfaceIndex()
                      != static_cast<uint>(network.adapter.index())))
          continue;
        const auto device = discoveryResponse(datagram.data());
        if(!device)
          continue;
        if(!scan.known.contains(device->mac) && scan.known.size() == 256)
        {
          scan.limit();
          return;
        }
        seen.insert(device->mac);
        scan.known.insert(device->mac);
        auto [it, inserted] = scan.devices.try_emplace(
            device->mac, DiscoveryObservation{*device, {}, false, false});
        auto& entry = it->second;
        if(!inserted && entry.device.address != device->address)
          entry.device.conflicted = true;
        const auto name = network.adapter.humanReadableName();
        if(!entry.interfaces.contains(name))
          entry.interfaces.append(name);
        if(datagram.destinationAddress() == responseGroup)
          entry.multicast = true;
        else
          entry.broadcast = true;
      }
      if(socket.hasPendingDatagrams())
        QMetaObject::invokeMethod(this, [this] { receive(); }, Qt::QueuedConnection);
    }
  };

  Discovery& owner;
  const quint64 generation;
  const quint16 port;
  Completion completion;
  QTimer deadline{&owner};
  std::vector<std::unique_ptr<Channel>> channels;
  ossia::flat_map<quint64, DiscoveryObservation> devices;
  ossia::flat_set<quint64> known;
  DiscoveryResult result;
  bool finishing{};

  void networkFailure(const QUdpSocket& socket, const QString& operation)
  {
    result.networkError = true;
    const QString message = operation + QStringLiteral(": ") + socket.errorString();
    if(result.errors.size() < 16 && !result.errors.contains(message.left(160)))
      result.errors.append(message.left(160));
  }

  State(Discovery& object, Completion callback, quint16 devicePort)
      : owner{object}
      , generation{object.m_generation}
      , port{devicePort}
      , completion{std::move(callback)}
  {
    deadline.setSingleShot(true);
    QObject::connect(&deadline, &QTimer::timeout, &owner, [this] { limit(); });
  }

  void checkFinished()
  {
    if(finishing
       || !std::all_of(channels.begin(), channels.end(), [](const auto& channel) {
      return channel->stopped;
    }))
      return;
    finishing = true;
    deadline.stop();
    QMetaObject::invokeMethod(&owner, [object = &owner, epoch = generation] {
      object->finish(epoch);
    }, Qt::QueuedConnection);
  }

  void limit()
  {
    result.limited = true;
    for(auto& channel : channels)
      channel->stop();
    checkFinished();
  }
};

Discovery::Discovery(QObject* parent)
    : QObject{parent}
{
}

Discovery::~Discovery() = default;

void Discovery::cancel()
{
  ++m_generation;
  m_state.reset();
}

void Discovery::start(Completion completion)
{
  QList<DiscoveryNetwork> networks;
  for(const auto& adapter : QNetworkInterface::allInterfaces())
  {
    const auto flags = adapter.flags();
    if(!flags.testFlag(QNetworkInterface::IsUp)
       || !flags.testFlag(QNetworkInterface::IsRunning)
       || flags.testFlag(QNetworkInterface::IsLoopBack))
      continue;
    for(const auto& address : adapter.addressEntries())
      if(address.ip().protocol() == QAbstractSocket::IPv4Protocol
         && !address.ip().isNull())
      {
        networks.append({adapter, address.ip()});
        break;
      }
  }
  start(std::move(networks), std::move(completion));
}

void Discovery::start(
    QList<DiscoveryNetwork> networks, Completion completion, quint16 port)
{
  cancel();
  m_state = std::make_unique<State>(*this, std::move(completion), port);
  auto& state = *m_state;
  if(networks.size() > 8)
  {
    state.result.limited = true;
    networks = networks.first(8);
  }
  if(networks.empty())
    state.result.networkError = true;
  for(auto& network : networks)
    state.channels.push_back(
        std::make_unique<State::Channel>(state, std::move(network)));
  state.deadline.start(8000);
  for(auto& channel : state.channels)
    channel->send();
  state.checkFinished();
}

void Discovery::finish(quint64 generation)
{
  if(generation != m_generation || !m_state)
    return;
  auto completion = std::move(m_state->completion);
  auto result = std::move(m_state->result);
  for(auto& [mac, observation] : m_state->devices)
    result.devices.append(std::move(observation));
  // A shared IP cannot identify which physical controller would receive HTTP.
  for(auto& device : result.devices)
    for(const auto& other : result.devices)
      if(device.device.mac != other.device.mac
         && device.device.address == other.device.address)
        device.device.conflicted = true;
  m_state.reset();
  ++m_generation;
  if(completion)
    completion(std::move(result));
}
}
