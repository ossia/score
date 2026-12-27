#pragma once
#include <Process/Dataflow/Port.hpp>
#include <Process/ExecutionContext.hpp>
#include <Process/ExecutionSetup.hpp>

#include <QObject>

#include <memory>
#include <vector>

namespace Dataflow
{
class UserPortList;
}
namespace ossia::nodes
{
class port_forward_node;
}
namespace Clips
{
//! What comes in the inlets that the user gave to a track or to a launcher, for
//! all their clips, and the values which leave them by its outlets. There is no
//! node until there is a port.
class SharedPortsComponent final
    : public QObject
    , public Execution::SharedPorts
{
public:
  //! Where the ossia process keeps a node that it runs
  using Requested = std::shared_ptr<ossia::node_ptr>;
  SharedPortsComponent(
      const Process::ProcessModel& process, const Dataflow::UserPortList& ports,
      Requested inputs, Requested outputs, const Execution::Context& ctx);
  ~SharedPortsComponent() override;

  std::pair<ossia::node_ptr, ossia::outlet_ptr>
  source(const Id<Process::Port>& inlet) override;
  std::pair<ossia::node_ptr, ossia::inlet_ptr>
  sink(const Id<Process::Port>& outlet) override;

  //! Once the clips are gone
  void cleanup();

private:
  struct Pair
  {
    Process::Port* port{};
    ossia::inlet_ptr in{};
    ossia::outlet_ptr out{};
    bool operator==(const Pair&) const noexcept = default;
  };
  struct Side
  {
    Requested requested;
    std::shared_ptr<ossia::nodes::port_forward_node> node;
    std::vector<Pair> pairs;
    bool input{};
  };
  void update(Side& side);
  void setRequested(const Side& side, ossia::node_ptr node);
  void cleanup(Side& side);

  const Process::ProcessModel& m_process;
  const Dataflow::UserPortList& m_ports;
  const Execution::Context& m_ctx;
  Side m_in, m_out;
};
}
