#pragma once
#include <Device/Protocol/DeviceSettings.hpp>

#include <score/plugins/Interface.hpp>
#include <score/plugins/InterfaceList.hpp>

#include <ossia/sync/nodes.hpp>
#include <ossia/sync/endpoint.hpp>

#include <QStringList>

#include <score_plugin_sync_export.h>

#include <memory>
#include <optional>
#include <vector>

namespace Device
{
class DeviceInterface;
class ProtocolFactory;
}

namespace Sync
{
//! A setting of an endpoint, edited in the device's Sync section.
struct Option
{
  enum Type : uint8_t
  {
    Bool,
    Int,
    Double,
    Choice,
    String
  };
  QString key;
  QString label;
  Type type{Int};
  QString defaultValue;
  //! Choice: the values stored, and what is shown for them
  QStringList values;
  QStringList labels;
  double min{};
  double max{};
  QString suffix;
  //! Int: the value shown as "All"
  std::optional<int> all;
  //! Only for a device that sends: not shown on an input
  bool sendOnly{};
  //! Only for a device that receives: not shown on an output
  bool receiveOnly{};
};

/**
 * A sync protocol a device can carry: MTC, MIDI clock, LTC... Add-ons provide
 * more of them.
 */
class SCORE_PLUGIN_SYNC_EXPORT EndpointFactory : public score::InterfaceBase
{
  SCORE_INTERFACE(EndpointFactory, "c4e2b5a9-6f3d-4b1e-9a7c-2d8e5f1b3a60")
public:
  ~EndpointFactory() override;

  //! Stable name, in addresses and documents: "mtc"
  virtual QString kind() const = 0;
  virtual QString prettyName() const = 0;
  //! In menus beside a device name: "MTC"
  virtual QString shortName() const { return prettyName(); }

  //! A clock a timeline can follow or lead; otherwise commands only
  virtual bool isClock() const = 0;
  virtual ossia::sync::time_domain domain() const
  {
    return ossia::sync::time_domain::seconds;
  }
  virtual bool supports(const UuidKey<Device::ProtocolFactory>& protocol) const = 0;

  //! What a device of this protocol can do: an input only receives
  virtual bool canReceive(const UuidKey<Device::ProtocolFactory>&) const { return true; }
  virtual bool canSend(const UuidKey<Device::ProtocolFactory>&) const { return true; }
  virtual std::vector<Option> options() const { return {}; }

  //! Its node below the device's root: "mtc", "mmc"...
  virtual QString nodeName() const { return kind(); }
  //! The commands it carries, as nodes below its node
  virtual ossia::sync::command_families commands() const { return {}; }
  //! Its clock as nodes below its node; not for a device that shows it already
  virtual bool clockNodes() const { return true; }
  //! A session of peers (Link): the timeline joins it rather than leads it
  virtual bool peer() const { return false; }

  //! Null if the device is not connected, or not of the right kind.
  virtual std::shared_ptr<ossia::sync::endpoint>
  make(Device::DeviceInterface& dev, const Device::SyncEndpointSettings& s) const = 0;

  //! The value of an option, or its default.
  QString option(const Device::SyncEndpointSettings& s, const QString& key) const;
};

class SCORE_PLUGIN_SYNC_EXPORT EndpointFactoryList final
    : public score::InterfaceList<EndpointFactory>
{
public:
  ~EndpointFactoryList() override;
  const EndpointFactory* byKind(const QString& kind) const noexcept;
};
}
