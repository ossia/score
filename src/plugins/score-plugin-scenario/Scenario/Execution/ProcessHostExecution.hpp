#pragma once
#include <Process/Execution/ProcessComponent.hpp>

#include <score/model/Identifier.hpp>

#include <ossia/dataflow/graph_node.hpp>
#include <ossia/dataflow/node_process.hpp>
#include <ossia/dataflow/request_cuts.hpp>
#include <ossia/detail/flat_set.hpp>
#include <ossia/detail/hash_map.hpp>
#include <ossia/editor/scenario/time_process.hpp>

#include <nano_observer.hpp>

#include <score_plugin_scenario_export.h>

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace Process
{
class ProcessHost;
class ProcessModel;
}

namespace ossia
{
struct execution_state;
class step_gate;

/**
 * @brief The children of a process that hosts other processes.
 *
 * Lives in the host's ossia process, on the execution thread.
 *
 * With `auto_start` (Nodal, and a Javascript process unless its script says
 * otherwise), every child runs with the host: started, ticked with the same
 * request, stopped with it. Without, children start stopped. Either way
 * `stop_child` stops one, and `start_child` runs one from the next tick on,
 * with its own time counted from there, until `stop_child` or the host stops.
 * Transport, pause and mute reach the running children.
 */
struct SCORE_PLUGIN_SCENARIO_EXPORT child_processes
{
  void state(const ossia::token_request& req);
  void start();
  void stop();
  void pause();
  void resume();
  void offset(ossia::time_value date);
  void transport(ossia::time_value date);
  //! See ossia::time_process::end_reached
  void end_reached(const ossia::token_request& at, ossia::time_value end);
  //! See ossia::time_process::held
  void held(const ossia::seek_frame& f);
  //! The host's loop wraps back to `date`: children that run with the host
  //! wrap with it, those started by a script go on in their own time.
  void loop(ossia::time_value date);
  void mute(bool b);
  //! The host is bypassed: its children fade out and no longer run, but for
  //! its own inputs and outputs. With \p silent they do so too.
  void bypass(bool b, bool silent);

  //! Where a child is, for the GUI, as it plays.
  struct progress
  {
    //! In its own time, in flicks; -1 when it is stopped.
    std::atomic<int64_t> date{-1};
    //! The host's date its own time is counted from.
    std::atomic<int64_t> start{};
  };

  void add_process(
      std::shared_ptr<ossia::time_process>&& p, std::shared_ptr<ossia::graph_node>&& n,
      std::shared_ptr<progress> gui = {});
  //! The node of child @p p was replaced.
  void replace_node(
      const std::shared_ptr<ossia::graph_node>& old_node,
      std::shared_ptr<ossia::graph_node> new_node);
  //! Returns the child's @p gui, to be released on the GUI thread.
  [[nodiscard]] std::shared_ptr<progress> remove_process(
      const std::shared_ptr<ossia::time_process>& p,
      const std::shared_ptr<ossia::graph_node>& n);

  //! Runs the child from the start of the next tick, or of the host's first
  //! one if it does not play yet. True if it is a child.
  bool start_child(const ossia::time_process& p);
  //! Stops the child at the start of the next tick, where its node gets one
  //! last empty token to see the stop on. True if it is a child.
  bool stop_child(const ossia::time_process& p);
  //! Whether the child plays, or will from the next tick of a host that plays.
  [[nodiscard]] bool child_running(const ossia::time_process& p) const noexcept;
  //! Whether the child was asked to start and has not started yet: it waits
  //! for the next tick, or for its host to play.
  [[nodiscard]] bool
  child_start_pending(const ossia::time_process& p) const noexcept;
  //! Whether the host plays.
  [[nodiscard]] bool host_running() const noexcept { return m_host_running; }
  //! The date of the child in its own time; zero when stopped.
  [[nodiscard]] ossia::time_value child_date(const ossia::time_process& p) const noexcept;

  //! What the child writes to addresses goes through @p gate, which outlives
  //! it there; null for no gate.
  void set_gate(const ossia::time_process& p, ossia::step_gate* gate) noexcept;

  //! The child starts again wherever @p starts, which outlives it there, says so for the
  //! next request, and counts its time from there. Null: it plays where its host is. Of
  //! those which play with their host.
  void set_starts(const ossia::time_process& p, const request_cuts* starts) noexcept;

  //! An idle child gets no requests. It then goes on where its host is. Of those which
  //! play with their host.
  void set_idle(const ossia::time_process& p, bool idle) noexcept;

  //! What the children that make pictures follow, and those of the graphs in
  //! them: the others always follow the host.
  enum class picture_time : uint8_t
  {
    host,
    //! They wait at their start.
    still,
    //! The time since the last restart.
    own
  };
  //! Before state(). With \p restart, their own time starts at the next request.
  void set_picture_time(picture_time t, bool restart);

