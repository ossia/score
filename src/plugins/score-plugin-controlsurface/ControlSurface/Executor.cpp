#include "Executor.hpp"

#include <Process/ExecutionFunctions.hpp>
#include <Process/ExecutionTransaction.hpp>

#include <ossia/dataflow/execution_state.hpp>
#include <ossia/dataflow/graph/graph_interface.hpp>
#include <ossia/dataflow/port.hpp>
#include <ossia/detail/math.hpp>
#include <ossia/network/common/destination_qualifiers.hpp>
#include <ossia/network/common/path.hpp>

#include <array>
#include <memory>
#include <utility>

namespace ossia
{
template <typename T>
std::function<void(T&)> set_destination_impl(
    execution_state& s, graph_interface& g, const State::AddressAccessor& address)
{
  if(address.address.device.isEmpty())
  {
    return [&s, &g](T& port) {
      if(port.address)
      {
        s.unregister_port(port);
        port.address = {};
        if(ossia::value_port* dat = port.template target<ossia::value_port>())
        {
          dat->address_unit = {};
          dat->index = {};
        }
        g.mark_dirty();
      }
    };
  }

  auto& qual = address.qualifiers.get();
  if(auto n = Execution::findNode(s, address.address))
  {
    return [&s, &g, n, qual](T& port) {
      auto p = n->get_parameter();
      if(p)
      {
        s.unregister_port(port);
        port.address = p;
        if(ossia::value_port* dat = port.template target<ossia::value_port>())
        {
          dat->address_unit = qual.unit;
          dat->index = qual.accessors;
        }
        s.register_port(port);
        g.mark_dirty();
      }
      else
      {
        s.unregister_port(port);
        port.address = n;
        s.register_port(port);
        g.mark_dirty();
      }
    };
  }
  else if(auto ad = address.address.toString_unsafe().toStdString();
          ossia::traversal::is_pattern(ad))
  {
    // OPTIMIZEME
    auto path = ossia::traversal::make_path(ad);
    if(path)
    {
      return [&s, &g, path = std::move(path)](T& port) {
        s.unregister_port(port);
        port.address = std::move(*path);
        if(ossia::value_port* dat = port.template target<ossia::value_port>())
        {
          dat->address_unit = {};
          dat->index.clear();
        }
        s.register_port(port);
        g.mark_dirty();
      };
    }
    else
    {
      return [&s, &g](T& port) {
        s.unregister_port(port);
        port.address = {};
        if(ossia::value_port* dat = port.template target<ossia::value_port>())
        {
          dat->address_unit = {};
          dat->index.clear();
        }
        g.mark_dirty();
      };
    }
  }
  else
  {
    return [](T& port) {};
  }
}

class control_surface_node : public ossia::nonowning_graph_node
{
public:
  std::vector<std::pair<ossia::value*, bool>> controls;

  std::pair<ossia::value*, bool>& add_control()
  {
    auto inletport = new ossia::value_inlet;
    auto outletport = new ossia::value_outlet;
    controls.push_back({new ossia::value, false});
    m_inlets.push_back(inletport);
    m_outlets.push_back(outletport);
    return controls.back();
  }

  //! Runs in the audio thread: a control added while playing is in the node once
  //! the commands before this one have run, and its place in memory can change
  struct control_updater
  {
    std::weak_ptr<control_surface_node> weak_node;
    int index{};
    ossia::value v;

    void operator()() noexcept
    {
      auto node = weak_node.lock();
      if(!node || !ossia::valid_index(index, node->controls))
        return;
      auto& control = node->controls[index];
      *control.first = std::move(v);
      control.second = true;
    }
  };

  void run(const token_request&, exec_state_facade) noexcept override
  {
    // TODO take input port data into account.
    const int n = std::ssize(controls);
    for(int i = 0; i < n; i++)
    {
      auto& ctl = controls[i];
      if(ctl.second)
      {
        auto vp = m_outlets[i]->target<ossia::value_port>();
        vp->write_value(std::move(*ctl.first), 0);
        ctl.second = false;
      }
    }
  }

  std::string label() const noexcept override { return "control surface"; }
};
}

