#pragma once
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/PortForward.hpp>
#include <Process/Dataflow/PortType.hpp>
#include <Process/ExecutionContext.hpp>

#include <score/tools/std/HashMap.hpp>

#include <ossia/dataflow/inlet_target.hpp>
#include <ossia/detail/flat_map.hpp>
#include <ossia/detail/small_vector.hpp>
#include <ossia/editor/scenario/scene_clock.hpp>

#include <QMetaObject>

#include <nano_observer.hpp>
#include <nano_signal_slot.hpp>

#include <memory>
#include <vector>

namespace ossia
{
class time_process;
struct audio_outlet;
namespace nodes
{
struct graphics_forward;
}
class scene_clock;
struct scene_follower;
class value;
}

namespace Process
{
class ProcessModel;
class AudioOutlet;
class Cable;
struct SceneSettings;
}

namespace State
{
struct AddressAccessor;
}

namespace Execution
{
struct Transaction;
//! ossia::audio_port::which... for a type of port
SCORE_LIB_PROCESS_EXPORT std::size_t portKind(Process::PortType t) noexcept;
struct SetupContext;

//! What reaches inlets and scenes of the running document without going
//! through a cable or an address.
class SCORE_LIB_PROCESS_EXPORT DirectUser
{
public:
  DirectUser() = default;
  DirectUser(const DirectUser&) = delete;
  DirectUser& operator=(const DirectUser&) = delete;
  virtual ~DirectUser();

protected:
  //! Something it watches started or stopped running, or got a cable or an
  //! address. UI thread.
  virtual void targetChanged() = 0;
  //! Applies now what targetChanged() may have left for later. UI thread.
  virtual void applyChanges() = 0;

private:
  friend struct SetupContext;
  std::vector<const QObject*> m_watched;
};

//! Shows in the interface, and tells the listeners of its address, that the
//! execution wrote in a control: the last value it has, or this one. UI thread.
SCORE_LIB_PROCESS_EXPORT void showExecuted(
    const Context& ctx, Process::ControlInlet& inlet, const ossia::value& v, bool event);

//! The scenes of a running interval
struct RunningScenes
{
  std::shared_ptr<ossia::scene_clock> clock;
  const Process::SceneSettings* settings{};
  const QObject* interval{};
};

//! A running process with addresses of its own that messages reach in the
//! temporal pass.
class SCORE_LIB_PROCESS_EXPORT DirectTargets
{
public:
  virtual ~DirectTargets();
  //! For a parameter of the process or of something in it. Null if there is no
  //! such one, or not yet: SetupContext::targetChanged tells when there is. UI
  //! thread.
  virtual std::shared_ptr<ossia::direct_target>
  directTarget(const QObject& object, const QString& member) = 0;
};

//! What a running process receives for several graphs inside of it, and what it
//! gets from them.
class SCORE_LIB_PROCESS_EXPORT SharedPorts
{
public:
  virtual ~SharedPorts();
  //! The end that hands over what comes in the inlet of the process which has
  //! this id. Null until it runs. UI thread.
  virtual std::pair<ossia::node_ptr, ossia::outlet_ptr>
  source(const Id<Process::Port>& inlet) = 0;
  //! The end where to send what leaves by the outlet of the process which has
  //! this id. Null the same.
  virtual std::pair<ossia::node_ptr, ossia::inlet_ptr>
  sink(const Id<Process::Port>& outlet);
  //! The slots have to look for their sources and sinks again.
  Nano::Signal<void()> changed;
};

//! Where a message goes in the temporal pass: none of them when it is for a
//! device.
struct SCORE_LIB_PROCESS_EXPORT DirectRoute
{
  //! A control of a running process
  Process::ControlInlet* inlet{};
  ossia::inlet_target target;

  //! The scenes of a running interval
  const RunningScenes* scenes{};
  ossia::scene_request::kind_t request{};

  //! Something in a running process, which takes the values as they are
  std::shared_ptr<ossia::direct_target> other;

  explicit operator bool() const noexcept { return inlet || scenes || other; }

