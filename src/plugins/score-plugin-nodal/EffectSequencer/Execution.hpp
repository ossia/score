#pragma once
#include <Process/Execution/ProcessComponent.hpp>

#include <Scenario/Execution/ProcessHostExecution.hpp>

#include <ossia/dataflow/nodes/effect_lanes.hpp>

#include <EffectSequencer/Model.hpp>
#include <Process/Execution/OutputMix.hpp>

#include <vector>

namespace EffectSequencer
{
//! Ticks the grid, the graphs of the lanes and what is around them.
class SCORE_PLUGIN_NODAL_EXPORT effects_process final : public ossia::hosting_node_process
{
public:
  effects_process(
      std::shared_ptr<ossia::effect_grid_node> grid, ossia::node_ptr output,
      std::shared_ptr<ossia::effect_routing> routing);

  [[nodiscard]] ossia::scene_clock* followed_scenes() const noexcept override
  {
    return grid->followed_by().clock.get();
  }
  void state_impl(const ossia::token_request& req) override;
  void start() override;
  void stop() override;
  void transport_impl(ossia::time_value date) override;
  void offset_impl(ossia::time_value date) override;
  void loop_impl(ossia::time_value date) override;

  //! The nodes around the graphs of the lanes, and how they are connected.
  struct content
  {
    std::vector<ossia::node_ptr> nodes;
    std::vector<ossia::edge_ptr> edges;
    //! The process of each lane, with what lets it write to addresses.
    std::vector<
        std::pair<std::shared_ptr<ossia::time_process>, std::shared_ptr<ossia::effect_lane>>>
        lanes;
  };
  //! On the execution thread. The previous content is left in @p c.
  void replace(ossia::graph_interface& g, const ossia::effect_chain& chain, content& c);

  //! On the execution thread, when the settings of the lanes changed.
  void update_gates() noexcept;

  const std::shared_ptr<ossia::effect_grid_node> grid;
  const std::shared_ptr<ossia::effect_routing> routing;

private:
  content m_content;
};

/**
 * @brief Execution of an effect sequencer.
 *
 * The nodes of a lane stay for as long as it uses their type; only the cables
 * that change are made again.
 *
 * The nodes of the ends have a port for each type at any time: first those that
 * the process shows, in its order, and those it does not after all the others.
 */
class SCORE_PLUGIN_NODAL_EXPORT Executor final
    : public Execution::ProcessComponent_T<Model, effects_process>
    , public Nano::Observer
{
  COMPONENT_METADATA("0c1b4fd0-4d0b-49a7-9cd0-6e2c1d8d5a44")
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
  struct LaneExecution
  {
    int32_t id{};
    std::shared_ptr<ossia::effect_lane> lane;
    std::array<ossia::node_ptr, signalCount> feeds;
    std::array<Execution::OutputMix, signalCount> mixes;
    ossia::node_ptr events;
    ossia::node_ptr level;
  };
  struct Ends
  {
    ossia::inlets in;
    ossia::outlets out;
  };

  void setupControls();
  Ends makeEnds() const;
  //! At once: what is propagated from an outlet is found by its place.
  void updateEnds();
  LaneExecution makeLane(const Lane& l, Execution::Transaction& commands) const;
  void updateNodes(
      LaneExecution& e, const LaneSignals& used, std::vector<ossia::node_ptr>& leaving,
      Execution::Transaction& commands) const;
  //! Whether the level of the input is, or may come to be, another than 1.
  bool fadesInput() const noexcept;
  void updateDry(Execution::Transaction& commands);
  static std::vector<ossia::node_ptr> nodesOf(const LaneExecution& e);
  //! For the nodes that are not those of the graphs.
  void reserveRestarts();
  void reserveNodes(std::size_t count);
  void childChanged(Process::ProcessModel&);
  void childRemoved(const Process::ProcessModel&);
  //! Once, when back to the event loop: several things change together.
  void rebuildLater();
  void rebuild();
  void updateSettings();
  void updatePatterns();
  void showPlaying();

  std::vector<ossia::effect_pattern> compilePatterns() const;
  ossia::effect_chain makeChain() const;
  void showOutlets() const;

  std::shared_ptr<effects_process> m_proc;
  std::unique_ptr<Execution::HostedProcesses> m_children;
  std::vector<LaneExecution> m_lanes;
  //! For what is rendered, from the first time the input has a level.
  std::array<Execution::OutputMix, signalCount> m_dry;
  ossia::effect_chain m_chain;
  //! Of the grid and of the output, in the order they were made.
  Ends m_ends;
  //! See reserveRequests. The nodes made from now on have it as well.
  std::size_t m_requestsRoom{};
  bool m_fadesInput{};
  bool m_rebuilding{};
  bool m_ready{};
  //! Once the lanes and the patterns were given to the grid
  bool m_built{};
  //! Its interval ended while the others play on: the grid keeps the last it showed
  bool m_stopped{};
};

using ExecutorFactory = Execution::ProcessComponentFactory_T<Executor>;

//! The steps of a pattern for the engine, with a lane for each of @p lanes.
SCORE_PLUGIN_NODAL_EXPORT ossia::effect_pattern
compile(const Pattern& p, const std::vector<Lane>& lanes);
}
