#include "ProcessHostExecution.hpp"

#include <Process/Execution/LoopUpdates.hpp>
#include <Process/Execution/NodeStateUpdates.hpp>
#include <Process/ExecutionContext.hpp>
#include <Process/ExecutionSetup.hpp>
#include <Process/ExecutionTransaction.hpp>
#include <Process/ProcessHost.hpp>

#include <Scenario/Document/Interval/IntervalExecution.hpp>
#include <Scenario/Document/Interval/IntervalExecutionHelpers.hpp>

#include <score/application/ApplicationContext.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/model/ComponentUtils.hpp>
#include <score/tools/Bind.hpp>

#include <QPointer>
#include <QTimer>

#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/nodes/forward_node.hpp>
#include <ossia/dataflow/step_gate.hpp>
#include <ossia/detail/algorithms.hpp>
#include <ossia/editor/scenario/scenario.hpp>
#include <ossia/editor/scenario/scene_clock.hpp>

#include <utility>

namespace ossia
{
auto child_processes::find(const ossia::time_process& p) noexcept -> child_state*
{
  auto it = m_states.find(&p);
  return it != m_states.end() ? &it->second : nullptr;
}

auto child_processes::find(const ossia::time_process& p) const noexcept
    -> const child_state*
{
  auto it = m_states.find(&p);
  return it != m_states.end() ? &it->second : nullptr;
}

void child_processes::begin(
    ossia::time_process& p, child_state& st, ossia::time_value host_date,
    bool with_host)
{
  st.pending = false;
  st.running = true;
  st.with_host = with_host;
  st.start = with_host ? ossia::time_value{} : host_date;
  st.date = ossia::time_value{};
  st.jumped = true;
  p.start();
}

bool child_processes::follows_host(const child_state& st) const noexcept
{
  // One that does not play yet will start with a host that starts its
  // children.
  return st.running ? st.with_host : (auto_start && !m_host_running);
}

void child_processes::set_gate(
    const ossia::time_process& p, ossia::step_gate* gate) noexcept
{
  if(auto st = find(p))
    st->gate = gate;
}

void child_processes::set_starts(
    const ossia::time_process& p, const request_cuts* starts) noexcept
{
  auto st = find(p);
  if(!st)
    return;
  const bool stops = st->starts && !starts;
  st->starts = starts;
  if(stops && st->running && st->with_host)
  {
    st->start = ossia::time_value{};
    const_cast<ossia::time_process&>(p).transport(m_host_date);
    st->jumped = true;
  }
}

void child_processes::set_idle(const ossia::time_process& p, bool idle) noexcept
{
  if(auto st = find(p))
    st->idle = idle;
}

void child_processes::run(ossia::time_process& p, const ossia::token_request& req)
{
  if(auto scenes = p.followed_scenes())
    scenes->defer(p, req);
  else
    p.state(req);
}

void child_processes::flush(const ossia::time_process& p) noexcept
{
  if(auto scenes = p.followed_scenes())
    scenes->flush_deferred(p);
}

static bool makes_pictures(const ossia::time_process& p) noexcept
{
  bool res = false;
  if(p.node)
    for(const auto* o : p.node->root_outputs())
      switch(o->which())
      {
        case ossia::texture_port::which:
        case ossia::geometry_port::which:
          res = true;
          break;
        case ossia::audio_port::which:
        case ossia::midi_port::which:
          return false;
        default:
          break;
      }
  return res;
}

bool child_processes::has_own_time(const ossia::time_process& p) const noexcept
{
  return m_pictures != picture_time::host && makes_pictures(p);
}

void child_processes::set_picture_time(picture_time t, bool restart)
{
  restart = t == picture_time::own && (restart || m_pictures != picture_time::own);
  for(auto& process : processes)
    if(auto graph = dynamic_cast<node_graph_process*>(process.get()))
      graph->children.set_picture_time(t, restart);
  if(t == m_pictures && !restart)
    return;
  const bool at_start = m_pictures == picture_time::still;
  m_pictures = t;
  m_pictures_restart |= restart;
  if(at_start && t == picture_time::own)
    return;
  for(auto& process : processes)
    if(auto st = find(*process);
       st && st->running && st->with_host && makes_pictures(*process))
    {
      process->transport(t == picture_time::host ? m_host_date : ossia::time_value{});
      st->jumped = true;
    }
}

void child_processes::move_pictures(ossia::time_value date)
{
  m_pictures_start += date - m_host_date;
}

void child_processes::run_picture(
    ossia::time_process& p, child_state& st, const ossia::token_request& req)
{
  ossia::token_request tk = req;
  if(m_pictures == picture_time::still)
  {
    tk.prev_date = ossia::time_value{};
    tk.date = ossia::time_value{};
    if(tk.start_sample >= 0)
      tk.length_sample = 0;
  }
  else
  {
    tk.prev_date = req.prev_date - m_pictures_start;
    tk.date = req.date - m_pictures_start;
  }
  tk.discontinuity = std::exchange(st.jumped, false);
  st.date = tk.date;
  st.show(tk.date.impl);
  run(p, tk);
}

void child_processes::run_from_starts(
    ossia::time_process& p, child_state& st, const ossia::token_request& req)
{
  if(std::exchange(st.was_idle, false))
    st.jumped = true;
  ossia::token_request left = req;
  const auto play = [&](const ossia::token_request& part) {
    ossia::token_request tk = part;
    tk.prev_date = part.prev_date - st.start;
    tk.date = part.date - st.start;
    tk.discontinuity = std::exchange(st.jumped, false) || part.discontinuity;
    st.date = tk.date;
    st.show(tk.date.impl);
    run(p, tk);
  };
  if(!req.backward())
    for(const auto& cut : *st.starts)
    {
      const auto at = req.prev_date + cut.at;
      if(at < left.prev_date || at > req.date || (at == req.date && at != req.prev_date))
        continue;
      if(at > left.prev_date)
      {
        ossia::token_request before = left;
        before.date = at;
        before.musical_end_position = left.musical_position_at(at);
        ossia::token_request after = left;
        after.prev_date = at;
        after.musical_start_position = before.musical_end_position;
        after.offset += at - left.prev_date;
        after.discontinuity = false;
        after.start_discontinuous = false;
        if(left.start_sample >= 0 && left.length_sample >= 0)
        {
          const auto end = left.start_sample + left.length_sample;
          const auto sample
              = std::clamp(int32_t(cut.sample), left.start_sample, int32_t(end));
          before.length_sample = sample - left.start_sample;
          after.start_sample = sample;
          after.length_sample = end - sample;
        }
        play(before);
        left = after;
      }
      flush(p);
      const ossia::seek_scope scope{
          ossia::seek_scope::silent, int32_t(cut.sample), req.speed};
      p.transport(ossia::time_value{});
      if(p.node)
        p.node->request_all_notes_off();
      st.start = at;
      st.jumped = true;
    }
  play(left);
}

void child_processes::state(const ossia::token_request& req)
{
  m_host_date = req.date;
  if(std::exchange(m_pictures_restart, false))
    m_pictures_start = req.prev_date;
  for(auto& process : processes)
  {
    auto st = find(*process);
    if(!st)
      continue;
    std::optional<ossia::request_gate> gate;
    if(st->gate)
      gate.emplace(*st->gate);
    if(st->stopping)
    {
      flush(*process);
      // Started again after the stop in the same tick: a restart.
      const bool restart = st->pending;
      st->stopping = false;
      // A scenario keeps what was asked of it after its stop, as the launch
      // that comes with `clips.stop(); clips.launch("A")`.
      if(auto sc = dynamic_cast<ossia::scenario*>(process.get());
         restart && sc && st->running)
      {
        sc->loop_impl(ossia::time_value{});
        st->pending = false;
        st->with_host = false;
        st->start = req.prev_date;
        st->date = ossia::time_value{};
        st->jumped = true;
        if(on_child_running)
          on_child_running(process.get(), true);
      }
      else
      {
        if(st->running && process->node)
        {
          ossia::token_request tk = req;
          tk.prev_date = st->date;
          tk.date = st->date;
          tk.discontinuity = false;
          if(tk.start_sample >= 0)
            tk.length_sample = 0;
          process->node->request(tk);
        }
        stop_one(process, *st);
        if(!restart)
          continue;
        st->pending = true;
      }
    }
    if(st->pending)
    {
      begin(*process, *st, req.prev_date, false);
      if(on_child_running)
        on_child_running(process.get(), true);
    }
    if(!st->running)
      continue;

    if(st->with_host && st->idle)
    {
      st->was_idle = true;
      continue;
    }
    if(st->with_host && st->starts)
    {
      run_from_starts(*process, *st, req);
      continue;
    }
    if(std::exchange(st->was_idle, false))
    {
      process->transport(has_own_time(*process) ? st->date : req.prev_date);
      st->jumped = true;
    }

    if(st->with_host && has_own_time(*process))
    {
      run_picture(*process, *st, req);
      continue;
    }
    if(st->with_host)
    {
      st->date = req.date;
      st->show(req.date.impl);
      if(std::exchange(st->jumped, false) && !req.discontinuity)
      {
        ossia::token_request tk = req;
        tk.discontinuity = true;
        run(*process, tk);
        continue;
      }
      run(*process, req);
      continue;
    }
    if(req.date < st->start)
      continue;

    // The child's own time starts where it was started.
    ossia::token_request tk = req;
    tk.prev_date = req.prev_date > st->start ? req.prev_date - st->start : time_value{};
    tk.date = req.date - st->start;
    // The host's jumps do not move it.
    tk.discontinuity = std::exchange(st->jumped, false);
    st->date = tk.date;
    st->show(tk.date.impl);
    run(*process, tk);
  }
}

// What a child that stops leaves sounding is stopped by the graph, at the far
// end of its MIDI outlets: its host tells the graph, as an interval does.
static void release_notes(const ossia::time_process& p)
{
  if(p.node)
    p.node->request_note_release();
}

void child_processes::start()
{
  m_host_running = true;
  m_host_date = ossia::time_value{};
  m_pictures_start = ossia::time_value{};
  if(auto_start)
  {
    for(auto& process : processes)
      if(auto st = find(*process))
        begin(*process, *st, ossia::time_value{}, true);
  }
}

void child_processes::stop_one(
    const std::shared_ptr<ossia::time_process>& p, child_state& st)
{
  st.pending = false;
  st.stopping = false;
  if(!st.running)
    return;
  st.running = false;
  st.with_host = false;
  st.date = ossia::time_value{};
  st.show(-1);
  p->stop();
  release_notes(*p);
}

void child_processes::set_auto_start(bool b)
{
  if(b == auto_start)
    return;
  const bool was = m_host_running;
  const auto date = m_host_date;
  if(was)
    stop();
  auto_start = b;
  if(was)
  {
    // As in add_process: the children play from where the host is.
    start();
    transport(date);
  }
}

void child_processes::stop()
{
  m_host_running = false;
  // A child that never ran keeps no launch for a later play.
  for(auto& process : processes)
    forget_requests(*process);
  for(auto& process : processes)
  {
    auto st = find(*process);
    if(!st)
      continue;
    flush(*process);
    // A last empty token, for the node of a child in its own time to see
    // its stop.
    if(st->running && !st->with_host && process->node)
    {
      if(process->node->requested_tokens.empty())
      {
        ossia::token_request tk;
        tk.prev_date = st->date;
        tk.date = st->date;
        process->node->request(tk);
      }
      else
      {
        process->node->request_stop_token();
      }
    }
    stop_one(process, *st);
  }
  for(auto& node : nodes)
  {
    node->request_all_notes_off();
    node->request_note_release();
  }
}

void child_processes::pause()
{
  for(auto& process : processes)
    if(auto st = find(*process); st && st->running)
      process->pause();
}

void child_processes::resume()
{
  for(auto& process : processes)
    if(auto st = find(*process); st && st->running)
      process->resume();
}

void child_processes::offset(ossia::time_value date)
{
  move_pictures(date);
  m_host_date = date;
  for(auto& process : processes)
  {
    auto st = find(*process);
    if(!st)
      continue;
    flush(*process);
    if(follows_host(*st))
    {
      st->start = ossia::time_value{};
      if(!has_own_time(*process))
        process->offset(date);
    }
    else if(st->running && date >= st->start)
    {
      process->offset(date - st->start);
      st->jumped = true;
    }
  }
  for(auto& node : nodes)
  {
    node->request_all_notes_off();
    node->request_note_release();
  }
}

void child_processes::transport(ossia::time_value date)
{
  move_pictures(date);
  m_host_date = date;
  for(auto& process : processes)
  {
    auto st = find(*process);
    if(!st)
      continue;
    flush(*process);
    if(follows_host(*st))
    {
      st->start = ossia::time_value{};
      if(!has_own_time(*process))
        process->transport(date);
    }
    else if(st->running)
    {
      // Moving before the point where the script started the child stops it.
      if(date >= st->start)
      {
        process->transport(date - st->start);
        st->jumped = true;
      }
      else
      {
        stop_one(process, *st);
        if(on_child_running)
          on_child_running(process.get(), false);
      }
    }
  }
  for(auto& node : nodes)
  {
    node->request_all_notes_off();
    node->request_note_release();
  }
}

void child_processes::end_reached(const ossia::token_request& at, ossia::time_value end)
{
  for(auto& process : processes)
    if(auto st = find(*process);
       st && st->running && st->with_host && process->enabled()
       && !has_own_time(*process))
      process->end_reached(at, end);
}

void child_processes::held(const ossia::seek_frame& f)
{
  // The others have a time of their own, that ended with them
  for(auto& process : processes)
    if(auto st = find(*process); st && follows_host(*st) && process->enabled()
                                 && !has_own_time(*process)
                                 && process->unmuted() && !process->bypassed())
      process->held(f);
}

void child_processes::loop(ossia::time_value date)
{
  // The host goes back by this much. The children that play with it go back
  // with it; so do the dates the others started at, which keeps their own
  // time going.
  const auto back = m_host_date - date;
  move_pictures(date);
  for(auto& process : processes)
  {
    auto st = find(*process);
    if(!st || !st->running)
      continue;
    flush(*process);
    if(st->with_host && has_own_time(*process))
      continue;
    if(st->with_host)
    {
      st->start = ossia::time_value{};
      process->transport(date);
      if(process->node)
        process->node->request_all_notes_off();
    }
    else
      st->start -= back;
  }
  m_host_date = date;
}

void child_processes::mute(bool b)
{
  m_muted = b;
  for(auto& node : nodes)
    node->set_mute(b);
  // Through the processes: one that hosts others mutes them in turn. A child
  // muted on its own stays muted when its host is unmuted.
  for(auto& process : processes)
    process->mute_from_parent(b);
}

static void
bypass_child(ossia::time_process& process, bool bypassed, bool silent)
{
  if(auto ports = dynamic_cast<ports_process*>(&process))
  {
    ports->bypass_host(bypassed && !silent);
    ports->bypass_from_parent(silent);
  }
  else
  {
    process.bypass_from_parent(bypassed);
  }
}

void child_processes::bypass(bool b, bool silent)
{
  m_bypassed = b;
  m_silent = silent;
  for(auto& process : processes)
    bypass_child(*process, b, silent);
}

void child_processes::replace_node(
    const std::shared_ptr<ossia::graph_node>& old_node,
    std::shared_ptr<ossia::graph_node> new_node)
{
  if(old_node == new_node)
    return;
  nodes.erase(old_node);
  if(!new_node)
    return;
  if(m_muted)
    new_node->set_mute(true);
  nodes.insert(std::move(new_node));
}

void child_processes::storage::reserve(std::size_t n)
{
  nodes.reserve(n);
  processes.reserve(n);
  states.reserve(n);
}

void child_processes::grow(storage& room)
{
  for(const auto& n : nodes)
    room.nodes.insert(n);
  for(const auto& p : processes)
    room.processes.insert(p);
  for(const auto& [p, st] : m_states)
    room.states.emplace(p, st);
  std::swap(nodes, room.nodes);
  std::swap(processes, room.processes);
  std::swap(m_states, room.states);
}

void child_processes::add_process(
    std::shared_ptr<ossia::time_process>&& p, std::shared_ptr<ossia::graph_node>&& n,
    std::shared_ptr<progress> gui)
{
  // Joining a host that plays with its children, as a process joins a
  // playing interval: started, where the host is, muted with it.
  auto& st = m_states[p.get()] = {.gui = std::move(gui)};
  if(auto_start && m_host_running)
  {
    begin(*p, st, ossia::time_value{}, true);
    p->transport(
        !has_own_time(*p)                         ? m_host_date
        : m_pictures == picture_time::still       ? ossia::time_value{}
                                                  : m_host_date - m_pictures_start);
  }
  if(m_muted)
  {
    if(n)
      n->set_mute(true);
    p->mute_from_parent(true);
  }
  if(m_bypassed)
    bypass_child(*p, true, m_silent);
  nodes.insert(std::move(n));
  processes.insert(std::move(p));
}

std::shared_ptr<child_processes::progress> child_processes::remove_process(
    const std::shared_ptr<ossia::time_process>& p,
    const std::shared_ptr<ossia::graph_node>& n)
{
  std::shared_ptr<progress> gui;
  if(auto it = m_states.find(p.get()); it != m_states.end())
  {
    gui = std::move(it->second.gui);
    m_states.erase(it);
  }
  nodes.erase(n);
  processes.erase(p);
  return gui;
}

void child_processes::forget_requests(const ossia::time_process& p)
{
  if(auto sc = dynamic_cast<const ossia::scenario*>(&p))
    const_cast<ossia::scenario*>(sc)->cancel_requests();
}

bool child_processes::start_child(const ossia::time_process& p)
{
  auto st = find(p);
  if(!st)
    return false;
  // A child stopping in this tick starts again after its stop. One asked
  // while the host does not play starts when it does, unless it stops first:
  // it is reported running when it starts.
  if(!st->running || st->stopping)
    st->pending = true;
  // Before a host that starts its children plays, there is nothing to wait
  // for: it will start with the others.
  if(auto_start && !m_host_running)
    st->pending = false;
  return true;
}

bool child_processes::stop_child(const ossia::time_process& p)
{
  auto st = find(p);
  if(!st)
    return false;
  // What was asked of a scenario before its stop does not outlive it, even
  // when it starts again in the same tick.
  forget_requests(p);
  const bool was = st->running && !st->stopping;
  st->pending = false;
  if(st->running)
    st->stopping = true;
  if(was && on_child_running)
    on_child_running(&p, false);
  return true;
}

bool child_processes::child_running(const ossia::time_process& p) const noexcept
{
  auto st = find(p);
  // A start asked while the host plays is certain: the next tick does it.
  return st && ((st->running && !st->stopping) || (st->pending && m_host_running));
}

bool child_processes::child_start_pending(const ossia::time_process& p) const noexcept
{
  auto st = find(p);
  return st && st->pending;
}

ossia::time_value child_processes::child_date(const ossia::time_process& p) const noexcept
{
  auto st = find(p);
  return st && st->running ? st->date : ossia::time_value{};
}

hosting_node_process::hosting_node_process(ossia::node_ptr n)
{
  node = std::move(n);
}

void hosting_node_process::start()
{
  children.start();
}

void hosting_node_process::stop()
{
  if(node)
  {
    node->request_all_notes_off();
    node->request_note_release();
  }
  children.stop();
}

void hosting_node_process::pause()
{
  children.pause();
}

void hosting_node_process::resume()
{
  children.resume();
}

void hosting_node_process::offset_impl(time_value date)
{
  children.offset(date);
}

void hosting_node_process::transport_impl(ossia::time_value date)
{
  children.transport(date);
}

void hosting_node_process::end_reached(
    const ossia::token_request& at, ossia::time_value end)
{
  if(!m_loops)
    children.end_reached(at.add_offset(m_start_offset), end + m_start_offset);
}

void hosting_node_process::held(const ossia::seek_frame& f)
{
  ossia::for_each_pass(
      {this, node->graph_order}, f, m_loops, m_start_offset, m_loop_duration,
      [this](const ossia::seek_frame& pass, ossia::time_value) { children.held(pass); });
}

void hosting_node_process::mute_impl(bool b)
{
  children.mute(b);
  // What the children propagate is gathered there, on its way out.
  if(bus)
    bus->set_mute(b);
}

void hosting_node_process::bypass_impl(bool b)
{
  children.bypass(b, b);
}

node_graph_process::node_graph_process()
{
  node = std::make_shared<ossia::nodes::forward_node>();
  m_node_forwards = true;
}

void node_graph_process::state_impl(const ossia::token_request& req)
{
  children.state(req);
  node->request(req);
}

void node_graph_process::start()
{
  children.start();
}

void node_graph_process::stop()
{
  children.stop();
}

void node_graph_process::pause()
{
  children.pause();
}

void node_graph_process::resume()
{
  children.resume();
}

void node_graph_process::offset_impl(time_value date)
{
  children.offset(date);
}

void node_graph_process::transport_impl(ossia::time_value date)
{
  children.transport(date);
}

void node_graph_process::end_reached(
    const ossia::token_request& at, ossia::time_value end)
{
  if(!m_loops)
    children.end_reached(at.add_offset(m_start_offset), end + m_start_offset);
}

void node_graph_process::held(const ossia::seek_frame& f)
{
  ossia::for_each_pass(
      {this, node->graph_order}, f, m_loops, m_start_offset, m_loop_duration,
      [this](const ossia::seek_frame& pass, ossia::time_value) { children.held(pass); });
}

void node_graph_process::mute_impl(bool b)
{
  node->set_mute(b);
  children.mute(b);
}

void node_graph_process::bypass_impl(bool b)
{
  children.bypass(b, parent_bypassed());
}

void ports_process::bypass_host(bool b)
{
  if(std::exchange(m_host_bypassed, b) != b)
    apply_host();
}

void ports_process::set_through(std::optional<ossia::bypass_route> route)
{
  m_through = route;
  if(m_host_bypassed)
    apply_host();
}

void ports_process::apply_host()
{
  if(m_through && !bypassed())
    node->set_bypass(m_host_bypassed, *m_through);
}

void ports_process::bypass_impl(bool b)
{
  if(!b && m_host_bypassed)
    apply_host();
}
}