  //! Called on the execution thread when a child starts on its own (not with
  //! the host), and when it is asked to stop.
  std::function<void(const ossia::time_process*, bool)> on_child_running;

  bool auto_start{true};
  //! Changes auto_start while the host may play: its children stop, then
  //! those it now starts by itself start again.
  void set_auto_start(bool b);

  ossia::flat_set<std::shared_ptr<ossia::graph_node>> nodes;
  ossia::flat_set<std::shared_ptr<ossia::time_process>> processes;

private:
  struct child_state
  {
    bool running{};
    bool pending{};
    bool stopping{};
    //! Started with the host, and ticked with its requests; otherwise in its
    //! own time, counted from `start`.
    bool with_host{};
    //! Its next token does not continue the last: it started, or was moved.
    bool jumped{};
    bool idle{};
    //! It was for the last request.
    bool was_idle{};
    //! The host's date at which the child started.
    ossia::time_value start{};
    ossia::time_value date{};
    std::shared_ptr<progress> gui;
    ossia::step_gate* gate{};
    const request_cuts* starts{};

    void show(int64_t d) const noexcept
    {
      if(!gui)
        return;
      gui->start.store(start.impl, std::memory_order_relaxed);
      gui->date.store(d, std::memory_order_relaxed);
    }
  };

public:
  //! Room for children, made on the GUI thread: add_process allocates
  //! nothing while there is room left.
  struct storage
  {
    ossia::flat_set<std::shared_ptr<ossia::graph_node>> nodes;
    ossia::flat_set<std::shared_ptr<ossia::time_process>> processes;
    ossia::hash_map<const ossia::time_process*, child_state> states;
    void reserve(std::size_t n);
  };
  //! Takes @p room for its children, and leaves its previous storage in it,
  //! to be released on the GUI thread.
  void grow(storage& room);

private:
  void run_from_starts(
      ossia::time_process& p, child_state& st, const ossia::token_request& req);
  void run_picture(ossia::time_process& p, child_state& st, const ossia::token_request& req);
  //! The host moved: their own time goes on.
  void move_pictures(ossia::time_value date);
  [[nodiscard]] bool has_own_time(const ossia::time_process& p) const noexcept;
  child_state* find(const ossia::time_process& p) noexcept;
  const child_state* find(const ossia::time_process& p) const noexcept;
  void begin(
      ossia::time_process& p, child_state& st, ossia::time_value host_date,
      bool with_host);
  //! Whether the child moves with the host: it plays with it, or will.
  bool follows_host(const child_state& st) const noexcept;
  void stop_one(const std::shared_ptr<ossia::time_process>& p, child_state& st);
  static void forget_requests(const ossia::time_process& p);
  //! One that follows the scenes waits for them, as in an interval.
  static void run(ossia::time_process& p, const ossia::token_request& req);
  //! What it was asked before comes before.
  static void flush(const ossia::time_process& p) noexcept;

  ossia::hash_map<const ossia::time_process*, child_state> m_states;
  //! The date of the host's last tick.
  ossia::time_value m_host_date{};
  bool m_host_running{};
  bool m_muted{};
  bool m_bypassed{};
  bool m_silent{};
  bool m_pictures_restart{};
  picture_time m_pictures{picture_time::host};
  ossia::time_value m_pictures_start{};
};

/**
 * @brief A process with its own node (a script...) that also hosts children.
 *
 * The node is requested like ossia::node_process's, then the children are
 * ticked with the same request.
 */
class SCORE_PLUGIN_SCENARIO_EXPORT hosting_node_process
    : public looping_process<hosting_node_process>
{
public:
  explicit hosting_node_process(ossia::node_ptr n);

  virtual void state_impl(const ossia::token_request& req)
  {
    node->request(req);
    children.state(req);
    // A node only runs when requested: without this the audio the children
    // propagate stops at the bus.
    if(bus)
      bus->request(req);
  }
  void start() override;
  void stop() override;
  void pause() override;
  void resume() override;
  void offset_impl(time_value date) override;
  void transport_impl(ossia::time_value date) override;
  void end_reached(const ossia::token_request& at, ossia::time_value end) override;
  void held(const ossia::seek_frame& f) override;
  //! The loop of this process wraps back to `date`.
  virtual void loop_impl(ossia::time_value date) { children.loop(date); }
  void mute_impl(bool b) override;
  void bypass_impl(bool b) override;

  child_processes children;
  //! Where the children's propagated audio is gathered, forwarded to where
  //! the host plays.
  ossia::node_ptr bus;
};

//! A host whose own node only forwards what its children propagate (Nodal).
struct SCORE_PLUGIN_SCENARIO_EXPORT node_graph_process final
    : public looping_process<node_graph_process>
{
  node_graph_process();

  void state_impl(const ossia::token_request& req);
  void start() override;
  void stop() override;
  void pause() override;
  void resume() override;
  void offset_impl(time_value date) override;
  void transport_impl(ossia::time_value date) override;
  void end_reached(const ossia::token_request& at, ossia::time_value end) override;
  void held(const ossia::seek_frame& f) override;
  void loop_impl(ossia::time_value date) { children.loop(date); }
  void mute_impl(bool b) override;
  void bypass_impl(bool b) override;

  child_processes children;
};

/**
 * @brief The inputs or the outputs of a host, among its children.
 *
 * They are not silent when their host is bypassed. The outputs then have what
 * comes in the host instead of what its other children send them: this is the
 * route of their own node.
 */
class SCORE_PLUGIN_SCENARIO_EXPORT ports_process final : public ossia::node_process
{
public:
  using node_process::node_process;

