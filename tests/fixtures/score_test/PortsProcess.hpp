#pragma once

// A process with the ports a test asks for, of any type: it answers what it
// receives with something that can be told from it on each outlet. Include it in
// one source of the test only.

#include <functional>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/PortSerialization.hpp>
#include <Process/Execution/ProcessComponent.hpp>
#include <Process/ExecutionContext.hpp>
#include <Process/GenericProcessFactory.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessList.hpp>
#include <Process/ProcessMetadata.hpp>

#include <Gfx/GfxApplicationPlugin.hpp>
#include <Gfx/GfxExecNode.hpp>
#include <Gfx/Graph/Node.hpp>
#include <Gfx/Graph/Utils.hpp>
#include <Gfx/TexturePort.hpp>

#include <score/application/GUIApplicationContext.hpp>

#include <ossia/dataflow/node_process.hpp>
#include <ossia/dataflow/port.hpp>

#include <libremidi/ump_events.hpp>
#include <wobjectimpl.h>

#include <memory>
#include <vector>

namespace score::test
{
class PortsProcess;
}
PROCESS_METADATA(
    , score::test::PortsProcess, "a1c1f1b2-6d5e-4b0c-9a55-0c8e6f6a3d10", "TestPorts",
    "Test ports", Process::ProcessCategory::Other, "Test", "", "ossia team", {}, {}, {},
    {}, Process::ProcessFlags::SupportsAll)

namespace score::test
{
using port_types = std::vector<Process::PortType>;

//! What it gives when it runs, on each type of outlet
inline constexpr double own_level = 0.25;
inline constexpr float own_value = 99.f;
inline constexpr int own_pitch = 99;
inline constexpr int own_channels = 2;

class PortsProcess final : public Process::ProcessModel
{
  SCORE_SERIALIZE_FRIENDS
  PROCESS_METADATA_IMPL(score::test::PortsProcess)
  W_OBJECT(PortsProcess)
public:
  //! "audio,control>midi": the inlets, then the outlets. "#2" at the end gives it
  //! another voice, to tell what it sends from what others do.
  PortsProcess(
      const TimeVal& duration, const QString& ports,
      const Id<Process::ProcessModel>& id, QObject* parent)
      : Process::ProcessModel{duration, id, "TestPorts", parent}
  {
    metadata().setInstanceName(*this);
    m_voice = ports.section('#', 1).toInt();
    const auto sides = ports.section('#', 0, 0).split('>');
    SCORE_ASSERT(sides.size() == 2);
    int32_t n = 0;
    for(const auto& t : sides[0].split(',', Qt::SkipEmptyParts))
    {
      const Id<Process::Port> i{n++};
      if(t == "audio")
        m_inlets.push_back(new Process::AudioInlet{t, i, this});
      else if(t == "midi")
        m_inlets.push_back(new Process::MidiInlet{t, i, this});
      else if(t == "value")
        m_inlets.push_back(new Process::ValueInlet{t, i, this});
      else if(t == "control")
        m_inlets.push_back(new Process::ControlInlet{t, i, this});
      else if(t == "texture")
        m_inlets.push_back(new Gfx::TextureInlet{t, i, this});
      else if(t == "geometry")
        m_inlets.push_back(new Gfx::GeometryInlet{t, i, this});
      else
        SCORE_ABORT;
    }
    n = 0;
    for(const auto& t : sides[1].split(',', Qt::SkipEmptyParts))
    {
      const Id<Process::Port> i{n++};
      if(t == "audio")
      {
        auto out = new Process::AudioOutlet{t, i, this};
        out->setPropagate(true);
        m_outlets.push_back(out);
      }
      else if(t == "midi")
        m_outlets.push_back(new Process::MidiOutlet{t, i, this});
      else if(t == "value")
        m_outlets.push_back(new Process::ValueOutlet{t, i, this});
      else if(t == "texture")
        m_outlets.push_back(new Gfx::TextureOutlet{t, i, this});
      else if(t == "geometry")
        m_outlets.push_back(new Gfx::GeometryOutlet{t, i, this});
      else
        SCORE_ABORT;
    }
  }

  template <typename Impl>
  PortsProcess(Impl& vis, QObject* parent)
      : Process::ProcessModel{vis, parent}
  {
    vis.writeTo(*this);
  }