namespace Execution
{
namespace
{
struct ConnectToBus
{
  std::weak_ptr<ossia::graph_node> bus;
  std::weak_ptr<ossia::graph_node> child;
  std::weak_ptr<ossia::graph_interface> graph;
  Propagated propagated;
  std::unique_ptr<ForwardStock> stock;
  int32_t order{};

  void operator()() noexcept
  {
    auto b = bus.lock();
    auto c = child.lock();
    auto g = graph.lock();
    if(b && c && g)
      connectPropagated(c, b, *g, propagated, order, stock.get());
    ForwardStock::release(std::move(stock));
  }
};
}

static std::shared_ptr<ossia::child_processes>
childrenOf(const std::shared_ptr<ossia::time_process>& p)
{
  if(auto h = std::dynamic_pointer_cast<ossia::hosting_node_process>(p))
    return {h, &h->children};
  if(auto h = std::dynamic_pointer_cast<ossia::node_graph_process>(p))
    return {h, &h->children};
  return {};
}

bool HostChain::start() const
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
  if(!links.front().host->host_running())
    if(auto st = state.lock(); !st || st->samples_since_start > 0)
      return false;
  for(auto& l : links)
    l.host->start_child(*l.child);
  return true;
}

ossia::node_ptr propagationNode(const ossia::time_process& host) noexcept
{
  if(const auto h = dynamic_cast<const ossia::node_graph_process*>(&host))
    return h->node;
  if(const auto h = dynamic_cast<const ossia::hosting_node_process*>(&host))
    return h->bus;
  return {};
}

