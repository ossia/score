#pragma once

// Processes of a document that plays, with something known on each of their
// inlets and what comes out of each of their outlets.

#include <Process/Commands/Properties.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/ProcessHost.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <Clips/Commands/ClipCommands.hpp>
#include <Clips/Commands/Edit.hpp>
#include <Clips/Launcher/LauncherModel.hpp>
#include <Clips/Launcher/Operations.hpp>
#include <Clips/Track/TrackModel.hpp>
#include <EffectSequencer/LaneSeam.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <ossia/detail/flat_set.hpp>
#include <ossia/network/common/complex_type.hpp>

#include <catch2/catch_test_macros.hpp>
#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/EffectSequencer.hpp>
#include <score_test/Played.hpp>
#include <score_test/PortsProcess.hpp>
#include <score_test/Process.hpp>

namespace score::test::bypass
{
using Process::PortType;
using enum Process::NodeState;

constexpr double sent_level(int inlet)
{
  return 0.5 + inlet / 32.;
}
constexpr float sent_value(int inlet)
{
  return 4.f + inlet;
}

struct Layout
{
  QString ports;
  //! The inlet that comes out of the first outlet; -1 for none
  int passes{-1};
};

//! What enters the inlets of a given place in their process
struct sender final : ossia::graph_node
{
  int inlet{};
  int channels{1};
  std::vector<libremidi::ump> notes;
  bool send_value{};

  sender()
  {
    for(auto t : {PortType::Audio, PortType::Midi, PortType::Message})
      m_outlets.push_back(make_outlet(t));
  }
  std::string label() const noexcept override { return "sender"; }
  void run(const ossia::token_request&, ossia::exec_state_facade st) noexcept override
  {
    auto& a = *m_outlets[0]->target<ossia::audio_port>();
    a.set_channels(channels);
    for(auto& c : a)
      c.assign(st.bufferSize(), sent_level(inlet));
    auto& m = *m_outlets[1]->target<ossia::midi_port>();
    for(auto& n : notes)
      m.messages.push_back(n);
    notes.clear();
    if(send_value)
      m_outlets[2]->target<ossia::value_port>()->write_value(sent_value(inlet), 0);
  }
};

//! What leaves an outlet
struct receiver final : ossia::graph_node
{
  std::size_t channels{};
  double lowest{}, highest{};
  std::vector<int> started;
  ossia::flat_set<int> sounding;
  std::vector<ossia::value> values;

  receiver()
  {
    for(auto t : {PortType::Audio, PortType::Midi, PortType::Message})
      m_inlets.push_back(make_inlet(t));
  }
  void forget()
  {
    channels = 0;
    lowest = highest = 0.;
    started.clear();
    values.clear();
  }
  std::string label() const noexcept override { return "receiver"; }
  void run(const ossia::token_request&, ossia::exec_state_facade) noexcept override
  {
    auto& a = *m_inlets[0]->target<ossia::audio_port>();
    channels = std::max(channels, a.channels());
    for(auto& c : a)
      for(double s : c)
      {
        lowest = std::min(lowest, s);
        highest = std::max(highest, s);
      }
    for(auto& m : m_inlets[1]->target<ossia::midi_port>()->messages)
    {
      const int status = (m.data[0] >> 20) & 0xF, pitch = (m.data[0] >> 8) & 0x7F;
      if(status == 9)
      {
        started.push_back(pitch);
        sounding.insert(pitch);
      }
      else if(status == 8)
      {
        sounding.erase(pitch);
      }
    }
    for(auto& v : m_inlets[2]->target<ossia::value_port>()->get_data())
      values.push_back(v.value);
  }
};

struct graphics_node final : ports_node
{
  using ports_node::ports_node;
  void run(const ossia::token_request&, ossia::exec_state_facade) noexcept override
  {
    link_graphics();
  }
};

enum class Place
{
  Interval,
  Nodal,
  EffectLane,
  TrackClip,
  LauncherClip,
  ScriptHost
};

struct Placed
{
  score::Document& doc;
  std::vector<Process::ProcessModel*> processes;
  Clips::Launcher::Model* launcher{};
  std::optional<Id<Clips::LauncherClip>> launched;

  UuidKey<Process::ProcessModel> key{
      Metadata<ConcreteKey_k, PortsProcess>::get()};

