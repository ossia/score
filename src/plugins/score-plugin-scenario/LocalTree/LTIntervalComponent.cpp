// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "IntervalComponent.hpp"

#include <State/Expression.hpp>

#include <Process/Dataflow/Port.hpp>
#include <Process/ProcessHost.hpp>

#include <score/application/ApplicationContext.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentContext.hpp>

#include <ossia/detail/algorithms.hpp>

namespace LocalTree
{
template <typename Property, typename Object>
auto add_value_property(
    ossia::net::node_base& n, Object& obj, const std::string& name, QObject* context)
{
  auto node = n.create_child(name);
  SCORE_ASSERT(node);

  auto addr = node->create_parameter(obj.value().get_type());
  SCORE_ASSERT(addr);

  addr->set_access(ossia::access_mode::BI);
  return std::make_unique<PropertyWrapper<Property>>(*addr, obj, context);
}
//! Publishes the exposed controls of a process.
class ControlsComponentBase : public ProcessComponent
{
public:
  ControlsComponentBase(
      ossia::net::node_base& node, Process::ProcessModel& proc,
      const score::DocumentContext& doc, QObject* parent)
      : ProcessComponent{node, proc, doc, "ProcessComponent", parent}
  {
    recompute();

    connect(
        &proc, &Process::ProcessModel::controlAdded, this,
        &ControlsComponentBase::recompute);
    connect(
        &proc, &Process::ProcessModel::controlRemoved, this,
        &ControlsComponentBase::recompute);
    connect(
        &proc, &Process::ProcessModel::controlOutletAdded, this,
        &ControlsComponentBase::recompute);
    connect(
        &proc, &Process::ProcessModel::controlOutletRemoved, this,
        &ControlsComponentBase::recompute);
    connect(
        &proc, &Process::ProcessModel::inletsChanged, this,
        &ControlsComponentBase::recompute);
    connect(
        &proc, &Process::ProcessModel::outletsChanged, this,
        &ControlsComponentBase::recompute);
  }

  ~ControlsComponentBase() override
  {
    disconnectOutlets();
    for(int i = 2, n = m_properties.size(); i < n; i++)
      m_properties[i].get()->clear();
    while(m_properties.size() > 2)
      m_properties.pop_back();
  }

  void disconnectOutlets()
  {
    for(const auto& c : m_execution)
      QObject::disconnect(c);
    m_execution.clear();
  }

  void recompute()
  {
    disconnectOutlets();
    // important: we have to remove things in reverse order than they were added.
    // otherwise a parent property wrapper gets deleted before its children, which
    // will still try to access its parent in its own destructor.
    for(int i = 2, n = m_properties.size(); i < n; i++)
      m_properties[i].get()->clear();

    while(m_properties.size() > 2)
      m_properties.pop_back();
    auto& proc = process();
    for(auto& inlet : proc.inlets())
      if(auto control = qobject_cast<Process::ControlInlet*>(inlet))
        add_inlet(*control);

    for(auto& outlet : proc.outlets())
      if(auto control = qobject_cast<Process::ControlOutlet*>(outlet))
        add_outlet(*control);
  }

  void add_inlet(Process::ControlInlet& control)
  {
    if(!control.exposed().isEmpty())
    {
      try
      {
        m_properties.push_back(
            add_property<Process::Inlet::p_address>(
                this->node(), control, control.exposed().toStdString(), this));
        auto& port_node = m_properties.back()->addr.get_node();
        auto prop = add_value_property<Process::ControlInlet::p_value>(
            port_node, control, "value", this);
        auto& p = prop->addr;
        p.set_domain(control.domain());
        m_properties.push_back(std::move(prop));
      }
      catch(...)
      {
      }
    }
  }

  void add_outlet(Process::ControlOutlet& control)
  {
    if(!control.exposed().isEmpty())
    {
      try
      {
        m_properties.push_back(
            add_property<Process::Outlet::p_address>(
                this->node(), control, control.exposed().toStdString(), this));
        auto& port_node = m_properties.back()->addr.get_node();
        auto prop = add_value_property<Process::ControlOutlet::p_value>(
            port_node, control, "value", this);
        auto& p = prop->addr;
        p.set_domain(control.domain());

        // What plays is shown to the network, and is not an edit of the port
        const auto show = [&p, state = prop->state](const ossia::value& v) {
          const auto push = state->push_from_qt();
          if(p.value() != v)
            p.push_value(v);
        };
        m_execution.push_back(connect(
            &control, &Process::ControlOutlet::executionValueChanged, this, show));
        m_execution.push_back(connect(
            &control, &Process::Port::executionReset, this,
            [show, &control] { show(control.value()); }));
        m_properties.push_back(std::move(prop));
      }
      catch(...)
      {
      }
    }
  }

