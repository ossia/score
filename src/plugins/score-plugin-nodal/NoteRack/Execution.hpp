#pragma once
#include <Process/Execution/ProcessComponent.hpp>

#include <Scenario/Execution/ProcessHostExecution.hpp>

#include <ossia/dataflow/nodes/note_rack.hpp>

#include <Process/Execution/OutputMix.hpp>
#include <NoteRack/PadPorts.hpp>
#include <NoteRack/Process.hpp>

#include <vector>

namespace ossia::nodes
{
class port_forward_node;
}
namespace NoteRack
{
//! Ticks the rack, the graphs of the pads and their mixes.
class SCORE_PLUGIN_NODAL_EXPORT rack_process final : public ossia::hosting_node_process
{
public:
  rack_process(std::shared_ptr<ossia::note_rack_node> rack, ossia::node_ptr output);

  void state_impl(const ossia::token_request& req) override;
  void start() override;

  struct cable
  {
    ossia::node_ptr out_node;
    ossia::outlet_ptr out{};
    ossia::node_ptr in_node;
    ossia::inlet_ptr in{};
    int32_t order{};
  };

  //! What is around the graphs of the pads.
  struct content
  {
    std::vector<ossia::node_ptr> nodes;
    std::vector<ossia::edge_ptr> edges;
    //! What each pad has, with what lets it write to addresses. What no pad has
    //! writes to none.
    struct graph
    {
      std::shared_ptr<ossia::time_process> process;
      std::shared_ptr<ossia::rack_pad> pad;
      //! Those of the process, if its images start at each hit.
      ossia::child_processes* timed{};
      //! Of the pad, those that its images know of.
      uint32_t hits{};
    };
    std::vector<graph> graphs;
  };
  struct update
  {
    content next;
    //! For each edge: the one there is now that it is, or -1.
    std::vector<int> kept;
    std::vector<cable> cables;
    ossia::note_rack_node::layout layout;
    ossia::midi_merge_rooms merges;
  };
  //! On the execution thread. What was there is left in @p up. The cables that
  //! stay are not touched: what goes through them is not cut.
  void apply(ossia::graph_interface& g, update& up);

  const std::shared_ptr<ossia::note_rack_node> rack;

private:
  void follow_hits();
  content m_content;
  ossia::step_gate m_closed;
};

/**
 * @brief Execution of a note rack.
 *
 *   MIDI in -> rack -> graph of a pad -> its mixes [-> main mix] -> output, a
 *                                        pair of ports for each outlet
 *
 * A pad keeps its mixes when its graph is replaced: they fade what it had.
 */
class SCORE_PLUGIN_NODAL_EXPORT Executor final
    : public Execution::ProcessComponent_T<Model, rack_process>
    , public Nano::Observer
{
  COMPONENT_METADATA("5e0f1c5e-2a5b-4a83-8f43-9d1c1b1d7a26")
public:
  static constexpr bool is_unique = true;
  Executor(Model& element, const Execution::Context& ctx, QObject* parent);
  ~Executor() override;

  void lazy_init() override;
  void stop() override;
  void cleanup() override;
  void aboutToSeek(ossia::time_value date) override;
  void setRestartable(bool b, ossia::time_value from) override;
  void reserveRequests(std::size_t count) override;

private:
  struct PadExecution
  {
    int32_t id{};
    //! Goes up with each graph that it is given.
    uint32_t generation{};
    std::shared_ptr<ossia::rack_pad> pad;
    std::shared_ptr<ossia::time_process> graph;
    std::array<Execution::OutputMix, outputTypes.size()> mixes;
    //! Of the events that something in the graph takes.
    ossia::rack_event_outlets events;
    //! Whether something in the graph ends with the notes by itself
    bool takesNotes{};
    //! Those that were shown.
    uint32_t hits{};
    uint8_t light{};
  };
  struct Output
  {
    Process::Outlet* outlet{};
    ossia::inlet_ptr in{};
    ossia::outlet_ptr out{};
    bool operator==(const Output&) const noexcept = default;
  };

  //! For the nodes that are not those of the graphs.
  void reserveNodes(std::size_t count);
  void childChanged(Process::ProcessModel&);
  void childRemoved(const Process::ProcessModel&);
  //! At once: what is cabled to an outlet comes right after it.
  void updateOutputs();
  std::vector<Output> makeOutputs() const;
  //! Once, when back to the event loop: several things change together.
  void rebuildLater();
  void rebuild();
  void showLights();
  void updateEvents(PadExecution& p, const Pad& pad);
  //! Whether what an input of a graph gives gets to something that leaves it: what
  //! goes to a display only is looked at.
  bool isUsed(const Process::Port& port);
  //! Whether something in the graph is told when they end.
  void updateMixes(
      PadExecution& p, const Pad& pad, std::vector<ossia::node_ptr>& leaving,
      Execution::Transaction& commands);
  std::vector<rack_process::cable> makeCables() const;
  ossia::note_rack_node::layout makeLayout() const;
  //! They go on for a while: what they let through fades.
  void retire(const std::vector<ossia::node_ptr>& nodes);
  void removeRetired(const std::vector<ossia::node_ptr>& nodes);

  std::shared_ptr<rack_process> m_proc;
  std::shared_ptr<ossia::nodes::port_forward_node> m_output;
  std::unique_ptr<Execution::HostedProcesses> m_children;
  std::vector<Output> m_outputs;
  std::vector<PadExecution> m_pads;
  //! Of the types that need one, from the first time they are used.
  std::array<Execution::OutputMix, outputTypes.size()> m_mains;
  std::vector<ossia::node_ptr> m_retired;
  std::vector<rack_process::cable> m_retiredCables;
  //! In the order of the edges that the execution has.
  std::vector<rack_process::cable> m_cables;
  //! The lights of the notes that no pad plays.
  std::array<uint8_t, 128> m_missed{};
  //! See reserveRequests. The nodes made from now on have it as well.
  std::size_t m_requestsRoom{};
  bool m_rebuilding{};
  bool m_ready{};
};

using ExecutorFactory = Execution::ProcessComponentFactory_T<Executor>;
}