  void in_interval(const Scenario::IntervalModel& itv, const std::vector<Layout>& all)
  {
    Scenario::Command::Macro m{
        new Scenario::Command::AddProcessInNewBoxMacro, doc.context()};
    for(auto& l : all)
    {
      auto p = m.createProcess(itv, key, l.ports, {});
      REQUIRE(p);
      processes.push_back(p);
    }
    m.commit();
  }
  void in_host(Process::ProcessModel& host, const std::vector<Layout>& all)
  {
    for(auto& l : all)
    {
      auto cmd = new Scenario::Command::AddChildProcess{host, key, l.ports, QPointF{}};
      const auto id = cmd->processId();
      CommandDispatcher<>{doc.context().commandStack}.submit(cmd);
      Process::ProcessModel* added{};
      for(auto& c : host.asHost()->childProcesses())
        if(c.id() == id)
          added = &c;
      REQUIRE(added);
      processes.push_back(added);
    }
  }
  void in_lane(const std::vector<Layout>& all)
  {
    using namespace score::test::effects;
    auto& seq = make(doc);
    REQUIRE(addLane(seq, -1, laneGraphKey(), {}, doc.context()));
    setPattern(seq, doc.context(), pattern(seq, {"1222"}));
    in_host(*seq.graph(seq.lanes()[0]), all);
  }

  Placed(score::Document& d, Process::ProcessModel& p)
      : doc{d}
      , processes{&p}
  {
  }
  Placed(score::Document& d, Place place, const std::vector<Layout>& all)
      : doc{d}
  {
    fill(place, all);
    REQUIRE(processes.size() == all.size());
  }

  void fill(Place place, const std::vector<Layout>& all)
  {
    const auto process = [&](const char* uuid) -> Process::ProcessModel& {
      auto p = add_process(doc, QString::fromUtf8(uuid), {});
      REQUIRE(p);
      return *p;
    };
    const auto& ctx = doc.context();
    switch(place)
    {
      case Place::Interval:
        return in_interval(base_interval(doc), all);
      case Place::Nodal:
        return in_host(process("f5678806-c431-45c5-ae3a-fae5183380fb"), all);
      case Place::ScriptHost:
        return in_host(process("846a5de5-47f9-46c5-a898-013cb20951d0"), all);
      case Place::EffectLane:
        return in_lane(all);
      case Place::TrackClip: {
        auto& track = static_cast<Clips::Track::Model&>(
            process("2c0f8d7e-6d0b-4a3c-9a49-1b5c3e6f70d2"));
        Clips::EditBuilder edit{ctx};
        const auto id
            = edit.create(track, TimeVal::zero(), TimeVal::fromMsecs(600000));
        CommandDispatcher<>{ctx.commandStack}.submit(
            new Clips::Command::AddClips{edit.finish()});
        return in_interval(track.clips.at(id).content(), all);
      }
      case Place::LauncherClip: {
        launcher = &static_cast<Clips::Launcher::Model&>(
            process("6b1f0f3a-6a0b-4b0e-9d53-3e1b7f0a4c58"));
        Scenario::Command::Macro m{new Clips::Command::EditLauncher, ctx};
        const auto ids = Clips::Launcher::addEmptyClip(m, *launcher, {0, 0});
        m.commit();
        REQUIRE(ids.size() == 1);
        launched = ids[0];
        return in_interval(launcher->clips.at(ids[0]).content(), all);
      }
    }
  }
};

struct Rig
{
  score::Document& doc;
  std::vector<Layout> all;
  Placed placed;
  Gfx::GfxExecutionAction& gfx{doc.context().plugin<Gfx::DocumentPlugin>().exec};
  int channels{};

  std::optional<Played> play;
  std::vector<std::shared_ptr<sender>> senders;
  std::vector<std::shared_ptr<graphics_node>> drawn;
  //! For each process, for each outlet
  struct heard
  {
    std::shared_ptr<receiver> signal;
    std::shared_ptr<graphics_node> graphics;
  };
  std::vector<std::vector<heard>> receivers;
  int pitch{};

  Rig(score::Document& d, Place place, std::vector<Layout> l, int channels)
      : doc{d}
      , all{std::move(l)}
      , placed{d, place, all}
      , channels{channels}
  {
  }
  //! A process that is there already
  Rig(score::Document& d, Process::ProcessModel& p, Layout l)
      : doc{d}
      , all{std::move(l)}
      , placed{d, p}
      , channels{2}
  {
  }