std::shared_ptr<const HostChain> hostChain(const Process::ProcessModel& proc)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  HostChain chain;
  auto& links = chain.links;
  const Process::ProcessModel* cur = &proc;
  while(auto host = qobject_cast<Process::ProcessModel*>(cur->parent()))
  {
    if(!host->asHost())
      break;
    auto hostComp = score::findComponent<ProcessComponent>(host->components());
    auto comp = score::findComponent<ProcessComponent>(cur->components());
    if(!hostComp || !comp || !comp->OSSIAProcessPtr())
      return {};
    auto children = childrenOf(hostComp->OSSIAProcessPtr());
    if(!children)
      return {};
    links.insert(links.begin(), {std::move(children), comp->OSSIAProcessPtr()});
    chain.state = comp->system().execState;
    cur = host;
  }
  if(links.empty())
    return {};
  return std::make_shared<const HostChain>(std::move(chain));
}

HostedProcesses::HostedProcesses(
    ProcessComponent& owner, Process::ProcessHost& host,
    std::shared_ptr<ossia::child_processes> exec, ossia::node_ptr bus)
    : m_owner{owner}
    , m_host{host}
    , m_exec{std::move(exec)}
    , m_bus{std::move(bus)}
{
}

HostedProcesses::~HostedProcesses()
{
  clear();
}