  void bypass_host(bool b);
  //! Null for the inputs.
  void set_through(std::optional<ossia::bypass_route> route);

private:
  void bypass_impl(bool b) override;
  void apply_host();
  std::optional<ossia::bypass_route> m_through;
  bool m_host_bypassed{};
};
}

namespace Execution
{
/**
 * @brief The hosts a process plays in, outermost first, each with the child
 * that leads to the process: a Scenario in a Nodal process in a Javascript
 * process has two.
 */
struct HostChain
{
  struct Link
  {
    std::shared_ptr<ossia::child_processes> host;
    std::shared_ptr<ossia::time_process> child;
  };
  std::vector<Link> links;
  std::weak_ptr<ossia::execution_state> state;

  //! On the execution thread: starts each child that does not play, from the
  //! outermost host inwards, so that the process plays. False if the
  //! outermost host does not play, and the document already does: the start
  //! would wait there for as long as it takes to reach that host. In a
  //! document that is starting, it waits.
  bool start() const;
};

//! Where the audio that the children of a host propagate is gathered; null for
//! what is not a host, or one that gathers nothing.
SCORE_PLUGIN_SCENARIO_EXPORT ossia::node_ptr
propagationNode(const ossia::time_process& host) noexcept;

//! Null for a process that is not hosted, or not executing.
SCORE_PLUGIN_SCENARIO_EXPORT std::shared_ptr<const HostChain>
hostChain(const Process::ProcessModel& proc);

/**
 * @brief Execution of the children of a Process::ProcessHost.
 *
 * Owned by the host's ProcessComponent. Creates a component for each child,
 * live as children are added and removed, hands their ossia processes to the
 * host's `child_processes`, and connects the audio they propagate to `bus`.
 */
class SCORE_PLUGIN_SCENARIO_EXPORT HostedProcesses final : public Nano::Observer
{
public:
  HostedProcesses(
      ProcessComponent& owner, Process::ProcessHost& host,
      std::shared_ptr<ossia::child_processes> exec, ossia::node_ptr bus);
  ~HostedProcesses();

  //! Creates the components of the existing children and follows the host's
  //! child list from then on. Called once the owner is fully constructed.
  void init();

  //! Whether the children are shown playing as soon as their host plays:
  //! what the host's `child_processes::auto_start` is on the execution
  //! thread. True unless told otherwise.
  void setStartWithHost(bool b);

  //! ProcessComponent::stop() for each child.
  void stop();

  //! Removes every child component, as in ProcessComponent::cleanup().
  void clear();

  ProcessComponent* component(const Id<Process::ProcessModel>& id) const noexcept;

  //! A child started or stopped on its own, as the execution reports it.
  void childRunning(const ossia::time_process* p, bool running);

  //! The children's dates, as the execution last wrote them, to their host.
  //! On each tick of the document's execution timer.
  void showDates();

  //! As in ProcessComponent. The date is that of what the host plays.
  void aboutToSeek(ossia::time_value date);
  void reserveRequests(std::size_t count);

private:
  void add(Process::ProcessModel& model);
  void remove(const Process::ProcessModel& model);
  void reorder();

  struct Child
  {
    Process::ProcessModel* model{};
    std::shared_ptr<ProcessComponent> component;
    std::shared_ptr<ossia::child_processes::progress> progress;
    //! What follows the child's model for as long as it is hosted here.
    std::vector<QMetaObject::Connection> connections;
  };

  ProcessComponent& m_owner;
  Process::ProcessHost& m_host;
  std::shared_ptr<ossia::child_processes> m_exec;
  ossia::node_ptr m_bus;
  std::vector<Child> m_children;
  //! How many children the execution side has room for.
  std::size_t m_capacity{};
  //! See reserveRequests. The children that come later have it as well.
  std::size_t m_requestsRoom{};
  bool m_initialized{};
  bool m_startWithHost{true};
};
}