  void set(Process::NodeState s)
  {
    CommandDispatcher<> disp{doc.context().commandStack};
    for(auto p : placed.processes)
      if(p->nodeState() != s)
        disp.submit(new Process::SetNodeState{*p, s});
  }

  void buffers(int n)
  {
    for(int i = 0; i < n; i++)
    {
      ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
      gfx.startTick({});
      play->one_buffer();
      gfx.endTick({});
      ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    }
    QApplication::processEvents();
  }

  template <typename Node>
  void add(const std::shared_ptr<Node>& n)
  {
    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    n->prepare(play->state());
    play->graph().add_node(n);
    play->extra.push_back(n);
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
  }

  static bool is_drawn(const Process::Port& p)
  {
    return p.type() == PortType::Texture || p.type() == PortType::Geometry;
  }

  //! False when a process has nothing to execute
  bool start()
  {
    play.emplace(doc);
    if(placed.launched)
      Clips::Launcher::launch(*placed.launcher, {.clip = *placed.launched});
    play->sync();
    buffers(2);
    const auto& ports = play->plug.context().setup;
    for(auto p : placed.processes)
      if(!ossia::all_of(p->inlets(), [&](auto i) { return ports.inlets.contains(i); })
         || !ossia::all_of(p->outlets(), [&](auto o) { return ports.outlets.contains(o); }))
        return false;
    connect();
    return true;
  }

  void remove(const ossia::node_ptr& n)
  {
    if(!n)
      return;
    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    play->graph().remove_node(n);
    std::erase(play->extra, n);
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
  }

  //! To the ports that the processes have now
  void connect()
  {
    for(auto& n : senders)
      remove(n);
    for(auto& n : drawn)
      remove(n);
    for(auto& list : receivers)
      for(auto& h : list)
      {
        remove(h.signal);
        remove(h.graphics);
      }
    receivers.clear();

    const port_types graphics{PortType::Texture, PortType::Geometry};
    // The signal may come after a whole bank of controls.
    std::size_t count{};
    for(auto p : placed.processes)
      count = std::max(count, p->inlets().size());
    senders.resize(count);
    drawn.resize(count);
    for(std::size_t i = 0; i < count; ++i)
    {
      senders[i] = std::make_shared<sender>();
      senders[i]->inlet = i;
      senders[i]->channels = channels;
      add(senders[i]);
      drawn[i] = std::make_shared<graphics_node>(gfx, port_types{}, graphics);
      add(drawn[i]);
    }

    auto& setup = play->plug.context().setup;
    for(auto p : placed.processes)
    {
      INFO(p->metadata().getName().toStdString());
      for(std::size_t i = 0; i < p->inlets().size(); i++)
      {
        auto it = setup.inlets.find(p->inlets()[i]);
        REQUIRE(it != setup.inlets.end());
        auto& [node, port] = it->second;
        ossia::node_ptr from = senders[i];
        if(is_drawn(*p->inlets()[i]))
          from = drawn[i];
        play->connect(
            from, Played::of_kind(from->root_outputs(), port->which()), node, *port);
      }
      auto& list = receivers.emplace_back();
      for(auto o : p->outlets())
      {
        auto it = setup.outlets.find(o);
        REQUIRE(it != setup.outlets.end());
        auto& [node, port] = it->second;
        ossia::node_ptr to;
        auto& h = list.emplace_back();
        if(is_drawn(*o))
        {
          h.graphics = std::make_shared<graphics_node>(gfx, graphics, port_types{});
          to = h.graphics;
        }
        else
        {
          h.signal = std::make_shared<receiver>();
          to = h.signal;
        }
        add(to);
        play->connect(
            node, *port, to, Played::of_kind(to->root_inputs(), port->which()));
      }
    }
  }

  static int sent_pitch(int inlet, int pitch) { return 1 + (inlet * 12 + pitch) % (own_pitch - 1); }
  void notes(bool on)
  {
    for(std::size_t i = 0; i < senders.size(); ++i)
    {
      const auto p = uint8_t(sent_pitch(i, pitch));
      auto m = on ? libremidi::from_midi1::note_on(0, p, 100)
                  : libremidi::from_midi1::note_off(0, p, 0);
      m.timestamp = 10;
      senders[i]->notes.push_back(m);
    }
  }

