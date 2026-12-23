#pragma once

#include <State/ValueConversion.hpp>

#include <Process/Execution/ProcessComponent.hpp>
#include <Process/ExecutionContext.hpp>

#include <Gfx/GfxContext.hpp>
#include <Gfx/GfxDevice.hpp>
#include <Gfx/GfxExecContext.hpp>

#include <ossia/dataflow/graph_edge.hpp>
#include <ossia/dataflow/graph_node.hpp>
#include <ossia/dataflow/port.hpp>
#include <ossia/detail/lockfree_queue.hpp>
#include <ossia/detail/triple_buffer.hpp>

#include <atomic>
#include <memory>
#include <vector>

#include <score_plugin_gfx_export.h>

namespace Gfx
{

template <typename Vector>
int64_t
index_of(Vector&& v, const typename std::remove_reference_t<Vector>::value_type& t)
{
  if(auto it = ossia::find(v, t); it != v.end())
  {
    return std::distance(v.begin(), it);
  }
  return -1;
}

struct exec_control
{
  ossia::value value{};
  ossia::value_port* port{};
  bool changed{};
  //! Still the value that the execution started with, not one set since
  bool initial{true};
};

using exec_controls = std::vector<std::shared_ptr<exec_control>>;
class SCORE_PLUGIN_GFX_EXPORT gfx_exec_node
    : public ossia::graph_node
    , public Execution::OrderedNode
{
public:
  using control = Gfx::exec_control;

  exec_controls controls;
  exec_controls control_outs;

  //! The latest value of a control output, on its way to the views.
  struct ui_control_out
  {
    ossia::triple_buffer<ossia::value> latest;
    //! Execution thread: swapped with the buffer, so that the storage of the
    //! values goes round between the two threads instead of being allocated
    ossia::value scratch;
  };
  //! One per control_outs, made with it. Only written while notify_ui is set,
  //! which the host keeps on while something reads them.
  std::vector<std::unique_ptr<ui_control_out>> ui_control_outs;
  std::atomic_bool notify_ui{};

  GfxExecutionAction* exec_context{};
  gfx_exec_node(GfxExecutionAction& e_ctx)
      : exec_context{&e_ctx}
  {
  }

  bool placeBefore(ossia::graph_node& next) override
  {
    auto* n = dynamic_cast<gfx_exec_node*>(&next);
    if(!n || n->placeId() == score::gfx::invalid_node_index)
      return false;
    exec_context->ui->place_node(placeId(), n->placeId());
    return true;
  }

  //! The node of the GfxContext that has the place of this one among the
  //! others: its own, unless another one keeps it until that one is made.
  virtual int32_t placeId() const noexcept { return id; }

  const std::shared_ptr<control>& add_control()
  {
    auto port = new ossia::value_inlet;
    m_inlets.push_back(port);

    controls.push_back(std::make_shared<control>());
    auto& c = controls.back();
    c->port = &**port;
    c->changed = true;

    return c;
  }

  const std::shared_ptr<control>& add_control_out()
  {
    auto port = new ossia::value_outlet;
    m_outlets.push_back(port);

    ui_control_outs.push_back(std::make_unique<ui_control_out>());
    control_outs.push_back(std::make_shared<control>());
    auto& c = control_outs.back();
    c->port = &**port;
    c->changed = false;

    return c;
  }

  auto add_value_port()
  {
    auto port = new ossia::value_inlet;
    m_inlets.push_back(port);
    return port;
  }

  auto add_texture()
  {
    auto port = new ossia::texture_inlet;
    m_inlets.push_back(port);
    return port;
  }

  auto add_texture_out()
  {
    auto port = new ossia::texture_outlet;
    m_outlets.push_back(port);
    return port;
  }

  auto add_geometry()
  {
    auto port = new ossia::geometry_inlet;
    m_inlets.push_back(port);
    return port;
  }

  auto add_geometry_out()
  {
    auto port = new ossia::geometry_outlet;
    m_outlets.push_back(port);
    return port;
  }

  auto add_audio()
  {
    auto port = new ossia::audio_inlet;
    m_inlets.push_back(port);
    return port;
  }

  ~gfx_exec_node();

  //! The node in the GfxContext. Once the node is handed to the execution, it
  //! belongs to that thread: another script or file replaces it there.
  int32_t id{score::gfx::invalid_node_index};
  std::atomic_int32_t script_index{0};
  ossia::time_value m_last_flicks{};
  void run(const ossia::token_request& tk, ossia::exec_state_facade) noexcept override;

  //! Puts the controls that changed in their ports, at the start of a tick.
  void write_controls() noexcept;
  void link_cable_to_inlet(ossia::inlet* inlet, int inlet_i);
  using ossia::graph_node::m_inlets;
  using ossia::graph_node::m_outlets;
};

/**
 * To run in the execution thread once the script of the node was replaced: its
 * new id comes to the texture outlets of the process, whose previews read it.
 * To be made in the UI thread, after the script_index of the script was taken.
 */
SCORE_PLUGIN_GFX_EXPORT Execution::ExecutionCommand publishNodeId(
    Execution::ProcessComponent& component, std::shared_ptr<gfx_exec_node> node);

struct SCORE_PLUGIN_GFX_EXPORT con_unvalidated
{
  const Execution::Context& ctx;
  const std::size_t i;
  const int32_t script_index{};
  std::weak_ptr<gfx_exec_node> weak_node;
  void operator()(const ossia::value& val);
};

}