void HostedProcesses::init()
{
  if(m_initialized)
    return;
  m_initialized = true;

  auto& children = m_host.childProcesses();
  for(auto& child : children)
    add(child);
  children.mutable_added.connect<&HostedProcesses::add>(this);
  children.removing.connect<&HostedProcesses::remove>(this);
  children.orderChanged.connect<&HostedProcesses::reorder>(this);

  auto& proc = m_host.hostProcess();
  QObject::connect(&proc, &Process::ProcessModel::startExecution, &m_owner, [this] {
    if(!m_startWithHost)
      return;
    for(auto& c : m_children)
    {
      c.model->setExecuting(true);
      c.model->startExecution();
    }
  });

  // Children started and stopped one by one show it as they do. Set from
  // here, as it allocates: the owner is not part of the execution yet.
  auto& ctx = m_owner.system();
  m_exec->on_child_running
      = [owner = QPointer<ProcessComponent>{&m_owner}, self = this,
         eq = std::weak_ptr<EditionCommandQueue>{ctx.acquireEditionQueue()}](
            const ossia::time_process* p, bool running) {
    auto q = eq.lock();
    if(!q)
      return;
    q->enqueue([owner, self, p, running] {
      if(owner)
        self->childRunning(p, running);
    });
  };
  QObject::connect(&proc, &Process::ProcessModel::stopExecution, &m_owner, [this] {
    for(auto& c : m_children)
    {
      c.model->setExecuting(false);
      c.model->stopExecution();
    }
    m_host.clearChildDates();
  });
  QObject::connect(
      &ctx.doc.execTimer, &QTimer::timeout, &m_owner, [this] { showDates(); });
  QObject::connect(&proc, &Process::ProcessModel::resetExecution, &m_owner, [this] {
    for(auto& c : m_children)
      c.model->resetExecution();
  });
}

