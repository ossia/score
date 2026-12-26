// SPDX-License-Identifier: MIT
#pragma once
#include "Client.hpp"

#include <Device/Protocol/DeviceInterface.hpp>

#include <QHash>
#include <QTimer>

#include <chrono>
#include <memory>
#include <optional>

namespace PixLite
{
struct Mailbox;
class Device final : public ::Device::OwningDeviceInterface
{
  W_OBJECT(Device)

  // Keep saved preparation in sync even when the player has no listener.
  void reportUnobservedValue(const State::Address& addr, const ossia::value& v)
  {
    if(m_callbacks.find(addr) == m_callbacks.end())
      valueUpdated(addr, v);
  }

public:
  using CueClock = std::chrono::steady_clock;
  static constexpr auto cueLifetime = std::chrono::milliseconds{250};
  explicit Device(const ::Device::DeviceSettings& settings);
  ~Device() override;
  void setupContextMenu(QMenu& menu) const override;
  bool reconnect() override;
  void disconnect() override;
  void recreate(const ::Device::Node&) override;
  void addNode(const ::Device::Node&) override;
  ::Device::Node refresh() override;

  QObject* showtime() { return &m_client; }
  W_PROPERTY(QObject*, showtime READ showtime CONSTANT)
  QString endpoint() const;
  void endpointChanged() W_SIGNAL(endpointChanged);
  W_PROPERTY(QString, endpoint READ endpoint NOTIFY endpointChanged)
  void connectSession(QString password);
  W_SLOT(connectSession)
  bool trigger(QString path);
  W_SLOT(trigger)
  bool dispatch(
      const QString& path, const ossia::value& value, quint64 epoch,
      const QString& preparedShow, bool output, CueClock::time_point deadline);
  void reject(const QString& reason);

private:
  struct WaitingCue
  {
    QString path;
    ossia::value value;
    quint64 epoch;
    QString prepared;
    CueClock::time_point deadline;
    QString rejection;
  };
  void perform(const QString&, const ossia::value&, quint64, const QString&);
  void tryWaitingCue();
  void releaseReservation();
  void clearCueValue(const QString&);
  void updateFeedback();
  Client m_client;
  QTimer m_waitTimer;
  std::optional<WaitingCue> m_waiting;
  std::shared_ptr<Mailbox> m_mailbox;
  QHash<QString, ossia::net::parameter_base*> m_parameters;
};
}
