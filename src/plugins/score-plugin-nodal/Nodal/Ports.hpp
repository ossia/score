#pragma once
#include <Process/Dataflow/Port.hpp>
#include <Process/Execution/ProcessComponent.hpp>
#include <Process/GenericProcessFactory.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessMetadata.hpp>

#include <Effect/EffectFactory.hpp>
#include <Scenario/Execution/ProcessHostExecution.hpp>

#include <ossia/dataflow/node_process.hpp>

#include <score_plugin_nodal_export.h>

class QMenu;
namespace Dataflow
{
class UserPortList;
}
namespace Nodal
{
class PortsModel;
}

PROCESS_METADATA(
    , Nodal::PortsModel, "5b1b7d0c-0a51-4a3b-9c55-5d1a6f8c3e27",
    "NodalPorts",                                // Internal name
    "Ports",                                     // Pretty name
    Process::ProcessCategory::Structure,         // Category
    "Structure",                                 // Category
    "The inputs or the outputs of a Nodal process", // Description
    "ossia score",                               // Author
    (QStringList{}),                             // Tags
    {},                                          // Inputs
    {},                                          // Outputs
    QUrl(""),                                    // Documentation link (if existing)
    Process::ProcessFlags(
        Process::ProcessFlags::Deprecated | Process::ProcessFlags::TimeIndependent))
namespace ossia::nodes
{
class port_forward_node;
}

namespace Nodal
{
/**
 * @brief The inputs, or the outputs, of a Nodal process as seen from inside.
 *
 * Made and removed by the Nodal process with the ports that the user gives it.
 * What the process receives comes out of the block of the inputs; what goes in
 * the block of the outputs leaves the process. A port has the id of the one it
 * stands for.
 */
class SCORE_PLUGIN_NODAL_EXPORT PortsModel final : public Process::ProcessModel
{
  SCORE_SERIALIZE_FRIENDS
  PROCESS_METADATA_IMPL(Nodal::PortsModel)
  W_OBJECT(PortsModel)

public:
  PortsModel(
      const TimeVal& duration, const Id<Process::ProcessModel>& id,
      const score::DocumentContext& ctx, QObject* parent);
  PortsModel(
      const TimeVal& duration, const Id<Process::ProcessModel>& id, bool inputs,
      QObject* parent);

  template <typename Impl>
  PortsModel(Impl& vis, QObject* parent)
      : Process::ProcessModel{vis, parent}
  {
    vis.writeTo(*this);
    for(auto p : m_inlets)
      watch(*p);
    for(auto p : m_outlets)
      watch(*p);
  }

  ~PortsModel() override;

  //! Whether these are the inputs of the Nodal process.
  bool inputs() const noexcept { return m_isInputs; }
  bool empty() const noexcept { return m_inlets.empty() && m_outlets.empty(); }
  bool madeByParent() const noexcept override { return true; }
  Process::Port* find(const Id<Process::Port>& id) const noexcept;

  void insert(Process::Port& port, int position);
  void remove(Process::Port& port);

private:
  QString prettyName() const noexcept override;
  void watch(Process::Port& port);
  //! Tells the Nodal process.
  void cabled();
  bool m_isInputs{};
};

using PortsFactory = Process::ProcessFactory_T<Nodal::PortsModel>;

//! Those of the process that the node is for: a graph, or what has the clip it
//! is in. Null without one.
SCORE_PLUGIN_NODAL_EXPORT const Dataflow::UserPortList*
portsOf(const PortsModel& node) noexcept;

//! What the "+" of the node offers.
SCORE_PLUGIN_NODAL_EXPORT void
fillAddPortMenu(QMenu& menu, const PortsModel& node, const score::DocumentContext& ctx);

class PortsLayerFactory final : public Process::EffectLayerFactory_Base
{
  UuidKey<Process::ProcessModel> concreteKey() const noexcept override
  {
    return Metadata<ConcreteKey_k, PortsModel>::get();
  }
  bool matches(const UuidKey<Process::ProcessModel>& p) const override
  {
    return p == Metadata<ConcreteKey_k, PortsModel>::get();
  }
  bool hasFullView(const Process::ProcessModel&) const noexcept override
  {
    return false;
  }
  score::ResizeableItem* makeItem(
      const Process::ProcessModel& proc, const Process::Context& ctx,
      QGraphicsItem* parent) const override;
};

//! For a port_forward_node, which owns them
//! @{
SCORE_PLUGIN_NODAL_EXPORT ossia::inlet* makeInlet(Process::PortType t);
SCORE_PLUGIN_NODAL_EXPORT ossia::outlet* makeOutlet(Process::PortType t);
//! @}

class PortsExecutor final
    : public Execution::ProcessComponent_T<Nodal::PortsModel, ossia::ports_process>
    , public Nano::Observer
{
  COMPONENT_METADATA("a4c8f7e6-3d0c-4b70-9f3d-0f6dbb6a1d92")
public:
  PortsExecutor(PortsModel& element, const Execution::Context& ctx, QObject* parent);
  ~PortsExecutor() override;

  void lazy_init() override;
  void cleanup() override;
  void setPropagationTarget(const std::shared_ptr<ossia::graph_node>& bus) override;

  //! For the outputs: from now on, what comes out of \p inputs also comes here,
  //! where it replaces what the ports have while the Nodal process is bypassed.
  //! From the first port of each type to the first one of that type.
  void
  setThrough(const PortsModel* inputs, Execution::Transaction& commands);

  //! Of the block: what comes there comes out of \p inner. Null without it.
  ossia::inlet_ptr inputOf(const Process::Port& inner) const noexcept;

private:
  struct Pair
  {
    //! Of the Nodal process, and of the block
    Process::Port* outer{};
    Process::Port* inner{};
    ossia::inlet_ptr in{};
    ossia::outlet_ptr out{};
    bool operator==(const Pair&) const noexcept = default;
  };
  //! What brings to a clip what its track or its launcher receives, or the
  //! reverse
  struct Shared
  {
    ossia::outlet_ptr from{};
    ossia::inlet_ptr to{};
    std::shared_ptr<ossia::graph_edge> edge;
  };
  //! Those that the block has now, with the ports of \p from that stay.
  std::vector<Pair> makePairs(const std::vector<Pair>& from) const;
  void registerOuter(Pair& p, Execution::Transaction& commands);
  void unregisterOuter(const Pair& p, Execution::Transaction& commands);
  //! \p removed: the edges of the cables it replaces.
  void propagate(const Pair& p, Execution::Transaction& commands);
  void update();
  void updateShared();

  std::shared_ptr<ossia::nodes::port_forward_node> m_node;
  std::weak_ptr<ossia::graph_node> m_bus;
  std::vector<Pair> m_pairs;
  std::vector<Shared> m_shared;

  //! After those of the pairs, one per type
  std::vector<ossia::inlet_ptr> m_through;
  struct Cables;
  std::shared_ptr<Cables> m_cables;
};

using PortsExecutorFactory = Execution::ProcessComponentFactory_T<PortsExecutor>;
}
