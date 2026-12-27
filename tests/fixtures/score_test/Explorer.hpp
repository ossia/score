#pragma once

// An OSC device in the explorer of a document, and what a drag of its
// parameters carries.

#include <Device/Address/AddressSettings.hpp>
#include <Device/Node/DeviceNode.hpp>
#include <Device/Protocol/ProtocolFactoryInterface.hpp>
#include <Device/Protocol/ProtocolList.hpp>
#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <Explorer/Explorer/DeviceExplorerModel.hpp>
#include <Protocols/OSC/OSCSpecificSettings.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>

#include <ossia/network/base/device.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/base/parameter.hpp>
#include <ossia/network/domain/domain.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <QMimeData>
#include <QtEndian>
#include <QUdpSocket>

#include <catch2/catch_test_macros.hpp>
#include <score_test/Events.hpp>
#include <score_test/Project.hpp>

#include <atomic>
#include <bit>
#include <memory>
#include <vector>

namespace score::test
{
struct Parameter
{
  QString name;
  ossia::value value;
  ossia::domain domain{};
};

//! dev:/pad (float in [0; 10]), /on (bool), /hit (impulse), /count (int),
//! /title (text) and /1/on/36 (int in [0; 127])
struct OscExplorer
{
  const score::DocumentContext& ctx;
  Explorer::DeviceDocumentPlugin& devices{ctx.plugin<Explorer::DeviceDocumentPlugin>()};
  QUdpSocket receiver;
  quint16 port{};

  explicit OscExplorer(const score::DocumentContext& c)
      : ctx{c}
  {
    REQUIRE(receiver.bind(QHostAddress::LocalHost, 0));
    load();
  }

  //! An undo step
  void load()
  {
    CommandDispatcher<>{ctx.commandStack}.submit(
        new Explorer::Command::LoadDevice{devices, device()});
    settle();
    REQUIRE(devices.list().findDevice("dev"));
  }

  const Device::Node& node(const QStringList& path) const
  {
    QStringList full{QStringLiteral("dev")};
    full += path;
    auto n = Device::try_getNodeFromString(devices.rootNode(), full);
    REQUIRE(n);
    return *n;
  }

  //! From the model of the explorer, as its view asks for it
  std::unique_ptr<QMimeData> drag(const std::vector<QStringList>& paths) const
  {
    auto& model = devices.explorer();
    QModelIndexList rows;
    for(const auto& path : paths)
      rows.push_back(model.convertPathToIndex(Device::NodePath{node(path)}));
    std::unique_ptr<QMimeData> res{model.mimeData(rows)};
    REQUIRE(res);
    return res;
  }

  ossia::net::parameter_base& parameter(const std::string& path) const
  {
    auto dev = devices.list().findDevice("dev");
    REQUIRE(dev);
    REQUIRE(dev->getDevice());
    auto n = ossia::net::find_node(dev->getDevice()->get_root_node(), path);
    REQUIRE(n);
    REQUIRE(n->get_parameter());
    return *n->get_parameter();
  }

  //! A message on the network, until all that listen to the parameter have it
  void send(const QByteArray& path, float value)
  {
    const auto padded = [](QByteArray b) {
      b.append(4 - b.size() % 4, 0);
      return b;
    };
    quint32 bits = qToBigEndian(std::bit_cast<quint32>(value));
    const QByteArray packet = padded(path) + padded(",f")
                              + QByteArray{reinterpret_cast<const char*>(&bits), 4};
    auto& p = parameter(path.toStdString());
    std::atomic_bool received{};
    const auto last = p.add_callback([&](const ossia::value& v) {
      if(ossia::convert<float>(v) == value)
        received = true;
    });
    REQUIRE(receiver.writeDatagram(packet, QHostAddress::LocalHost, port) == packet.size());
    const bool ok = wait_until([&] { return received.load(); }, 2000);
    p.remove_callback(last);
    REQUIRE(ok);
  }

private:
  Device::Node device()
  {
    Device::DeviceSettings settings;
    for(auto& f : ctx.app.interfaces<Device::ProtocolFactoryList>())
      if(f.prettyName() == "OSC")
        settings = f.defaultSettings();
    REQUIRE(settings.protocol != UuidKey<Device::ProtocolFactory>{});
    settings.name = "dev";
    QUdpSocket free;
    REQUIRE(free.bind(QHostAddress::LocalHost, 0));
    Protocols::OSCSpecificSettings osc;
    ossia::net::udp_configuration udp;
    port = free.localPort();
    udp.local = ossia::net::inbound_socket_configuration{"127.0.0.1", port};
    udp.remote
        = ossia::net::outbound_socket_configuration{"127.0.0.1", receiver.localPort()};
    osc.configuration.transport = udp;
    settings.deviceSpecificSettings = QVariant::fromValue(osc);

    Device::Node dev{settings, nullptr};
    const auto add = [](Device::Node& to, const Parameter& p) -> Device::Node& {
      Device::AddressSettings a;
      a.name = p.name;
      a.value = p.value;
      a.domain = p.domain;
      if(p.value.valid())
        a.ioType = ossia::access_mode::BI;
      return to.emplace_back(a, &to);
    };
    add(dev, {"pad", 0.f, ossia::make_domain(0.f, 10.f)});
    add(dev, {"on", false});
    add(dev, {"hit", ossia::impulse{}});
    add(dev, {"count", 0});
    add(dev, {"title", std::string{"a"}});
    auto& notes = add(add(dev, {"1", {}}), {"on", {}});
    add(notes, {"36", 0, ossia::make_domain(0, 127)});
    return dev;
  }
};
}
