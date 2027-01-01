#pragma once
// A note rack in a document that plays: notes at given samples, and what comes
// out of each of its outlets.

#include <Process/ExecutionSetup.hpp>

#include <ossia/detail/flat_map.hpp>

#include <NoteRack/Commands/NoteRackCommands.hpp>
#include <NoteRack/Process.hpp>
#include <libremidi/detail/conversion.hpp>
#include <libremidi/message.hpp>
#include <libremidi/ump.hpp>
#include <score_test/EffectSequencer.hpp>

namespace score::test::rack
{
using Process::PortType;
using score::test::effects::lambda_node;
using Key = UuidKey<Process::ProcessModel>;
inline const Key js_key
    = Key::fromString(QString{"846a5de5-47f9-46c5-a898-013cb20951d0"});

inline NoteRack::Model& make_rack(score::Document& doc)
{
  auto p = score::test::add_process(
      doc,
      QString::fromUtf8(
          score::uuids::toByteArray(
              Metadata<ConcreteKey_k, NoteRack::Model>::get().impl())),
      {});
  auto t = qobject_cast<NoteRack::Model*>(p);
  REQUIRE(t);
  return *t;
}

//! Rings at this level from a note on until it is told to stop all sounds, and
//! gives the velocity of each note.
inline QString bell(double level)
{
  return QStringLiteral(R"_(import Score
Script {
  MidiInlet { id: notes; objectName: "notes" }
  AudioOutlet { id: out; objectName: "out" }
  ValueOutlet { id: velocity; objectName: "velocity" }
  property bool on: false
  tick: function(token, state) {
    for(var m of notes.messages()) {
      if((m[0] & 0xF0) == 0x90 && m[2] > 0) { on = true; velocity.value = m[2]; }
      if((m[0] & 0xF0) == 0xB0 && m[1] == 120) on = false;
    }
    var n = state.timings(token).length;
    var b = new Array(n);
    for(var i = 0; i < n; i++) b[i] = on ? %1 : 0.;
    out.setChannel(0, b);
    out.setChannel(1, b);
  }
})_")
      .arg(level);
}

//! What it gets, as it is.
inline const QString echo = QStringLiteral(R"_(import Score
Script {
  MidiInlet { id: notes; objectName: "notes" }
  MidiOutlet { id: out; objectName: "out" }
  tick: function(token, state) {
    for(var m of notes.messages()) out.add(m);
  }
})_");

inline libremidi::ump midi(int a, int b, int c, int64_t at)
{
  libremidi::message bytes;
  bytes.bytes = {uint8_t(a), uint8_t(b), uint8_t(c)};
  auto m = libremidi::ump_from_midi1(std::move(bytes));
  m.timestamp = at;
  return m;
}

struct player
{
  using source_t = lambda_node<ossia::midi_inlet, ossia::midi_outlet>;
  struct output
  {
    ossia::node_ptr node;
    //! Of the first channel, from the first sample played.
    std::vector<double> audio;
    std::vector<std::pair<int64_t, ossia::value>> values;
    std::vector<libremidi::ump> midi;

    int count(int status, int data) const
    {
      int n = 0;
      for(auto& m : midi)
        n += int((m.data[0] >> 16) & 0xF0) == status
             && int((m.data[0] >> 8) & 0x7F) == data;
      return n;
    }
  };

  NoteRack::Model& rack;
  Execution::DocumentPlugin& plug;
  ossia::execution_state& st;
  std::shared_ptr<ossia::graph_interface> g;
  std::shared_ptr<source_t> source = std::make_shared<source_t>();
  //! Each stays where it is when others are added
  ossia::flat_map<int32_t, std::unique_ptr<output>> outputs;
  std::unique_ptr<ossia::buffer_tick> tick;
  std::vector<libremidi::ump> pending;
  int64_t frames{};
  int buffer{};
  std::function<void()> before, after;