namespace ControlSurface
{

struct con_unvalidated
{
  const Execution::Context& ctx;
  const int i;
  std::weak_ptr<ossia::control_surface_node> weak_node;
  void operator()(const ossia::value& val)
  {
    ctx.executionQueue.enqueue(
        ossia::control_surface_node::control_updater{weak_node, i, val});
  }
};

ProcessExecutorComponent::ProcessExecutorComponent(
    Model& element, const Execution::Context& ctx, QObject* parent)
    : Execution::ProcessComponent_T<ControlSurface::Model, ossia::node_process>{
        element, ctx, "ControlSurface", parent}
{
  auto node = ossia::make_node<ossia::control_surface_node>(*ctx.execState);
  this->node = node;
  this->m_ossia_process = std::make_shared<ossia::node_process>(this->node);

  // Initialize all the controls in the node with the current value.
  // And update the node when the UI changes

  // TODO do it also when they change
  const auto& map = element.outputAddresses();
  for(auto& ctl : element.inlets())
  {
    std::pair<ossia::value*, bool>& p = node->add_control();
    auto& inlet = *node->root_inputs().back();
    auto& in_port = *inlet.target<ossia::value_port>();
    auto& outlet = *node->root_outputs().back();
    auto& out_port = *outlet.target<ossia::value_port>();

    auto ctrl = safe_cast<Process::ControlInlet*>(ctl);
    *p.first = ctrl->value(); // TODO does this make sense ?
    p.second = true;          // we will send the first value

    const State::AddressAccessor& addr = map.at(ctl->id().val());
    system().setup.set_destination(addr, &outlet);
    m_addresses.emplace_back(ctl->id().val(), addr);
    ctrl->setupExecution(inlet, this);

    // The outlet is the port that carries an address here, and register_node()
    // only pushes the declaration to the inlet.
    const ossia::unit_t declared = ctrl->unit().get();
    in_exec([&in_port, &out_port, declared] {
      if(declared)
        in_port.type = declared;
      out_port.domain = in_port.domain;
      out_port.type = in_port.type;
    });

    std::weak_ptr<ossia::control_surface_node> weak_node = node;
    followDomain(*ctrl, m_currentIndex);
    QObject::connect(
        ctrl, &Process::ControlInlet::valueChanged, this,
        con_unvalidated{ctx, m_currentIndex++, weak_node});
  }

  QObject::connect(
      &element, &Model::controlAdded, this, [this](const Id<Process::Port>& id) {
        auto& inl = *static_cast<Process::ControlInlet*>(this->process().inlet(id));
        inletAdded(inl);
      });
  QObject::connect(
      &element, &Model::outputAddressesChanged, this, [this] { updateAddresses(); });
}

void ProcessExecutorComponent::updateAddresses()
{
  auto& ctx = this->system();
  const auto& map = this->process().outputAddresses();
  std::weak_ptr<ossia::control_surface_node> weak_node
      = std::dynamic_pointer_cast<ossia::control_surface_node>(this->node);
  for(int i = 0; i < std::ssize(m_addresses); i++)
  {
    auto& [id, current] = m_addresses[i];
    const auto it = map.find(id);
    if(it == map.end() || it->second == current)
      continue;
    current = it->second;
    in_exec([i, weak_node,
             clear = ossia::set_destination_impl<ossia::outlet>(
                 *ctx.execState, *ctx.execGraph, State::AddressAccessor{}),
             set = ossia::set_destination_impl<ossia::outlet>(
                 *ctx.execState, *ctx.execGraph, current)] {
      if(auto node = weak_node.lock(); node && i < std::ssize(node->root_outputs()))
      {
        auto& outlet = *node->root_outputs()[i];
        clear(outlet);
        set(outlet);
      }
    });
  }
}

void ProcessExecutorComponent::inletAdded(Process::ControlInlet& inl)
{
  auto& ctx = this->system();
  const auto& map = this->process().outputAddresses();

  auto v = inl.value(); // TODO does this make sense ?

  std::shared_ptr<ossia::value_inlet> fake = std::make_shared<ossia::value_inlet>();
  inl.setupExecution(*fake, this);

  const State::AddressAccessor& addr = map.at(inl.id().val());
  m_addresses.emplace_back(inl.id().val(), addr);
  auto set_addr
      = ossia::set_destination_impl<ossia::outlet>(*ctx.execState, *ctx.execGraph, addr);

  const ossia::unit_t declared = inl.unit().get();

  std::weak_ptr<ossia::control_surface_node> weak_node
      = std::dynamic_pointer_cast<ossia::control_surface_node>(this->node);
  in_exec([v, weak_node, set_addr, declared, fake = std::move(fake)]() mutable {
    if(auto node = weak_node.lock())
    {
      std::pair<ossia::value*, bool>& p = node->add_control();
      *p.first = std::move(v);
      p.second = true;

      auto& inlet = *node->root_inputs().back();
      auto& in_port = *inlet.target<ossia::value_port>();
      auto& outlet = *node->root_outputs().back();
      auto& out_port = *outlet.target<ossia::value_port>();
      set_addr(outlet);

      auto& fake_port = *fake->target<ossia::value_port>();
      in_port.domain = fake_port.domain;
      in_port.type = declared ? ossia::complex_type{declared} : fake_port.type;
      out_port.domain = fake_port.domain;
      out_port.type = in_port.type;
    }
  });

  // Note: we cannot remove inlets in the exec as this would shift all the indices.
  // We cannot use pointers / refs in con_unvalidated as they may be invalidated upon reallocation.
  followDomain(inl, m_currentIndex);
  QObject::connect(
      &inl, &Process::ControlInlet::valueChanged, this,
      con_unvalidated{ctx, m_currentIndex++, weak_node});
}

void ProcessExecutorComponent::followDomain(Process::ControlInlet& inl, int i)
{
  std::weak_ptr<ossia::control_surface_node> weak_node
      = std::dynamic_pointer_cast<ossia::control_surface_node>(this->node);
  QObject::connect(
      &inl, &Process::ControlInlet::domainChanged, this, [this, &inl, i, weak_node] {
    // What the control gives to a port: for the inlet and for the outlet
    auto next = std::make_shared<std::array<ossia::domain, 2>>();
    {
      ossia::value_inlet port;
      inl.setupExecution(port, this);
      next->fill(port->domain);
    }
    in_exec([i, weak_node, next = std::move(next),
             gcq = weak_gc]() mutable {
      if(auto node = weak_node.lock(); node && i < std::ssize(node->root_inputs()))
      {
        std::swap(
            node->root_inputs()[i]->target<ossia::value_port>()->domain, (*next)[0]);
        std::swap(
            node->root_outputs()[i]->target<ossia::value_port>()->domain, (*next)[1]);
      }
      if(auto gc_queue = gcq.lock())
        gc_queue->enqueue(Execution::gc(std::move(next)));
    });
  });
}

ProcessExecutorComponent::~ProcessExecutorComponent() { }

}
