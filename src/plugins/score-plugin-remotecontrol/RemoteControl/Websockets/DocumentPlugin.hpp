#pragma once
#include <State/Message.hpp>

#include <score/plugins/documentdelegate/plugin/DocumentPlugin.hpp>
#include <score/tools/std/StringHash.hpp>

#include <ossia/detail/flat_map.hpp>
#include <ossia/detail/hash_map.hpp>

#include <QtWebSockets/QWebSocket>
#include <QtWebSockets/QWebSocketServer>

#include <nano_observer.hpp>

#include <atomic>
#include <memory>

namespace ossia::net
{
class device_base;
class node_base;
}
#include <score_plugin_remotecontrol_export.h>
template <typename T>
class TreeNode;
namespace Device
{
class DeviceExplorerNode;
class DeviceInterface;
using Node = TreeNode<DeviceExplorerNode>;
}
namespace Explorer
{
class DeviceDocumentPlugin;
}
namespace Scenario
{
class IntervalModel;
class TimeSyncModel;
}
namespace RemoteControl::WS
{
class Interval;

struct WSClient
{
  QWebSocket* socket{};
  friend bool operator==(const WSClient& lhs, const WSClient& rhs) noexcept
  {
    return lhs.socket == rhs.socket;
  }
};

struct Handler
{
  ossia::flat_map<QString, std::function<void(const rapidjson::Value&, const WSClient&)>>
      answers;

  std::function<void(const std::vector<WSClient>&)> onAdded;
  std::function<void(const std::vector<WSClient>&)> onRemoved;
  std::function<void(const WSClient&)> onClientConnection;
  std::function<void(const WSClient&)> onClientDisconnection;

  /**
   * @brief Helper function to set handlers from a pair of init / deinit functions
   */
  template <typename T>
  void setupDefaultHandler(T msgs)
  {
    onAdded = [msgs](const std::vector<RemoteControl::WS::WSClient>& clts) {
      auto msg = msgs.initMessage();
      for(auto& clt : clts)
        clt.socket->sendTextMessage(msg);
    };
    onRemoved = [msgs](const std::vector<RemoteControl::WS::WSClient>& clts) {
      auto msg = msgs.deinitMessage();
      for(auto& clt : clts)
        clt.socket->sendTextMessage(msg);
    };

    onClientConnection = [msgs](const RemoteControl::WS::WSClient& clt) {
      auto msg = msgs.initMessage();
      clt.socket->sendTextMessage(msg);
    };
    onClientDisconnection = [msgs](const RemoteControl::WS::WSClient& clt) {
      auto msg = msgs.deinitMessage();
      clt.socket->sendTextMessage(msg);
    };
  }
};

struct SCORE_PLUGIN_REMOTECONTROL_EXPORT Receiver
    : public QObject
    , public Nano::Observer
{
public:
  explicit Receiver(const score::DocumentContext& doc, quint16 port);

  ~Receiver();

  void addHandler(QObject* context, Handler&& handler);
  void removeHandler(QObject* context);

  void registerSync(Path<Scenario::TimeSyncModel> tn);
  void unregisterSync(Path<Scenario::TimeSyncModel> tn);

  void onNewConnection();

  void processTextMessage(const QString& message, const WSClient& w);
  void processBinaryMessage(QByteArray message, const WSClient& w);

  void sendMessage(const QString& str);

  void socketDisconnected();

  const std::vector<WSClient>& clients() const noexcept { return m_clients; }

  //! Called when the device list sets the document's local device
  void attachLocal(Device::DeviceInterface* local);
  void detachLocal();

  //! Refuses new clients and ignores what the connected ones send; they stay
  //! connected until the receiver goes.
  void stopReceiving();
  bool receiving() const noexcept { return !m_stopped; }

private:
  void on_valueUpdated(const ::State::Address& addr, const ossia::value& v);

  //! Describes what the local device publishes under controls, triggers and conditions
  QString scriptableMessage() const;
  void scheduleScriptableMessage();

  //! Each change is its own event so that clients can update their bindings
  void onLocalRenamed(ossia::net::node_base& node, std::string old);
  void onLocalRemoving(ossia::net::node_base& node);
  void onLocalAttribute(ossia::net::node_base& node, const std::string& key);

  QWebSocketServer m_server;
  std::vector<WSClient> m_clients;
  bool m_scriptableScheduled{};
  bool m_stopped{};
  ossia::net::device_base* m_local{};
  Device::DeviceInterface* m_localInterface{};
  std::vector<QMetaObject::Connection> m_localConnections;

  Explorer::DeviceDocumentPlugin& m_dev;
  std::list<Path<Scenario::TimeSyncModel>> m_activeSyncs;

  score::hash_map<QString, std::function<void(const rapidjson::Value&, const WSClient&)>>
      m_answers;
  score::hash_map<::State::Address, WSClient> m_listenedAddresses;
  std::vector<QPointer<Device::DeviceInterface>> m_listenedDevices;
  std::vector<QPointer<Device::DeviceInterface>> m_detachedDevices;

  std::vector<std::pair<QObject*, Handler>> m_handlers;
};

class SCORE_PLUGIN_REMOTECONTROL_EXPORT DocumentPlugin : public score::DocumentPlugin
{
public:
  DocumentPlugin(const score::DocumentContext& doc, QObject* parent);
  ~DocumentPlugin();

  void timerEvent(QTimerEvent* event) override;

  void registerInterval(Scenario::IntervalModel& m);
  void unregisterInterval(Scenario::IntervalModel& m);

  void on_documentStopping() override;
  void on_documentClosing() override;

  //! Whether what the local device's /script node gets is run: no longer once
  //! the document starts closing. Read from the network threads.
  std::shared_ptr<const std::atomic_bool> runsScripts() const noexcept
  {
    return m_runsScripts;
  }

  Receiver receiver;

private:
  void create();
  void cleanup();

  struct IntervalData
  {
    Scenario::IntervalModel* model;
    const double* progress;
    Path<Scenario::IntervalModel> p;
  };

  ossia::hash_map<int64_t, IntervalData> m_intervals;

  std::shared_ptr<std::atomic_bool> m_runsScripts{std::make_shared<std::atomic_bool>(true)};
  Interval* m_root{};
};
}
