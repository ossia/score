#include "Executor.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/Execution/ProcessClocks.hpp>
#include <Process/ExecutionContext.hpp>

#include <Sync/DocumentPlugin.hpp>
#include <Sync/EndpointFactory.hpp>

#include <score/tools/Bind.hpp>

#include <ossia/dataflow/graph_node.hpp>
#include <ossia/dataflow/port.hpp>
#include <ossia/sync/hub.hpp>

namespace Sync::TimelineSync
{
namespace
{
//! Has the model's inlets, so that its ports have somewhere to go; does nothing.
class sync_node final : public ossia::nonowning_graph_node
{
public:
  ossia::value_inlet in[2];
  sync_node()
  {
    for(auto& i : in)
      m_inlets.push_back(&i);
  }
  std::string label() const noexcept override { return "Timeline Sync"; }
  void run(const ossia::token_request&, ossia::exec_state_facade) noexcept override { }
};

//! Its binding lives while the interval it is in runs.
class sync_process final : public ossia::node_process
{
public:
  sync_process(
      std::shared_ptr<ossia::graph_node> n, std::shared_ptr<ossia::sync::hub> hub,
      std::shared_ptr<ossia::sync::binding> b)
      : ossia::node_process{std::move(n)}
      , m_hub{std::move(hub)}
      , m_binding{std::move(b)}
  {
  }

  void start() override
  {
    ossia::node_process::start();
    m_running = true;
    attach();
  }

  void stop() override
  {
    m_running = false;
    detach();
    ossia::node_process::stop();
  }

  //! Execution thread
  void set_binding(std::shared_ptr<ossia::sync::binding> b)
  {
    detach();
    m_binding = std::move(b);
    if(m_running)
      attach();
  }

  //! Execution thread
  void detach()
  {
    if(m_added)
    {
      m_hub->remove(m_binding.get());
      m_added = false;
    }
  }

private:
  void attach()
  {
    if(m_binding && parent_interval && !m_added)
    {
      m_binding->interval = parent_interval;
      m_hub->add(m_binding);
      m_added = true;
    }
  }

private:
  std::shared_ptr<ossia::sync::hub> m_hub;
  std::shared_ptr<ossia::sync::binding> m_binding;
  bool m_added{};
  bool m_running{};
};
}

Component::Component(Model& element, const ::Execution::Context& ctx, QObject* parent)
    : ::Execution::ProcessComponent_T<Model, ossia::node_process>{
        element, ctx, "Executor::TimelineSync", parent}
{
  auto node = ossia::make_node<sync_node>(*ctx.execState);
  this->node = node;

  m_binding = makeBinding();
  m_ossia_process = std::make_shared<sync_process>(node, ctx.syncHub, m_binding);

  con(element, &Model::clockProcessChanged, this, [this] { rebind(); });
  con(*element.endpoint, &Process::Port::addressChanged, this, [this] { rebind(); });

  con(*element.roleControl, &Process::ControlInlet::valueChanged, this,
      [this] { updateOptions(); });
  con(element, &Process::ProcessModel::followSettingsChanged, this,
      [this] { updateOptions(); });
}

std::shared_ptr<ossia::sync::binding> Component::makeBinding()
{
  auto& element = process();
  auto& ctx = system();
  std::shared_ptr<ossia::sync::endpoint> ep;
  if(element.clockProcess().valid())
  {
    if(auto proc = element.clockProcess().try_find(ctx.doc))
      ep = ctx.processClocks.clock(*proc);
  }
  else if(auto plug = ctx.doc.findPlugin<Sync::DocumentPlugin>())
  {
    if(auto key = DocumentPlugin::parseAddress(element.endpointAddress()))
      if(auto e = plug->endpoint(key->first, key->second); e && e->ep)
        ep = e->ep;
  }
  auto plug = ctx.doc.findPlugin<Sync::DocumentPlugin>();
  if(!ep)
  {
    if(plug)
      plug->setBindingStatus(element.id(), {});
    return {};
  }
  auto b = std::make_shared<ossia::sync::binding>();
  b->ep = std::move(ep);
  b->role = bindingRole(element.role());
  b->options = element.followSettings().toOssia();
  if(plug)
    plug->setBindingStatus(element.id(), b->status);
  return b;
}

void Component::rebind()
{
  m_binding = makeBinding();
  in_exec([proc = std::static_pointer_cast<sync_process>(m_ossia_process), b = m_binding] {
    proc->set_binding(b);
  });
}

void Component::cleanup()
{
  if(m_ossia_process)
    in_exec([proc = std::static_pointer_cast<sync_process>(m_ossia_process)] { proc->detach(); });
  ::Execution::ProcessComponent::cleanup();
}

Component::~Component()
{
  if(m_binding)
    if(auto plug = system().doc.findPlugin<Sync::DocumentPlugin>())
      plug->setBindingStatus(process().id(), {});
}

void Component::updateOptions()
{
  if(!m_binding)
    return;
  auto& m = process();
  const auto o = m.followSettings().toOssia();
  const auto role = bindingRole(m.role());
  in_exec([b = m_binding, o, role] {
    b->options = o;
    b->role = role;
  });
}
}
