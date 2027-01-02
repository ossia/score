#pragma once
#include <Process/Dataflow/Port.hpp>
#include <Process/Execution/ProcessComponent.hpp>
#include <Process/ExecutionSetup.hpp>

#include <ControlSurface/Process.hpp>

#include <ossia/dataflow/node_process.hpp>
#include <ossia/detail/ssize.hpp>

#include <utility>
#include <vector>

namespace ossia
{
class control_surface_node;
}
namespace ControlSurface
{
class Model;

class ProcessExecutorComponent final
    : public Execution::ProcessComponent_T<ControlSurface::Model, ossia::node_process>
{
  COMPONENT_METADATA("bab572b1-37eb-4f32-8f72-d5b79b65cfe9")
public:
  ProcessExecutorComponent(
      ControlSurface::Model& element, const ::Execution::Context& ctx, QObject* parent);

  void inletAdded(Process::ControlInlet& inl);
  //! The range of the control goes to the ports of index i when it changes: the
  //! values sent are scaled from it to the one of the parameter
  void followDomain(Process::ControlInlet& inl, int i);
  void updateAddresses();

  ~ProcessExecutorComponent();

private:
  //! By index in the node, with the id of the control: one that is removed
  //! leaves its ports there
  std::vector<std::pair<int32_t, State::AddressAccessor>> m_addresses;
  int m_currentIndex{};
};
using ProcessExecutorComponentFactory
    = Execution::ProcessComponentFactory_T<ProcessExecutorComponent>;
}