  player(score::Document& doc, NoteRack::Model& m)
      : rack{m}
      , plug{score::test::effects::player_base::load(doc)}
      , st{*plug.context().execState}
      , g{plug.context().execGraph}
  {
    auto& setup = plug.context().setup;
    const auto in = setup.inlets.find(m.inlet.get());
    REQUIRE(in != setup.inlets.end());
    source->f = [this](auto&, ossia::midi_outlet& out, const auto&) {
      std::erase_if(pending, [&](libremidi::ump m) {
        if(m.timestamp >= frames + buffer)
          return false;
        m.timestamp -= frames;
        out->messages.push_back(m);
        return true;
      });
    };
    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    source->prepare(st);
    g->add_node(source);
    g->connect(g->allocate_edge(
        ossia::immediate_glutton_connection{}, source->root_outputs()[0],
        in->second.second, source, in->second.first));

    auto& itv = *plug.baseScenario()->baseInterval().OSSIAInterval();
    const ossia::time_value end{int64_t(1e5 * ossia::flicks_per_second<double>)};
    itv.set_min_duration(end);
    itv.set_nominal_duration(end);
    itv.set_max_duration(end);
    itv.start_and_tick();
    tick = std::make_unique<ossia::buffer_tick>(
        st, *g, plug.baseScenario()->baseScenario(), ossia::transport_info_fun{});
    buffer = std::min(st.bufferSize, 256);
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
    for(auto o : m.outlets())
      listen(*o);
  }
  ~player()
  {
    plug.clear();
    QApplication::processEvents();
  }

  template <typename In, typename F>
  void connect(const Process::Outlet& o, F f)
  {
    auto n = std::make_shared<lambda_node<In, ossia::value_outlet>>();
    n->f = [f](In& in, auto&, const auto&) { f(in); };
    connect(o, n, n->root_inputs()[0]);
    output_of(o.id().val()).node = n;
  }
  void connect(const Process::Outlet& o, ossia::node_ptr n, ossia::inlet* in)
  {
    auto& setup = plug.context().setup;
    const auto out = setup.outlets.find(const_cast<Process::Outlet*>(&o));
    REQUIRE(out != setup.outlets.end());
    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    n->prepare(st);
    g->add_node(n);
    g->connect(g->allocate_edge(
        ossia::immediate_glutton_connection{}, out->second.second, in, out->second.first,
        n));
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
  }

  //! From now on.
  void listen(const Process::Outlet& o)
  {
    auto& res = output_of(o.id().val());
    switch(o.type())
    {
      case PortType::Audio:
        res.audio.assign(frames, 0.);
        connect<ossia::audio_inlet>(o, [this, &res](ossia::audio_inlet& in) {
          for(int i = 0; i < buffer; i++)
            res.audio.push_back(
                in->channels() > 0 && in->channel(0).size() > std::size_t(i)
                    ? in->channel(0)[i]
                    : 0.);
        });
        break;
      case PortType::Midi:
        connect<ossia::midi_inlet>(o, [this, &res](ossia::midi_inlet& in) {
          for(auto m : in->messages)
          {
            m.timestamp += frames;
            res.midi.push_back(m);
          }
        });
        break;
      case PortType::Message:
        connect<ossia::value_inlet>(o, [this, &res](ossia::value_inlet& in) {
          for(auto& v : in->get_data())
            res.values.emplace_back(frames + v.timestamp, v.value);
        });
        break;
      default:
        break;
    }
  }

  //! Made if it is not there
  output& output_of(int32_t id)
  {
    auto& o = outputs[id];
    if(!o)
      o = std::make_unique<output>();
    return *o;
  }
  output& of(const Process::Outlet* o)
  {
    REQUIRE(o);
    return *outputs.at(o->id().val());
  }
  output& main(PortType t) { return of(rack.outletList().main(t)); }

  //! At a sample from now.
  void send(int status, int a, int b, int64_t at = 0)
  {
    pending.push_back(midi(status, a, b, frames + at));
  }
  void on(int note, int64_t at = 0, int velocity = 100)
  {
    send(0x90, note, velocity, at);
  }
  void off(int note, int64_t at = 0) { send(0x80, note, 0, at); }

  void run(int buffers)
  {
    ossia::set_thread_pinned(ossia::thread_type::Audio, 0);
    for(int k = 0; k < buffers; k++, frames += buffer)
    {
      ossia::token_request tk;
      tk.prev_date = ossia::time_value{frames};
      tk.date = ossia::time_value{frames + buffer};
      source->request(tk);
      for(auto& [id, o] : outputs)
        if(o->node)
          o->node->request(tk);
      if(before)
        before();
      (*tick)(buffer, double(frames) / st.sampleRate);
      if(after)
        after();
    }
    ossia::set_thread_pinned(ossia::thread_type::Ui, 0);
  }
  void sync()
  {
    for(int i = 0; i < 4; i++)
    {
      QApplication::processEvents();
      score::test::run_exec(plug);
    }
  }
};
}