  //! Of the control, or the id of the scene to launch. Invalid: no such scene.
  ossia::value convert(const ossia::value& v) const;
};

struct SCORE_LIB_PROCESS_EXPORT SetupContext final
    : public QObject
    , public Nano::Observer
{
  explicit SetupContext(Context& other) noexcept;
  ~SetupContext();
  Context& context;
  void register_node(
      const Process::ProcessModel& proc, const std::shared_ptr<ossia::graph_node>& node);
  void unregister_node(
      const Process::ProcessModel& proc, const std::shared_ptr<ossia::graph_node>& node);
  void register_node(
      const Process::Inlets& inlets, const Process::Outlets& outlets,
      const std::shared_ptr<ossia::graph_node>& node);
  void unregister_node(
      const Process::Inlets& inlets, const Process::Outlets& outlets,
      const std::shared_ptr<ossia::graph_node>& node);
  void unregister_node_soft(
      const Process::Inlets& inlets, const Process::Outlets& outlets,
      const std::shared_ptr<ossia::graph_node>& node, Transaction& vec);

  void set_destination(const State::AddressAccessor& address, const ossia::inlet_ptr&);
  void set_destination(const State::AddressAccessor& address, const ossia::outlet_ptr&);

  void register_inlet(
      Process::Inlet& inlet, const ossia::inlet_ptr& exec,
      const std::shared_ptr<ossia::graph_node>& node);
  void register_outlet(
      Process::Outlet& outlet, const ossia::outlet_ptr& exec,
      const std::shared_ptr<ossia::graph_node>& node);

  void unregister_inlet(
      const Process::Inlet& inlet, const std::shared_ptr<ossia::graph_node>& node);
  void unregister_outlet(
      const Process::Outlet& outlet, const std::shared_ptr<ossia::graph_node>& node);

  // Deferred versions, stored in a vec
  void register_node(
      const Process::Inlets& inlets, const Process::Outlets& outlets,
      const std::shared_ptr<ossia::graph_node>& node, Transaction& vec);
  void unregister_node(
      const Process::Inlets& inlets, const Process::Outlets& outlets,
      const std::shared_ptr<ossia::graph_node>& node, Transaction& vec);
  void register_node(
      const Process::ProcessModel& proc, const std::shared_ptr<ossia::graph_node>& node,
      Transaction& vec);
  void unregister_node(
      const Process::ProcessModel& proc, const std::shared_ptr<ossia::graph_node>& node,
      Transaction& vec);

  void register_inlet(
      Process::Inlet& inlet, const ossia::inlet_ptr& exec,
      const std::shared_ptr<ossia::graph_node>& node, Transaction& vec);
  void register_outlet(
      Process::Outlet& outlet, const ossia::outlet_ptr& exec,
      const std::shared_ptr<ossia::graph_node>& node, Transaction& vec);

  void unregister_inlet(
      const Process::Inlet& inlet, const std::shared_ptr<ossia::graph_node>& node,
      Transaction& vec);
  void unregister_outlet(
      const Process::Outlet& outlet, const std::shared_ptr<ossia::graph_node>& node,
      Transaction& vec);

  void replace_node(
      const std::shared_ptr<ossia::time_process>& process,
      const std::shared_ptr<ossia::graph_node>& node, Transaction& commands);

  void on_cableCreated(Process::Cable& c);
  void on_cableRemoved(const Process::Cable& c);
  void connectCable(Process::Cable& cable);
  void connectCable(Process::Cable& c, Transaction& vec);
  void removeCable(const Process::Cable& c);
  void updateCableOrder(int order);
  void updateCableEnabled(bool on);

  //! What sends the textures and geometries of forwarding nodes to the windows
  //! their outlets have for address; null when nothing renders.
  ossia::nodes::graphics_forward* graphicsForward() const;

  //! Something changed place in the document: those of the outlets which have the
  //! address of a window follow, see Process::PictureStack. UI thread.
  void stackingChanged();
  void removeCable(const Process::Cable& c, Transaction& vec);

  //! Sets the address of a registered port again, on the ossia port it is
  //! registered with now; nothing for a port that is no longer registered.
  void rebind(QObject* port);

  score::hash_map<Process::Outlet*, std::pair<ossia::node_ptr, ossia::outlet_ptr>>
      outlets;
  score::hash_map<Process::Inlet*, std::pair<ossia::node_ptr, ossia::inlet_ptr>> inlets;
  score::hash_map<Id<Process::Cable>, std::shared_ptr<ossia::graph_edge>> m_cables;

  //! By interval
  score::hash_map<const QObject*, RunningScenes> scenes;
  void setScenes(const QObject& interval, RunningScenes s);
  void removeScenes(const QObject& interval);
  //! Those the object plays with: see SceneHolder::endsSceneSearch
  const RunningScenes* findScenes(const QObject& object) const noexcept;
  //! What follows scenes looks for them again, once the command is done.
  void scheduleFollowers();

  //! By process
  score::hash_map<const QObject*, DirectTargets*> directTargets;
  void setDirectTargets(const Process::ProcessModel& process, DirectTargets& t);
  void removeDirectTargets(const Process::ProcessModel& process);

  //! By process, or by what is in one
  score::hash_map<const QObject*, SharedPorts*> sharedPorts;
  //! Those that the object can reach, the closest first: up to the process it is in.
  ossia::small_vector<SharedPorts*, 2>
  findSharedPorts(const QObject& object) const noexcept;

  void watch(const QObject& target, DirectUser& user);
  void unwatch(DirectUser& user);
  void targetChanged(const QObject& target);
  //! What is sent to devices has to look for its addresses again: some came, or
  //! are about to be destroyed.
  void devicesChanged();
  //! The user is told when the answer may change.
  DirectRoute directRoute(const State::AddressAccessor& address, DirectUser& user);
  //! Once everything is created, before the first tick: the states and what
  //! follows scenes may have been created before what they reach.
  void applyChanges();

  struct RegisteredPorts
  {
    using connections = ossia::small_vector<QMetaObject::Connection, 3>;
    ossia::flat_map<const Process::Port*, connections> inlets;
    ossia::flat_map<const Process::Port*, connections> outlets;
    void clear() const noexcept
    {
      for(auto& [id, cons] : inlets)
        for(auto& con : cons)
          QObject::disconnect(con);
      for(auto& [id, cons] : outlets)
        for(auto& con : cons)
          QObject::disconnect(con);
    }
  };

  score::hash_map<std::shared_ptr<ossia::graph_node>, RegisteredPorts>
      runtime_connections;
  score::hash_map<const ossia::graph_node*, const Process::ProcessModel*> proc_map;

  //! For a process that does not take its inputs in the node that has its
  //! outputs, which is the one its component gives: where its inlets are. Set
  //! when both are made, they are then registered and unregistered together.
  score::hash_map<const ossia::graph_node*, std::shared_ptr<ossia::graph_node>>
      input_nodes;

  //! Adds, replaces or removes what gives an inlet the value of the current
  //! scene, from what the inlet says and where it is
  void updateFollower(const Process::Inlet& inlet);
  //! Whether there are scenes for the inlet to follow
  [[nodiscard]] bool followsScenes(const Process::Inlet& inlet) const noexcept;

private:
  //! Those registered for the node, whether or not its process still has them
  void forgetPorts(const std::shared_ptr<ossia::graph_node>& node);
  //! A port that is destroyed. It is not read.
  template <typename Port, typename Ports>
  void forgetPort(Ports& ports, Port* port);
  std::shared_ptr<ossia::graph_node>
  inputNode(const std::shared_ptr<ossia::graph_node>& node) const noexcept;
  //! An inlet that takes the value of the current scene
  struct Follower;
  void removeFollower(const Process::Inlet& inlet);
  //! Of the inlets that do not run anymore
  void pruneFollowers();
  void updateFollowers();
  score::hash_map<const Process::Inlet*, std::unique_ptr<Follower>> m_followers;

  //! Tells the engine how the address of the inlet goes with what else feeds it
  void updateSources(const Process::Inlet& inlet);
  void useChanged(const Process::Inlet& inlet);
  //! ossia::inlet::source_flags
  uint8_t sourceFlags(const Process::Inlet& inlet) const;
  template <typename Impl>
  void update_sources_impl(const Process::Inlet& inlet, Impl&& impl);
  //! The last ones sent, of the inlets that have any
  score::hash_map<const Process::Inlet*, uint8_t> m_sourceFlags;
  uint32_t m_cableRank{};

  void updateStacking();
  //! The outlets of textures, with the last place sent: one that has none is -1
  score::hash_map<Process::Outlet*, int32_t> m_stacking;
  bool m_stackingPending{};

  template <typename Impl>
  void register_node_impl(
      const Process::Inlets& inlets, const Process::Outlets& outlets,
      const std::shared_ptr<ossia::graph_node>& node, Impl&&);

  void follow_published();
  score::hash_map<const QObject*, ossia::small_vector<DirectUser*, 2>> m_users;
  bool m_followsPublished{};
  bool m_followersPending{};

  template <typename Port_T, typename OssiaPort_T, typename Impl>
  void bind_address(
      Port_T& proc_port, const OssiaPort_T& ossia_port,
      const std::shared_ptr<ossia::graph_node>& node, RegisteredPorts::connections& cons,
      Impl&& impl);

  template <typename Impl>
  void register_inlet_impl(
      Process::Inlet& inlet, const ossia::inlet_ptr& exec,
      const std::shared_ptr<ossia::graph_node>& node, Impl&&);

  template <typename Impl>
  void register_outlet_impl(
      Process::Outlet& outlet, const ossia::outlet_ptr& exec,
      const std::shared_ptr<ossia::graph_node>& node, Impl&&);

  template <typename Impl>
  void connect_cable_impl(Process::Cable& c, Impl&&);

  template <typename Impl>
  void disconnect_cable_impl(const Process::Cable& c, Impl&&);
};
}
