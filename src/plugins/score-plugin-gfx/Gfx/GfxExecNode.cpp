#include <Gfx/CameraDevice.hpp>
#include <Gfx/GfxExecNode.hpp>

#include <Gfx/GfxParameter.hpp>
#include <Gfx/Nodal/Opacity.hpp>

#include <core/application/ApplicationSettings.hpp>

#include <ossia/dataflow/port.hpp>
#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/ssize.hpp>
#include <ossia/network/value/format_value.hpp>

#include <algorithm>
#include <cstdint>
#include <utility>
namespace Gfx
{
gfx_exec_node::~gfx_exec_node()
{
  controls.clear();
}

namespace
{
Process::CableType cable_type(const ossia::graph_edge& cable) noexcept
{
  switch(cable.con.index())
  {
    case 1:
      return Process::CableType::ImmediateStrict;
    case 2:
      return Process::CableType::DelayedGlutton;
    case 3:
      return Process::CableType::DelayedStrict;
    default:
      return Process::CableType::ImmediateGlutton;
  }
}

//! The inlets followed so far: a delayed cable can lead back to one of them.
struct followed
{
  const ossia::inlet* inlet{};
  const followed* previous{};

  bool contains(const ossia::inlet* i) const noexcept
  {
    for(auto f = this; f; f = f->previous)
      if(f->inlet == i)
        return true;
    return false;
  }
};

//! What an outlet sends to a window: all of it is above or below what another
//! outlet sends there.
int32_t window_order(const ossia::outlet& out, int32_t inside) noexcept
{
  constexpr int32_t most = 1 << 12;
  const auto texture = out.which() == ossia::texture_port::which
                           ? static_cast<const ossia::texture_outlet*>(&out)
                           : nullptr;
  const auto stacking = texture ? std::min(texture->stacking, INT32_MAX / most - 1) : 0;
  return stacking * most + std::min(inside, most - 1);
}

//! The texture or geometry of the address that an inlet has.
void pull_address(const ossia::inlet& inlet, port_index sink)
{
  if(inlet.flags & ossia::inlet::address_off)
    return;
  const auto in = inlet.address.target<ossia::net::parameter_base*>();
  if(!in)
    return;
  if(inlet.which() == ossia::texture_port::which
     && (*in)->get_type() == ossia::parameter_type::TEXTURE)
    static_cast<ossia::gfx::texture_parameter*>(*in)->pull_texture(sink);
  else if(
      inlet.which() == ossia::geometry_port::which
      && (*in)->get_type() == ossia::parameter_type::GEOMETRY)
    static_cast<ossia::gfx::geometry_parameter*>(*in)->pull_geometry(sink);
}

//! What draws the textures of a clip that fades, null for all others.
const Nodal::opacity_node*
opacity_of(const ossia::graph_node& node, const ossia::outlet& out) noexcept
{
  if(out.which() != ossia::texture_port::which || node.bypassed())
    return nullptr;
  const auto itv = dynamic_cast<const ossia::nodes::interval*>(&node);
  return itv ? static_cast<const Nodal::opacity_node*>(itv->opacity()) : nullptr;
}

//! Calls f(source port, cable type) for what is drawn into an inlet, from
//! bottom to top, through the nodes that only pass it on and those that are
//! bypassed. The addresses of their inlets are pulled into the sink.
template <typename F>
void for_each_producer(
    const followed& at, const ossia::graph_edge* delayed, port_index sink,
    uint64_t search, F& f) noexcept
{
  for(const ossia::graph_edge* cable : at.inlet->sources)
  {
    const auto& node = *cable->out_node;
    if(!node.executed() && !cable->delayed())
      continue;
    const auto* late = cable->delayed() ? cable : delayed;
    auto src = dynamic_cast<const gfx_exec_node*>(&node);
    if(src && !src->bypassed())
    {
      const int32_t port_idx = index_of(src->m_outlets, cable->out);
      assert(port_idx != -1);
      f(port_index{src->id, port_idx}, cable_type(late ? *late : *cable));
    }
    else if(src && std::exchange(src->last_search, search) == search)
    {
      continue;
    }
    else if(const auto opacity = opacity_of(node, *cable->out))
    {
      if(!node.muted())
        f(port_index{opacity->id, 0}, cable_type(late ? *late : *cable));
    }
    else if(auto up = src ? src->bypassed_inlet(*cable->out)
                          : node.passed_inlet(*cable->out);
            up && !node.muted() && !at.contains(up))
    {
      pull_address(*up, sink);
      for_each_producer(followed{up, &at}, late, sink, search, f);
    }
  }
}

//! Whether the order of what is drawn into an inlet was decided. Otherwise it
//! is the one the renderer gives to edges of equal order. For 3D scenes it
//! always counts: the last camera wins.
bool is_ordered(const ossia::inlet& inlet) noexcept
{
  return inlet.which() == ossia::geometry_port::which || ossia::any_of(inlet.sources, [](const ossia::graph_edge* e) {
    return e->order != 0 || e->out_node->forwarded_inlet(*e->out);
  });
}
}

void GfxExecutionAction::link(const ossia::inlet& inlet, port_index sink) noexcept
{
  int32_t order = 0;
  const int32_t step = is_ordered(inlet) ? 1 : 0;
  auto link = [&](port_index source, Process::CableType t) {
    order += step;
    setEdge(source, sink, t, order);
  };
  for_each_producer(followed{&inlet}, nullptr, sink, ++current_search, link);
}

void gfx_exec_node::link_cable_to_inlet(const ossia::inlet* inlet, int inlet_i)
{
  exec_context->link(*inlet, port_index{this->id, inlet_i});
}

const ossia::inlet*
gfx_exec_node::bypassed_inlet(const ossia::outlet& out) const noexcept
{
  return passed_inlet(out);
}

void gfx_exec_node::run_pass_through(
    const ossia::token_request& tk, ossia::bypass_route,
    ossia::exec_state_facade) noexcept
{
  m_last_flicks = tk.date;
  exec_context->keepNode(this->id);

  // What goes round between bypassed nodes is their memory too
  for(std::size_t i = 0; i < m_inlets.size(); i++)
    for(const ossia::graph_edge* cable : m_inlets[i]->sources)
      if(auto src = dynamic_cast<const gfx_exec_node*>(cable->out_node.get());
         src && src->bypassed() && (src->executed() || cable->delayed()))
        exec_context->setEdge(
            port_index{src->id, int32_t(index_of(src->m_outlets, cable->out))},
            port_index{this->id, int32_t(i)}, cable_type(*cable));

  for(const auto* out : m_outlets)
    if(out->address)
      exec_context->forward(*this, *out);
}

void GfxExecutionAction::forward(
    const ossia::graph_node& node, const ossia::outlet& out) noexcept
{
  const auto address = out.address.target<ossia::net::parameter_base*>();
  if(!address || node.muted())
    return;
  const auto window = dynamic_cast<gfx_parameter_base*>(*address);
  const auto drawn = dynamic_cast<const gfx_exec_node*>(&node);
  const auto inlet = drawn ? drawn->bypassed_inlet(out) : node.passed_inlet(out);
  if(!window || !inlet)
    return;

  int32_t order = 0;
  const port_index sink{window->node_id, 0};
  auto link = [&](port_index source, Process::CableType t) {
    setEdge(source, sink, t, window_order(out, ++order));
  };
  pull_address(*inlet, sink);
  for_each_producer(followed{inlet}, nullptr, sink, ++current_search, link);
}

void gfx_exec_node::run(
    const ossia::token_request& tk, ossia::exec_state_facade estate) noexcept
{
  m_last_flicks = tk.date;
  {
    // Copy all the UI controls
    const int n = std::ssize(controls);
    for(int i = 0; i < n; i++)
    {
      auto& ctl = controls[i];
      if(ctl->changed)
      {
        ctl->port->write_value(ctl->value, 0);
        ctl->changed = false;
      }
    }
  }

  score::gfx::Message msg = exec_context->allocateMessage(this->m_inlets.size() + 1);
  msg.node_id = id;
  msg.token.date = tk.date;
  msg.token.parent_duration = tk.parent_duration;
  msg.token.sample_rate = estate.sampleRate();
  msg.input.resize(this->m_inlets.size());
  int inlet_i = 0;
  for(ossia::inlet* inlet : this->m_inlets)
  {
    switch(inlet->which())
    {
      case ossia::value_port::which: {
        auto& p = inlet->cast<ossia::value_port>();
        if(!p.get_data().empty())
        {
          msg.input[inlet_i] = std::move(p.get_data().back().value);

          p.get_data().clear();
        }

        break;
      }

      case ossia::texture_port::which: {
        pull_address(*inlet, port_index{this->id, inlet_i});
        auto& p = inlet->cast<ossia::texture_inlet>();
        msg.input[inlet_i] = p.data;
        link_cable_to_inlet(inlet, inlet_i);
        break;
      }

      case ossia::geometry_port::which: {
        pull_address(*inlet, port_index{this->id, inlet_i});
        link_cable_to_inlet(inlet, inlet_i);
        break;
      }

      case ossia::audio_port::which: {
        auto& p = inlet->cast<ossia::audio_port>();
        msg.input[inlet_i] = std::move(p.get());
        break;
      }
    }

    inlet_i++;
  }

  static const bool trace_gfx_exec
      = qEnvironmentVariableIsSet("SCORE_GFX_TRACE");
  for(std::size_t outletIndex = 0; outletIndex < m_outlets.size(); ++outletIndex)
  {
    auto* outlet = m_outlets[outletIndex];
    if(auto out = outlet->address.target<ossia::net::parameter_base*>())
    {
      // TODO same, ugh.
      if(auto p = dynamic_cast<gfx_parameter_base*>(*out))
      {
        if(trace_gfx_exec)
          fprintf(stderr, "GFX-EXEC node %d push_texture\n", this->id);
        p->push_texture(
            {this->id, static_cast<int32_t>(outletIndex)}, window_order(*outlet, 0));
      }
      else if(trace_gfx_exec)
        fprintf(
            stderr, "GFX-EXEC node %d outlet target is not a gfx parameter\n",
            this->id);
    }
    else if(trace_gfx_exec && outlet->which() == ossia::texture_port::which)
      fprintf(stderr, "GFX-EXEC node %d texture outlet UNRESOLVED\n", this->id);
  }

  exec_context->ui->send_message(std::move(msg));

  // Finally: if there are any new output controls, handle them
  const bool notify = notify_ui.load(std::memory_order_relaxed);
  for(int i = 0, n = int(control_outs.size()); i < n; i++)
  {
    auto& out_ctl = control_outs[i];
    if(std::exchange(out_ctl->changed, false))
    {
      // The views only show the latest value: it replaces the one they did
      // not take yet. The copy reuses the storage of a value of the same
      // type that came back from the views.
      if(notify)
      {
        auto& ui = *ui_control_outs[i];
        ui.scratch = out_ctl->value;
        ui.latest.produce(ui.scratch);
      }
      out_ctl->port->write_value(std::move(out_ctl->value), 0);
    }
  }
}

void con_unvalidated::operator()(const ossia::value& val)
{
  struct control_updater
  {
    std::shared_ptr<gfx_exec_node::control> ctrl;
    ossia::value v;

    void operator()() noexcept
    {
      ctrl->value = std::move(v);
      ctrl->changed = true;
    }
  };

  if(auto node = weak_node.lock())
  {
    // Check for the case where the node controls have changed
    // due to the script changing
    if(script_index != node->script_index)
      return;

    // This can happen if we sent controls from the UI before the execution engine had the time to add them
    // Note: ideally something should be fixed to make that fit with the case above
    if(i >= node->controls.size())
      return;
    ctx.executionQueue.enqueue(control_updater{node->controls[i], val});
  }
}
}
