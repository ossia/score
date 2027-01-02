#pragma once
#include <Process/Dataflow/Port.hpp>
#include <Process/ExecutionContext.hpp>

#include <QObject>

#include <score_plugin_scenario_export.h>

#include <functional>
#include <memory>
#include <vector>

namespace Dataflow
{
class UserPortList;
}
namespace Process
{
class ProcessModel;
}
namespace Scenario
{
class IntervalModel;
}
namespace ossia
{
class graph_node;
struct outlet;
}
namespace ossia::nodes
{
struct forward_ports;
}

namespace Execution
{
//! The ports added to a process whose node is a forward_node, for what is
//! forwarded through it to leave there instead: as they are, and as they
//! change.
class SCORE_PLUGIN_SCENARIO_EXPORT ForwardedPorts final : public QObject
{
public:
  ForwardedPorts(
      const Process::ProcessModel& process, const Dataflow::UserPortList& ports,
      const std::shared_ptr<ossia::graph_node>& node, const Context& ctx,
      QObject* parent);
  //! Only some of the outlets of the process, which leave from \p node: at
  //! most one of each type. That node has another one for parent.
  ForwardedPorts(
      const Process::ProcessModel& process, std::function<Process::Outlets()> outlets,
      const std::shared_ptr<ossia::graph_node>& node, const Context& ctx,
      QObject* parent);
  //! Those of an interval besides its audio ones, once they are used. It also takes what
  //! comes to its inlets.
  ForwardedPorts(
      const Scenario::IntervalModel& interval,
      const std::shared_ptr<ossia::graph_node>& node, const Context& ctx,
      QObject* parent);
  ~ForwardedPorts() override;

private:
  void update();
  void connectCables(const Process::Port& port);
  void setForwards(Process::PortType type, bool forwards, bool alone = false);
  //! Those of the node for MIDI, textures and geometries, which it gets here
  ossia::nodes::forward_ports* execPorts();
  [[nodiscard]] ossia::outlet* outletOf(Process::PortType type);

  const Context& m_ctx;
  const QObject& m_owner;
  std::function<Process::Outlets()> m_outlets;
  std::function<Process::Inlets()> m_inlets;
  std::shared_ptr<ossia::graph_node> m_node;
  std::vector<Process::Outlet*> m_forwarded;
  std::vector<Process::Inlet*> m_received;
  ossia::nodes::forward_ports* m_execPorts{};
};
}
