#include <Gfx/CameraDevice.hpp>
#include <Gfx/GfxExecNode.hpp>

#include <Gfx/GfxParameter.hpp>
#include <Gfx/TexturePort.hpp>

#include <core/application/ApplicationSettings.hpp>

#include <ossia/dataflow/port.hpp>
#include <ossia/detail/ssize.hpp>
#include <ossia/network/value/format_value.hpp>

#include <QCoreApplication>
#include <QPointer>
namespace Gfx
{
gfx_exec_node::~gfx_exec_node()
{
  controls.clear();
}

Execution::ExecutionCommand publishNodeId(
    Execution::ProcessComponent& component, std::shared_ptr<gfx_exec_node> node)
{
  const int32_t script_index = node->script_index;
  return [self = QPointer{&component}, node = std::move(node), script_index] {
    QMetaObject::invokeMethod(
        QCoreApplication::instance(),
        [self, weak = std::weak_ptr{node}, script_index, id = node->id] {
      // Removed or edited again in the meantime
      const auto node = weak.lock();
      if(!self || !node || self->node != node || node->script_index != script_index)
        return;
      for(auto* outlet : self->process().outlets())
        if(auto* out = qobject_cast<TextureOutlet*>(outlet))
          out->nodeId = id;
    },
        Qt::QueuedConnection);
  };
}

void gfx_exec_node::link_cable_to_inlet(ossia::inlet* inlet, int inlet_i)
{
  for(ossia::graph_edge* cable : inlet->sources)
  {
    // Should be impossible to not be connected to a gfx_exec_node
    if(auto src_gfx = dynamic_cast<gfx_exec_node*>(cable->out_node.get()))
    {
      if(src_gfx->executed() || cable->delayed())
      {
        int32_t port_idx = index_of(src_gfx->m_outlets, cable->out);
        assert(port_idx != -1);
        {
          Process::CableType t{};
          switch(cable->con.index())
          {
            case 0:
            case 4:
              t = Process::CableType::ImmediateGlutton;
              break;
            case 1:
              t = Process::CableType::ImmediateStrict;
              break;
            case 2:
              t = Process::CableType::DelayedGlutton;
              break;
            case 3:
              t = Process::CableType::DelayedStrict;
              break;
          }

          exec_context->setEdge(
              port_index{src_gfx->id, port_idx}, port_index{this->id, inlet_i}, t);
        }
      }
    }
  }
}

void gfx_exec_node::write_controls() noexcept
{
  // The last value in the port is the one that gets used
  const auto brought_by_cable = [this](const ossia::value_port& port) {
    if(port.get_data().empty())
      return false;
    for(ossia::inlet* inlet : this->m_inlets)
      if(inlet->target<ossia::value_port>() == &port)
        return !inlet->sources.empty();
    return false;
  };

  for(auto& ctl : controls)
  {
    if(ctl->changed)
    {
      // What a cable brings on the first tick is not replaced by the value that
      // the control merely starts with: the source may not send it again.
      if(!ctl->initial || !brought_by_cable(*ctl->port))
        ctl->port->write_value(ctl->value, 0);
      ctl->changed = false;
    }
    ctl->initial = false;
  }
}

void gfx_exec_node::run(
    const ossia::token_request& tk, ossia::exec_state_facade estate) noexcept
{
  m_last_flicks = tk.date;
  write_controls();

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
        if(auto in = inlet->address.target<ossia::net::parameter_base*>();
           in && (*in)->get_type() == ossia::parameter_type::TEXTURE)
        {
          auto cam = static_cast<ossia::gfx::texture_parameter*>(*in);
          cam->pull_texture({this->id, inlet_i});
        }

        auto& p = inlet->cast<ossia::texture_inlet>();
        msg.input[inlet_i] = p.data;
        link_cable_to_inlet(inlet, inlet_i);
        break;
      }

      case ossia::geometry_port::which: {

        if(auto in = inlet->address.target<ossia::net::parameter_base*>();
           in && (*in)->get_type() == ossia::parameter_type::GEOMETRY)
        {
          auto cam = static_cast<ossia::gfx::geometry_parameter*>(*in);
          cam->pull_geometry({this->id, inlet_i});
        }

        auto& p = inlet->cast<ossia::geometry_port>();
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
        p->push_texture({this->id, static_cast<int32_t>(outletIndex)});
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
      ctrl->initial = false;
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