  int voice() const noexcept { return m_voice; }

private:
  int32_t m_voice{};
};

constexpr double level_of(int voice)
{
  return own_level / (1 << voice);
}

//! Ports of any type, never drawn: only the connections between them matter.
struct undrawn_node final : score::gfx::NodeModel
{
  undrawn_node(int inputs, int outputs)
  {
    for(int i = 0; i < inputs; i++)
      input.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Image, {}, {}});
    for(int i = 0; i < outputs; i++)
      output.push_back(new score::gfx::Port{this, {}, score::gfx::Types::Image, {}, {}});
  }
  void process(score::gfx::Message&&) override { }
};

inline ossia::inlet* make_inlet(Process::PortType t)
{
  switch(t)
  {
    case Process::PortType::Audio:
      return new ossia::audio_inlet;
    case Process::PortType::Midi:
      return new ossia::midi_inlet;
    case Process::PortType::Texture:
      return new ossia::texture_inlet;
    case Process::PortType::Geometry:
      return new ossia::geometry_inlet;
    default:
      return new ossia::value_inlet;
  }
}
inline ossia::outlet* make_outlet(Process::PortType t)
{
  switch(t)
  {
    case Process::PortType::Audio:
      return new ossia::audio_outlet;
    case Process::PortType::Midi:
      return new ossia::midi_outlet;
    case Process::PortType::Texture:
      return new ossia::texture_outlet;
    case Process::PortType::Geometry:
      return new ossia::geometry_outlet;
    default:
      return new ossia::value_outlet;
  }
}

//! A node with ports of any type, in the graph and in the renderer.
struct ports_node : Gfx::gfx_exec_node
{
  ports_node(Gfx::GfxExecutionAction& e, const port_types& in, const port_types& out)
      : gfx_exec_node{e}
  {
    for(auto t : in)
      m_inlets.push_back(make_inlet(t));
    for(auto t : out)
      m_outlets.push_back(make_outlet(t));
    id = e.ui->register_node(
        std::make_unique<undrawn_node>(int(in.size()), int(out.size())));
  }
  ~ports_node() { exec_context->ui->unregister_node(id); }
  std::string label() const noexcept override { return "ports"; }

  void link_graphics() noexcept
  {
    for(std::size_t i = 0; i < m_inlets.size(); i++)
      if(const auto w = m_inlets[i]->which();
         w == ossia::texture_port::which || w == ossia::geometry_port::which)
        link_cable_to_inlet(m_inlets[i], int(i));
  }
};

//! What came in an inlet in the last buffer
struct arrived
{
  double level{};
  std::vector<int> on, off;
  std::vector<float> values;
};

struct answering
{
  int voice{};
  //! How many times it was told to stop its notes
  int silenced{};
  bool sounding{};
  std::vector<arrived> in;
  std::function<void(const ossia::token_request&)> on_token;

  void listen(const ossia::inlets& ins)
  {
    in.assign(ins.size(), {});
    for(std::size_t i = 0; i < ins.size(); i++)
    {
      if(auto a = ins[i]->target<ossia::audio_port>())
      {
        for(auto& c : *a)
          for(double s : c)
            in[i].level = std::max(in[i].level, s);
      }
      else if(auto m = ins[i]->target<ossia::midi_port>())
      {
        for(auto& n : m->messages)
        {
          const int status = (n.data[0] >> 20) & 0xF;
          if(status == 9 || status == 8)
            (status == 9 ? in[i].on : in[i].off).push_back((n.data[0] >> 8) & 0x7F);
        }
      }
      else if(auto v = ins[i]->target<ossia::value_port>())
      {
        for(auto& x : v->get_data())
          in[i].values.push_back(ossia::convert<float>(x.value));
      }
    }
  }

  void answer(const ossia::outlets& outs, int64_t frames) noexcept
  {
    for(ossia::outlet* o : outs)
    {
      if(auto a = o->target<ossia::audio_port>())
      {
        a->set_channels(own_channels);
        for(auto& c : *a)
          c.assign(frames, level_of(voice));
      }
      else if(auto m = o->target<ossia::midi_port>())
      {
        // Held from one buffer to the next: a switch may come in between
        const uint8_t pitch = own_pitch - voice;
        auto msg = sounding ? libremidi::from_midi1::note_off(0, pitch, 0)
                            : libremidi::from_midi1::note_on(0, pitch, 100);
        msg.timestamp = 0;
        m->messages.push_back(msg);
      }
      else if(auto v = o->target<ossia::value_port>())
      {
        v->write_value(own_value + voice, 0);
      }
    }
    sounding = !sounding;
  }
};