  //! From the outlets to the parameters in m_properties
  std::vector<QMetaObject::Connection> m_execution;
};

class DefaultProcessComponent final : public ControlsComponentBase
{
  COMPONENT_METADATA("0b801b8f-41db-49ca-a396-c26aadf3f1b5")
public:
  using ControlsComponentBase::ControlsComponentBase;
};

ProcessComponent* makeProcessComponent(
    ossia::net::node_base& parent, Process::ProcessModel& proc,
    const score::DocumentContext& doc, QObject* parent_comp);

//! A process hosting others (Nodal, a Javascript process): its own controls,
//! then its children under "processes", as an interval publishes its own.
class HostProcessComponent final
    : public ControlsComponentBase
    , public Nano::Observer
{
  COMPONENT_METADATA("6f0f6b0c-7a52-4cda-9d0a-5d1b8b3c2f41")
public:
  HostProcessComponent(
      ossia::net::node_base& node, Process::ProcessModel& proc,
      Process::ProcessHost& host, const score::DocumentContext& doc, QObject* parent)
      : ControlsComponentBase{node, proc, doc, parent}
      , m_host{host}
      , m_processesNode{*this->node().create_child("processes")}
  {
    auto& children = host.childProcesses();
    for(auto& child : children)
      add(child);
    children.mutable_added.connect<&HostProcessComponent::add>(this);
    children.removing.connect<&HostProcessComponent::remove>(this);
  }

  ~HostProcessComponent() override
  {
    auto& children = m_host.childProcesses();
    children.mutable_added.disconnect<&HostProcessComponent::add>(this);
    children.removing.disconnect<&HostProcessComponent::remove>(this);
    while(!m_children.empty())
      remove(*m_children.back().first);
  }

private:
  void add(Process::ProcessModel& child)
  {
    if(auto comp = makeProcessComponent(m_processesNode, child, system(), this))
    {
      child.components().add(comp);
      m_children.emplace_back(&child, comp);
    }
  }

  void remove(const Process::ProcessModel& child)
  {
    auto it = ossia::find_if(m_children, [&](auto& p) { return p.first == &child; });
    if(it == m_children.end())
      return;
    auto [model, comp] = *it;
    m_children.erase(it);
    model->components().remove(comp);
  }

  Process::ProcessHost& m_host;
  ossia::net::node_base& m_processesNode;
  std::vector<std::pair<Process::ProcessModel*, ProcessComponent*>> m_children;
};

ProcessComponent* makeProcessComponent(
    ossia::net::node_base& parent, Process::ProcessModel& proc,
    const score::DocumentContext& doc, QObject* parent_comp)
{
  auto& factories = doc.app.interfaces<ProcessComponentFactoryList>();
  if(auto factory = factories.factory(proc))
    return factory->make(parent, proc, doc, parent_comp);
  if(proc.metadata().getName().isEmpty())
    return nullptr;
  if(auto host = proc.asHost())
    return new HostProcessComponent{parent, proc, *host, doc, parent_comp};
  return new DefaultProcessComponent{parent, proc, doc, parent_comp};
}

IntervalBase::IntervalBase(
    ossia::net::node_base& parent, Scenario::IntervalModel& interval,
    const score::DocumentContext& doc, QObject* parent_comp)
    : parent_t{parent, interval.metadata(), interval,
               doc,    "IntervalComponent", parent_comp}
    , m_processesNode{*node().create_child("processes")}
{
  using namespace Scenario;

  add_get<IntervalDurations::p_min>(interval.duration);
  add_get<IntervalDurations::p_max>(interval.duration);
  add_get<IntervalDurations::p_default>(interval.duration);
  add_get<IntervalDurations::p_percentage>(interval.duration);

  add<IntervalDurations::p_speed>(interval.duration);
  m_properties.push_back(
      add_property<IntervalModel::p_liveMuted>(node(), interval, "muted", this));
}

ProcessComponent*
IntervalBase::make(ProcessComponentFactory& factory, Process::ProcessModel& process)
{
  return factory.make(m_processesNode, process, system(), this);
}

ProcessComponent* IntervalBase::make(Process::ProcessModel& process)
{
  if(process.metadata().getName().isEmpty())
    return nullptr;
  if(auto host = process.asHost())
    return new HostProcessComponent{m_processesNode, process, *host, system(), this};
  return new DefaultProcessComponent{m_processesNode, process, system(), this};
}

bool IntervalBase::removing(
    const Process::ProcessModel& cst, const ProcessComponent& comp)
{
  return true;
}

Interval::~Interval() { }

}