void HostedProcesses::showDates()
{
  for(auto& c : m_children)
  {
    const auto d = c.progress->date.load(std::memory_order_relaxed);
    if(d < 0)
    {
      m_host.setChildDate(*c.model, std::nullopt);
      continue;
    }
    const TimeVal date = m_owner.system().reverseTime(ossia::time_value{d});
    m_host.setChildDate(*c.model, date);
    if(const auto dur = c.model->duration(); dur > TimeVal::zero())
      c.model->executionPosition(date / dur);
  }
}

void HostedProcesses::aboutToSeek(ossia::time_value date)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  for(auto& c : m_children)
  {
    // One that was started by itself is moved as much as its host.
    const bool plays = c.progress->date.load(std::memory_order_relaxed) >= 0;
    const ossia::time_value start{
        plays ? c.progress->start.load(std::memory_order_relaxed) : 0};
    if(date >= start)
      c.component->aboutToSeek(date - start);
  }
}

void HostedProcesses::reserveRequests(std::size_t count)
{
  m_requestsRoom = std::max(m_requestsRoom, count);
  for(auto& c : m_children)
    c.component->reserveRequests(count + loopRequests(*c.model, m_owner.system()));
}

void HostedProcesses::setStartWithHost(bool b)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  if(b == m_startWithHost)
    return;
  m_startWithHost = b;
  // On a host that plays, its children start or stop at once.
  if(!m_initialized || !m_host.hostProcess().executing())
    return;
  for(auto& c : m_children)
  {
    if(c.model->executing() == b)
      continue;
    c.model->setExecuting(b);
    if(b)
      c.model->startExecution();
    else
      c.model->stopExecution();
  }
}