struct answering_node final
    : ossia::graph_node
    , answering
{
  answering_node(const port_types& in, const port_types& out)
  {
    for(auto t : in)
      m_inlets.push_back(make_inlet(t));
    for(auto t : out)
      m_outlets.push_back(make_outlet(t));
  }
  std::string label() const noexcept override { return "answering"; }
  void all_notes_off() noexcept override { silenced++; }
  void run(const ossia::token_request& tk, ossia::exec_state_facade st) noexcept override
  {
    if(on_token)
      on_token(tk);
    listen(m_inlets);
    answer(m_outlets, st.bufferSize());
  }
};
struct answering_gfx_node final
    : ports_node
    , answering
{
  using ports_node::ports_node;
  void all_notes_off() noexcept override { silenced++; }
  void run(const ossia::token_request&, ossia::exec_state_facade st) noexcept override
  {
    link_graphics();
    listen(m_inlets);
    answer(m_outlets, st.bufferSize());
  }
};

class PortsComponent final
    : public Execution::ProcessComponent_T<PortsProcess, ossia::node_process>
{
  COMPONENT_METADATA("5f6d3a0e-52a5-4d43-8a58-0b8b3b0c3e55")
public:
  PortsComponent(PortsProcess& p, const Execution::Context& ctx, QObject* parent)
      : ProcessComponent_T{p, ctx, "TestPortsComponent", parent}
  {
    port_types in, out;
    for(auto i : p.inlets())
      in.push_back(i->type());
    for(auto o : p.outlets())
      out.push_back(o->type());
    const auto drawn = [](Process::PortType t) {
      return t == Process::PortType::Texture || t == Process::PortType::Geometry;
    };
    if(ossia::any_of(in, drawn) || ossia::any_of(out, drawn))
      node = ossia::make_node<answering_gfx_node>(
          *ctx.execState, ctx.doc.plugin<Gfx::DocumentPlugin>().exec, in, out);
    else
      node = ossia::make_node<answering_node>(*ctx.execState, in, out);
    dynamic_cast<answering&>(*node).voice = p.voice();
    m_ossia_process = std::make_shared<ossia::node_process>(node);
  }
};

//! For the time of an application: its lists of factories go with it
inline void register_ports_process(const score::GUIApplicationContext& ctx)
{
  const_cast<Process::ProcessFactoryList&>(
      ctx.interfaces<Process::ProcessFactoryList>())
      .insert(std::make_unique<Process::ProcessFactory_T<PortsProcess>>());
  const_cast<Execution::ProcessComponentFactoryList&>(
      ctx.interfaces<Execution::ProcessComponentFactoryList>())
      .insert(std::make_unique<Execution::ProcessComponentFactory_T<PortsComponent>>());
}
}

W_OBJECT_IMPL(score::test::PortsProcess)

template <>
inline void DataStreamReader::read(const score::test::PortsProcess& p)
{
  Process::readPorts(*this, p.m_inlets, p.m_outlets);
  m_stream << p.m_voice;
  insertDelimiter();
}
template <>
inline void DataStreamWriter::write(score::test::PortsProcess& p)
{
  Process::writePorts(
      *this, components.interfaces<Process::PortFactoryList>(), p.m_inlets, p.m_outlets,
      &p);
  m_stream >> p.m_voice;
  checkDelimiter();
}
template <>
inline void JSONReader::read(const score::test::PortsProcess& p)
{
  obj["Voice"] = p.m_voice;
  Process::readPorts(*this, p.m_inlets, p.m_outlets);
}
template <>
inline void JSONWriter::write(score::test::PortsProcess& p)
{
  p.m_voice = obj["Voice"].toInt();
  Process::writePorts(
      *this, components.interfaces<Process::PortFactoryList>(), p.m_inlets, p.m_outlets,
      &p);
}