  //! The nodes linked to the graphics inlet of a receiver
  std::vector<int32_t> linked(const graphics_node& to) const
  {
    std::vector<int32_t> from;
    for(auto& e : gfx.prev_edges)
      if(e.second.node == to.id && e.second.port >= 0)
        from.push_back(e.first.node);
    return from;
  }

  //! After a switch, while the notes from before it are still held
  void check_released(Process::NodeState s)
  {
    for(std::size_t p = 0; p < all.size(); p++)
    {
      // It can have started others by now
      if(s == On && !qobject_cast<const PortsProcess*>(placed.processes[p]))
        continue;
      for(auto& h : receivers[p])
        if(h.signal)
        {
          INFO(all[p].ports.toStdString());
          if(s == On)
            h.signal->sounding.erase(own_pitch);
          CHECK(h.signal->sounding.empty());
        }
    }
  }

  void check(Process::NodeState s)
  {
    pitch = (pitch + 1) % 10;
    for(auto& list : receivers)
      for(auto& h : list)
        if(h.signal)
          h.signal->forget();
    notes(true);
    for(auto& n : senders)
      n->send_value = true;
    buffers(3);

    for(std::size_t p = 0; p < all.size(); p++)
    {
      const auto& proc = *placed.processes[p];
      if(s == On && !qobject_cast<const PortsProcess*>(&proc))
        continue;
      for(std::size_t o = 0; o < proc.outlets().size(); o++)
      {
        CAPTURE(all[p].ports.toStdString(), o, int(s));
        const int from = s == Bypassed && o == 0 ? all[p].passes : -1;
        const bool silent = s != On && from < 0;
        const auto& h = receivers[p][o];
        switch(proc.outlets()[o]->type())
        {
          case PortType::Audio:
            CHECK(h.signal->lowest == 0.);
            CHECK(h.signal->highest == (silent ? 0. : s == On ? own_level : sent_level(from)));
            if(!silent)
              CHECK(int(h.signal->channels) == (s == On ? own_channels : channels));
            break;
          case PortType::Midi:
            if(silent)
              CHECK(h.signal->started.empty());
            else if(s == On)
              CHECK(ossia::all_of(h.signal->started, [](int n) { return n == own_pitch; }));
            else
              CHECK(h.signal->started == std::vector{sent_pitch(from, pitch)});
            if(!silent)
              CHECK(!h.signal->started.empty());
            break;
          case PortType::Message: {
            CHECK(h.signal->values.empty() == silent);
            ossia::value expected{own_value};
            if(from >= 0)
            {
              expected = sent_value(from);
              // A typed route converts between the two declared signal types.
              const auto& setup = play->plug.context().setup;
              const auto& in = *setup.inlets.at(proc.inlets()[from]).second
                                    ->target<ossia::value_port>();
              const auto& out = *setup.outlets.at(proc.outlets()[o]).second
                                     ->target<ossia::value_port>();
              if(in.has_effective_type() && out.has_effective_type()
                 && in.effective_type() != out.effective_type())
                expected = ossia::convert(expected, in.effective_type(), out.effective_type());
            }
            for(const auto& v : h.signal->values)
            {
              CHECK(v.get_type() == expected.get_type());
              CHECK(v == expected);
            }
            break;
          }
          case PortType::Texture:
          case PortType::Geometry: {
            std::vector<int32_t> expected;
            if(s == On)
            {
              auto& node = *play->plug.context().setup.outlets.at(proc.outlets()[o]).first;
              expected.push_back(dynamic_cast<ports_node&>(node).id);
            }
            else if(from >= 0)
              expected.push_back(drawn[from]->id);
            CHECK(linked(*h.graphics) == expected);
            break;
          }
        }
      }
    }
  }

  void switch_to(Process::NodeState s)
  {
    const auto held = ossia::all_of(
        placed.processes, [=](auto* p) { return p->nodeState() == s; });
    set(s);
    play->sync();
    // Past the fade of the sound
    buffers(8);
    if(!held)
      check_released(s);
    notes(false);
    buffers(1);
    check(s);
  }
};
}