void HostedProcesses::stop()
{
  for(auto& c : m_children)
    c.component->stop();
}

void HostedProcesses::clear()
{
  if(!m_initialized && m_children.empty())
    return;
  auto& children = m_host.childProcesses();
  if(m_initialized)
  {
    children.mutable_added.disconnect<&HostedProcesses::add>(this);
    children.removing.disconnect<&HostedProcesses::remove>(this);
    children.orderChanged.disconnect<&HostedProcesses::reorder>(this);
  }
  while(!m_children.empty())
    remove(*m_children.back().model);
  // Once cleared, the host is not touched again: the destructor can come
  // after it is gone.
  m_initialized = false;
}

void HostedProcesses::childRunning(const ossia::time_process* p, bool running)
{
  for(auto& c : m_children)
  {
    if(c.component->OSSIAProcessPtr().get() != p)
      continue;
    if(c.model->executing() == running)
      return;
    c.model->setExecuting(running);
    if(running)
      c.model->startExecution();
    else
      c.model->stopExecution();
    return;
  }
}

ProcessComponent*
HostedProcesses::component(const Id<Process::ProcessModel>& id) const noexcept
{
  for(auto& c : m_children)
    if(c.model->id() == id)
      return c.component.get();
  return nullptr;
}

void HostedProcesses::reorder()
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  const Execution::Context& ctx = m_owner.system();
  for(const auto& c : m_children)
  {
    ctx.executionQueue.enqueue(
        [g_weak = std::weak_ptr{ctx.execGraph}, oproc = c.component->OSSIAProcessPtr(),
         bus = m_bus, order = stackingOrder(*c.model)] {
      OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Audio);
      if(auto g = g_weak.lock(); g && oproc && oproc->node)
        reorderPropagated(oproc->node, bus, *g, order);
    });
    c.component->setPropagationTarget(m_bus);
  }
  ctx.setup.stackingChanged();
}

