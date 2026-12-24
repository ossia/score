#pragma once
#include <Device/Node/DeviceNode.hpp>
#include <Device/Protocol/DeviceSettings.hpp>
#include <Device/Protocol/ListenerList.hpp>

#include <score/tools/std/HashMap.hpp>

#include <ossia/detail/callback_container.hpp>
#include <ossia/network/base/value_callback.hpp>

#include <ossia-qt/device_metatype.hpp>

#include <nano_signal_slot.hpp>
#include <score_lib_device_export.h>

#include <verdigris>
class QMenu;
namespace score
{
struct DocumentContext;
}
namespace ossia
{
class value;
}

namespace ossia::net
{
class node_base;
class parameter_base;
class device_base;
struct network_context;
using network_context_ptr = std::shared_ptr<network_context>;
}
namespace State
{
struct Message;
}
namespace Device
{
struct FullAddressSettings;

/**
 * @brief The kinds of nodes a device can carry.
 *
 * "In" is what the device produces and score reads (usable by an inlet),
 * "Out" what the device consumes (usable by an outlet). A device declares
 * them in its capabilities so that the widgets listing e.g. the texture
 * addresses only walk the devices worth walking: an OSC device will never
 * hold a texture, and a libav device holds both video and audio.
 */
enum class NodeKind : uint16_t
{
  None = 0,
  Value = 1 << 0,
  AudioIn = 1 << 1,
  AudioOut = 1 << 2,
  MidiIn = 1 << 3,
  MidiOut = 1 << 4,
  TextureIn = 1 << 5,
  TextureOut = 1 << 6,
  GeometryIn = 1 << 7,
  GeometryOut = 1 << 8,
};

constexpr NodeKind operator|(NodeKind a, NodeKind b) noexcept
{
  return NodeKind(uint16_t(a) | uint16_t(b));
}
constexpr NodeKind& operator|=(NodeKind& a, NodeKind b) noexcept
{
  return a = a | b;
}
//! Whether every kind in @p wanted is in @p set.
constexpr bool carries(NodeKind set, NodeKind wanted) noexcept
{
  return (uint16_t(set) & uint16_t(wanted)) == uint16_t(wanted);
}

struct SCORE_LIB_DEVICE_EXPORT DeviceCapas
{
  bool canAddNode{true};
  bool canRemoveNode{true};
  bool canRenameNode{true};
  bool canSetProperties{true};
  bool canDisconnect{true};
  bool canRefreshValue{true};
  bool canRefreshTree{false};
  bool asyncConnect{false};
  bool canListen{true};
  bool canSerialize{true};
  //! It builds its whole tree itself, at once and without asking anything
  //! remote (a window, a camera...): a document saved before it had some of
  //! its nodes shows them too once loaded, next to the saved ones.
  bool buildsOwnTree{false};
  bool canLearn{false};
  bool hasCallbacks{true};
  //! Plain values unless the device says otherwise (see NodeKind).
  NodeKind nodeKinds{NodeKind::Value};
};

enum DeviceLogging : int8_t
{
  LogNothing,
  LogUnfolded,
  LogEverything
};

class SCORE_LIB_DEVICE_EXPORT DeviceInterface
    : public QObject
    , public Nano::Observer
{
  W_OBJECT(DeviceInterface)

public:
  explicit DeviceInterface(Device::DeviceSettings s);
  virtual ~DeviceInterface();

  const Device::DeviceSettings& settings() const noexcept;
  const QString& name() const noexcept;

  virtual void addNode(const Device::Node& n);
  //! Adds the children of a node.
  virtual void addNodes(const Device::Node& parent);

  DeviceCapas capabilities() const noexcept;
  virtual DeviceResources usedResources() const noexcept;

  virtual void disconnect();
  virtual bool reconnect() = 0;
  virtual void recreate(const Device::Node&); // Argument is the node of the
                                              // device, used for recreation
  virtual bool connected() const;
  W_INVOKABLE(connected)

  void updateSettings(const Device::DeviceSettings&);

  // Asks, and returns all the new addresses if the device can refresh itself
  // Minuit-like.
  // The addresses are not applied to the device, they have to be via a
  // command!
  virtual Device::Node refresh();
  std::optional<ossia::value> refresh(const State::Address&);
  void request(const Device::Node&);
  /**
   * @brief Starts or stops listening to the value of an address.
   *
   * The request is remembered independently of the device's connection: the
   * callbacks are re-installed by restoreListening() whenever the device is
   * rebuilt (reconnect, recreate, refresh...), so that an address the explorer
   * shows keeps being listened to across those.
   *
   * Starting to listen reports the value the address holds to the value
   * listeners, unless reportCurrentValue is false: then only the values that
   * arrive afterwards are.
   */
  void setListening(const State::Address&, bool, bool reportCurrentValue = true);
  void addToListening(const std::vector<State::Address>&);
  //! The addresses actually being listened to right now.
  virtual std::vector<State::Address> listening() const;
  //! The addresses listening was requested for, whether or not they exist yet.
  std::vector<State::Address> listeningRequests() const;
  //! Re-installs the value callbacks for every requested address that exists.
  void restoreListening();

  virtual void addAddress(const Device::FullAddressSettings&);
  virtual void updateAddress(
      const State::Address& currentAddr, const Device::FullAddressSettings& newAddr);
  virtual void removeNode(const State::Address&);
  //! Whether the user can remove that node; some may belong to the device.
  virtual bool canRemoveNode(const State::Address&) const;
  //! False for the nodes that the device needs under the name they have.
  virtual bool canRenameNode(const State::Address&) const;

  virtual void sendMessage(const State::Address& addr, const ossia::value& v);

  // Make a node from an inside path, if it has been added for instance.
  Device::Node getNode(const State::Address&) const;
  Device::Node getNodeWithoutChildren(const State::Address&) const;

  bool isLogging() const;
  void setLogging(DeviceLogging);

  virtual ossia::net::device_base* getDevice() const = 0;

  virtual bool isLearning() const;
  virtual void setLearning(bool);

  virtual QMimeData* mimeData() const;
  virtual void setupContextMenu(QMenu&) const;
  //! What the explorer calls adding a node to the device.
  virtual QString addNodeText() const;

  void nodeCreated(const ossia::net::node_base&);
  void nodeRemoving(const ossia::net::node_base&);
  void nodeRenamed(const ossia::net::node_base&, std::string);
  void addressCreated(const ossia::net::parameter_base&);
  void addressUpdated(const ossia::net::node_base&, ossia::string_view key);
  void addressRemoved(const ossia::net::parameter_base& addr);

  /**
   * @name Value listeners
   *
   * Called with the values of the addresses listened to (setListening), from
   * the thread that sets them: a device's thread, the audio thread for a value
   * the engine sends, or the GUI thread when listening starts. They must not
   * block or call back into the device. Calling them never waits for the GUI:
   * see Device::ListenerList.
   *
   * Connect and disconnect from the GUI thread. A listener is connected once,
   * however many times connectValueUpdated is called; it is not disconnected
   * when it is destroyed: disconnect it before.
   */
  ///@{
  template <auto mem_fn, typename T>
  void connectValueUpdated(T& listener)
  {
    m_valueListeners.connect(ValueListeners::make<mem_fn>(listener));
  }

  //! Returns once the listener is not running and will not be: it may be
  //! destroyed then. Waits for the calls in flight, not from a listener.
  template <auto mem_fn, typename T>
  void disconnectValueUpdated(T& listener)
  {
    m_valueListeners.disconnect(ValueListeners::make<mem_fn>(listener));
    m_valueListeners.synchronize();
  }

  //! Calls from now on do not reach the listener; those in flight may still
  //! run it until valueListenersIdle() or waitValueListenersIdle().
  template <auto mem_fn, typename T>
  void detachValueUpdated(T& listener)
  {
    m_valueListeners.disconnect(ValueListeners::make<mem_fn>(listener));
  }

  //! Whether no listener detached so far can still be running. Never blocks.
  bool valueListenersIdle() { return m_valueListeners.quiescent(); }
  //! Waits until valueListenersIdle(), as long as the calls in flight take.
  void waitValueListenersIdle() { m_valueListeners.synchronize(); }
  ///@}

public:
  // These signals are emitted if a device changes from the inside
  void pathAdded(const State::Address& arg_1)
      E_SIGNAL(SCORE_LIB_DEVICE_EXPORT, pathAdded, arg_1)
  void pathUpdated(
      const State::Address& arg_1, // current address
      const Device::AddressSettings& arg_2)
      E_SIGNAL(SCORE_LIB_DEVICE_EXPORT, pathUpdated, arg_1, arg_2) // new data
  void pathRemoved(const State::Address& arg_1)
      E_SIGNAL(SCORE_LIB_DEVICE_EXPORT, pathRemoved, arg_1)

  // In case the whole namespace changed?
  void namespaceUpdated() E_SIGNAL(SCORE_LIB_DEVICE_EXPORT, namespaceUpdated)
  //! Addresses were added, renamed or removed by the document, whose tree has
  //! them already: only for what lists the addresses of the device.
  void addressesChanged() E_SIGNAL(SCORE_LIB_DEVICE_EXPORT, addressesChanged)

  // In case the device changed
  void deviceChanged(ossia::net::device_base* old_dev, ossia::net::device_base* new_dev)
      E_SIGNAL(SCORE_LIB_DEVICE_EXPORT, deviceChanged, old_dev, new_dev)

  //! Emitted by disconnect() before it destroys the device's nodes: holders of
  //! parameter pointers into that tree must drop them here, deviceChanged
  //! comes after the nodes are gone.
  void deviceClearing(ossia::net::device_base* dev)
      E_SIGNAL(SCORE_LIB_DEVICE_EXPORT, deviceClearing, dev)

  //! `node` and everything under it are about to be removed from the device.
  //! Emitted once per removal, while the nodes and their parameters exist.
  void nodeAboutToBeRemoved(ossia::net::node_base* node)
      E_SIGNAL(SCORE_LIB_DEVICE_EXPORT, nodeAboutToBeRemoved, node)

  //! `node` is about to take another name.
  void nodeAboutToBeRenamed(ossia::net::node_base* node)
      E_SIGNAL(SCORE_LIB_DEVICE_EXPORT, nodeAboutToBeRenamed, node)

  /* If logging is enabled, these two signals may be sent
   * when something happens */
  void logInbound(const QString& arg_1) const
      E_SIGNAL(SCORE_LIB_DEVICE_EXPORT, logInbound, arg_1)
  void logOutbound(const QString& arg_1) const
      E_SIGNAL(SCORE_LIB_DEVICE_EXPORT, logOutbound, arg_1)

  void connectionChanged(bool arg_1) const
      E_SIGNAL(SCORE_LIB_DEVICE_EXPORT, connectionChanged, arg_1)

protected:
  Device::DeviceSettings m_settings;
  DeviceCapas m_capas;

  using callback_pair = std::pair<
      ossia::net::parameter_base*,
      ossia::callback_container<ossia::value_callback>::iterator>;
  score::hash_map<State::Address, callback_pair> m_callbacks;

  //! In a removal, once nothing that runs uses the parameters under `node`
  //! anymore and before they are destroyed.
  virtual void releaseNode(ossia::net::node_base& node);

  void removeListening_impl(ossia::net::node_base& node, State::Address addr);
  void removeListening_impl(
      ossia::net::node_base& node, State::Address addr, std::vector<State::Address>&);
  void renameListening_impl(const State::Address& parent, const QString& newName);
  void setLogging_impl(DeviceLogging) const;
  void enableCallbacks();
  void disableCallbacks();

  // Refresh without handling callbacks
  Device::Node simple_refresh();

  //! Starts or stops reporting the value of an address through valueUpdated.
  virtual bool listen_impl(const State::Address& addr, bool b, bool report = true);
  void valueUpdated(const State::Address& addr, const ossia::value& v)
  {
    m_valueListeners(addr, v);
  }

private:
  void renameListeningRequests(const State::Address& parent, const QString& newName);

  using ValueListeners = ListenerList<const State::Address&, const ossia::value&>;
  ValueListeners m_valueListeners;

  // What the explorer asked to listen to; outlives the callbacks, which die
  // with the ossia nodes on reconnect / refresh.
  ossia::hash_set<State::Address> m_listeningRequests;
  DeviceLogging m_logging = DeviceLogging::LogNothing;
  bool m_callbacksEnabled = false;
};

class SCORE_LIB_DEVICE_EXPORT OwningDeviceInterface : public DeviceInterface
{
public:
  ~OwningDeviceInterface() override;
  void replaceDevice(ossia::net::device_base*);
  void releaseDevice();

protected:
  void disconnect() override;

