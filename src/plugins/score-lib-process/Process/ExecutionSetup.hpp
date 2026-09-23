#pragma once
#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/PortForward.hpp>
#include <Process/ExecutionContext.hpp>

#include <score/tools/std/HashMap.hpp>

#include <ossia/detail/flat_map.hpp>
#include <ossia/detail/small_vector.hpp>

#include <QMetaObject>

#include <nano_observer.hpp>

namespace ossia
{
class time_process;
struct audio_outlet;
}

namespace Process
{
class ProcessModel;
class AudioOutlet;
class Cable;
}

namespace State
{
struct AddressAccessor;
}

namespace Execution
{
struct Transaction;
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
  void removeCable(const Process::Cable& c, Transaction& vec);

  //! Sets the address of a registered port again, on the ossia port it is
  //! registered with now; nothing for a port that is no longer registered.
  void rebind(QObject* port);

  score::hash_map<Process::Outlet*, std::pair<ossia::node_ptr, ossia::outlet_ptr>>
      outlets;
  score::hash_map<Process::Inlet*, std::pair<ossia::node_ptr, ossia::inlet_ptr>> inlets;
  score::hash_map<Id<Process::Cable>, std::shared_ptr<ossia::graph_edge>> m_cables;

  struct RegisteredPorts
  {
    using connections = ossia::small_vector<QMetaObject::Connection, 3>;
    ossia::flat_map<Id<Process::Port>, connections> inlets;
    ossia::flat_map<Id<Process::Port>, connections> outlets;
    //! Pan and upmix of the audio outlets.
    ossia::flat_map<Id<Process::Port>, std::array<QMetaObject::Connection, 2>> mixing;
    void clear() const noexcept
    {
      for(auto& [id, cons] : inlets)
        for(auto& con : cons)
          QObject::disconnect(con);
      for(auto& [id, cons] : outlets)
        for(auto& con : cons)
          QObject::disconnect(con);
      for(auto& [id, cons] : mixing)
        for(auto& con : cons)
          QObject::disconnect(con);
    }
    void disconnectMixing(Id<Process::Port> id)
    {
      if(auto it = mixing.find(id); it != mixing.end())
      {
        for(auto& con : it->second)
          QObject::disconnect(con);
        mixing.erase(it);
      }
    }
  };

  score::hash_map<std::shared_ptr<ossia::graph_node>, RegisteredPorts>
      runtime_connections;
  score::hash_map<const ossia::graph_node*, const Process::ProcessModel*> proc_map;

private:
  template <typename Impl>
  void register_node_impl(
      const Process::Inlets& inlets, const Process::Outlets& outlets,
      const std::shared_ptr<ossia::graph_node>& node, Impl&&);

  void follow_published();
  bool m_followsPublished{};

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
  void register_mixing_impl(
      Process::AudioOutlet& proc_port, ossia::audio_outlet& ossia_port,
      const std::shared_ptr<ossia::graph_node>& node, Impl&& impl);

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