void HostedProcesses::add(Process::ProcessModel& proc)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  auto& factories
      = score::AppComponents().interfaces<Execution::ProcessComponentFactoryList>();
  auto factory = factories.factory(proc);
  if(!factory)
    return;

  const Execution::Context& ctx = m_owner.system();
  std::shared_ptr<ProcessComponent> comp;
  try
  {
    comp = factory->make(proc, ctx, nullptr);
  }
  catch(const std::exception& e)
  {
    qDebug() << "Error while creating a hosted process: " << e.what();
  }
  if(!comp)
    return;
  auto oproc = comp->OSSIAProcessPtr();
  auto onode = comp->node;
  if(!oproc || !onode)
  {
    comp->cleanup();
    return;
  }

  proc.components().add(comp.get());
  auto progress = std::make_shared<ossia::child_processes::progress>();
  m_children.push_back({&proc, comp, progress, {}});

  Execution::Transaction commands{ctx};
  ctx.setup.register_node(proc, onode, commands);

  if(m_startWithHost && m_host.hostProcess().executing() && !proc.executing())
  {
    proc.setExecuting(true);
    proc.startExecution();
  }

  comp->setPropagationTarget(m_bus);
  auto reconnectOutlets = ReconnectOutlets<ProcessComponent>{
      m_owner, m_bus, proc, oproc, ctx.execGraph};

  // The child's component is released through the execution thread, later
  // than this object and its owner: what is connected here is undone when the
  // child leaves, and reaches the queues through weak references.
  auto& connections = m_children.back().connections;
  connections.push_back(QObject::connect(
      &proc, &Process::ProcessModel::outletsChanged, comp.get(), reconnectOutlets));
  reconnectOutlets();

  commands.push_back(
      ConnectToBus{
          m_bus, onode, ctx.execGraph, propagatedOutlets(proc),
          ForwardStock::makeFor(proc, ctx), stackingOrder(proc)});

  connections.push_back(QObject::connect(
      comp.get(), &ProcessComponent::portsReplaced, &m_owner,
      HandlePortsReplaced{m_bus, oproc, ctx.execGraph, proc, ctx}));
  connections.push_back(QObject::connect(
      comp.get(), &ProcessComponent::nodeChanged, &m_owner,
      HandleNodeChange{m_bus, oproc, {}, ctx.execGraph, proc, ctx}));
  connections.push_back(QObject::connect(
      comp.get(), &ProcessComponent::nodeChanged, &m_owner,
      [exec = m_exec](
          const ossia::node_ptr& old_node, const ossia::node_ptr& new_node,
          Execution::Transaction* commands) {
    commands->push_back([exec, old_node, new_node] {
      exec->replace_node(old_node, new_node);
    });
  }));

  const auto requests = [this, &proc] {
    return std::max(
        requestsRoom(proc), m_requestsRoom + loopRequests(proc, m_owner.system()));
  };
  connections.push_back(QObject::connect(
      comp.get(), &ProcessComponent::nodeChanged, &m_owner,
      [requests](const ossia::node_ptr&, const ossia::node_ptr& node) {
    // Nothing runs it yet
    if(node)
      node->reserve_requests(requests());
  }));

  // Selection
  connections.push_back(QObject::connect(
      &proc.selection, &Selectable::changed, comp.get(),
      [qex_ptr = ctx.weakExecutionQueue(), n = onode](bool ok) {
    if(auto qex = qex_ptr.lock())
      qex->enqueue([n, ok] { n->set_logging(ok); });
  }));
  ctx.executionQueue.enqueue(
      [n = onode, ok = proc.selection.get()] { n->set_logging(ok); });

  // Looping
  // Sound publishes its bounds together with the corresponding PCM.
  if(!(proc.flags() & Process::ProcessFlags::OwnsLoopUpdates))
  {
    oproc->set_loops(proc.loops());
    oproc->set_loop_duration(ctx.time(proc.loopDuration()));
    oproc->set_start_offset(ctx.time(proc.startOffset()));
    Execution::reserveLoopRequests(proc, *oproc, ctx);
    connections.push_back(QObject::connect(
        &proc, &Process::ProcessModel::loopsChanged, comp.get(),
        [ctx_ptr = ctx.weakSelf(), p = oproc, &proc](bool b) {
      if(auto ctx = ctx_ptr.lock())
      {
        Execution::reserveLoopRequests(proc, *p, *ctx);
        ctx->executionQueue.enqueue([p, b] { p->set_loops(b); });
      }
    }));
    connections.push_back(QObject::connect(
        &proc, &Process::ProcessModel::loopDurationChanged, comp.get(),
        [ctx_ptr = ctx.weakSelf(), p = oproc, &proc](TimeVal t) {
      if(auto ctx = ctx_ptr.lock())
      {
        Execution::reserveLoopRequests(proc, *p, *ctx);
        ctx->executionQueue.enqueue([p, t = ctx->time(t)] { p->set_loop_duration(t); });
      }
    }));
    connections.push_back(QObject::connect(
        &proc, &Process::ProcessModel::startOffsetChanged, comp.get(),
        [ctx_ptr = ctx.weakSelf(), p = oproc](TimeVal t) {
      if(auto ctx = ctx_ptr.lock())
        ctx->executionQueue.enqueue([p, t = ctx->time(t)] { p->set_start_offset(t); });
    }));
  }

  if(isRestartable(proc))
    comp->setRestartable(true);
  const auto reserve = [requests, comp = comp.get()] {
    if(const auto count = requests(); count > 0)
      comp->reserveRequests(count);
  };
  reserve();
  connections.push_back(QObject::connect(
      &proc, &Process::ProcessModel::loopsChanged, comp.get(), reserve));
  connections.push_back(QObject::connect(
      &proc, &Process::ProcessModel::loopDurationChanged, comp.get(), reserve));

  // The child's own mute; its host's is applied by the host.
  for(auto& c : setupNodeStateUpdates(proc, *comp, ctx, comp.get()))
    connections.push_back(c);

  // Room for this child is made here, before the execution thread needs it.
  std::shared_ptr<ossia::child_processes::storage> room;
  if(m_children.size() > m_capacity)
  {
    m_capacity = std::max<std::size_t>(8, 2 * m_children.size());
    room = std::make_shared<ossia::child_processes::storage>();
    room->reserve(m_capacity);
  }
  commands.push_back([exec = m_exec, oproc, onode, progress, room,
                      gcq_ptr = ctx.weakGCQueue()]() mutable {
    if(room)
    {
      exec->grow(*room);
      if(auto gcq = gcq_ptr.lock())
        gcq->enqueue(gc(std::move(room)));
    }
    exec->add_process(std::move(oproc), std::move(onode), std::move(progress));
  });
  commands.run_all();
}