  using DeviceInterface::DeviceInterface;

  ossia::net::device_base* getDevice() const final override { return m_dev.get(); }

  std::shared_ptr<ossia::net::device_base> m_dev;
  bool m_owned{true};
};

SCORE_LIB_DEVICE_EXPORT ossia::net::node_base*
getNodeFromPath(const QStringList& path, ossia::net::device_base& dev);

SCORE_LIB_DEVICE_EXPORT ossia::net::node_base*
createNodeFromPath(const QStringList& path, ossia::net::device_base& dev);

//! Whether child is at or under parent, in the same device.
SCORE_LIB_DEVICE_EXPORT bool
is_parent(const State::Address& parent, const State::Address& child);

//! Whether a parameter of that kind carries a value the explorer can show and edit.
inline bool hasEditableValue(ossia::parameter_type t) noexcept
{
  switch(t)
  {
    case ossia::parameter_type::MESSAGE:
    case ossia::parameter_type::AUDIO:
      return true;
    case ossia::parameter_type::MIDI:
    case ossia::parameter_type::TEXTURE:
    case ossia::parameter_type::GEOMETRY:
      return false;
  }
  return false;
}

SCORE_LIB_DEVICE_EXPORT Device::Node ToDeviceExplorer(const ossia::net::node_base& node);

SCORE_LIB_DEVICE_EXPORT ossia::net::node_base*
findNodeFromPath(const Device::Node& path, ossia::net::device_base& dev);

SCORE_LIB_DEVICE_EXPORT ossia::net::node_base*
findNodeFromPath(const QStringList& path, ossia::net::device_base& dev);

SCORE_LIB_DEVICE_EXPORT
void releaseDevice(
    ossia::net::network_context& ctx, std::unique_ptr<ossia::net::device_base> dev);
SCORE_LIB_DEVICE_EXPORT
void releaseDevice(
    ossia::net::network_context& ctx, std::shared_ptr<ossia::net::device_base> dev);
}