void HostedProcesses::remove(const Process::ProcessModel& proc)
{
  OSSIA_ENSURE_CURRENT_THREAD_KIND(ossia::thread_type::Ui);
  auto it = ossia::find_if(m_children, [&](const Child& c) { return c.model == &proc; });
  if(it == m_children.end())
    return;

  auto comp = it->component;
  for(auto& c : it->connections)
    QObject::disconnect(c);
  for(auto* outlet : proc.outlets())
    QObject::disconnect(outlet, nullptr, &m_owner, nullptr);
  m_children.erase(it);
  m_host.setChildDate(proc, std::nullopt);
  // A child moved elsewhere outlives its component here.
  if(auto& m = const_cast<Process::ProcessModel&>(proc); m.executing())
  {
    m.setExecuting(false);
    m.stopExecution();
    m.executionPosition(0.);
  }

  // The ossia process leaves the host on the execution thread, and its last
  // references come back to the GUI thread to be released. It leaves before
  // its component is cleaned up, which takes its node away: a tick between
  // the two must not find it among the children.
  auto oproc = comp->OSSIAProcessPtr();
  auto onode = comp->node;
  m_owner.system().executionQueue.enqueue(
      [exec = m_exec, comp, oproc = std::move(oproc), onode = std::move(onode),
       gcq_ptr = m_owner.system().weakGCQueue()]() mutable {
    auto date = exec->remove_process(oproc, onode);
    if(auto gcq = gcq_ptr.lock())
      gcq->enqueue(
          gc(std::move(comp), std::move(oproc), std::move(onode), std::move(date)));
  });
  comp->cleanup();
  const_cast<Process::ProcessModel&>(proc).components().erase(*comp);
}
}
