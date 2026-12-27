#pragma once
#include <Process/Dataflow/PortType.hpp>

#include <score/plugins/Interface.hpp>
#include <score/plugins/InterfaceList.hpp>

#include <ossia/dataflow/graph_node.hpp>
#include <ossia/dataflow/nodes/effect_lanes.hpp>
#include <ossia/dataflow/nodes/note_rack.hpp>

#include <score_lib_process_export.h>

#include <memory>

namespace Process
{
class Outlet;
}
namespace Execution
{
struct Context;

//! What lets one type of what a graph makes through, when its gates say so.
struct OutputMix
{
  std::shared_ptr<ossia::graph_node> node;
  //! Takes all the outputs of the graph that are of this type. That of a lane is
  //! the second one, after what came to the lane.
  ossia::inlet_ptr in{};
  ossia::outlet_ptr out{};

  explicit operator bool() const noexcept { return bool(node); }
  bool operator==(const OutputMix&) const noexcept = default;
};

/**
 * @brief Makes the mixes of some types of outputs, of the pads of a rack and of
 * the lanes of an effect sequencer.
 *
 * These do not know what is rendered: whoever does registers one of these.
 * The node reads the pad or the lane when it runs, always after the rack or the
 * grid. It has to outlive the graphs that a pad has one after the other.
 */
class SCORE_LIB_PROCESS_EXPORT OutputMixFactory : public score::InterfaceBase
{
  SCORE_INTERFACE(OutputMixFactory, "2d0c7f0e-3a5c-4c1e-9d0f-6f2f6a4c9a31")
public:
  ~OutputMixFactory() override;

  virtual bool matches(Process::PortType type) const noexcept = 0;
  virtual OutputMix makePad(
      Process::PortType type, std::shared_ptr<ossia::rack_pad> pad,
      const Context& ctx) const = 0;
  //! @p grid has the lane, and those before it.
  virtual OutputMix makeLane(
      Process::PortType type, std::shared_ptr<ossia::effect_lane> lane,
      std::shared_ptr<ossia::effect_grid_node> grid,
      std::shared_ptr<ossia::effect_routing> routing,
      const Context& ctx) const = 0;

  //! After all the lanes, for what is rendered: gives them with the input when the
  //! routing asks for it. The input is the first one. None by default.
  virtual OutputMix makeDry(
      Process::PortType type, std::shared_ptr<ossia::effect_grid_node> grid,
      std::shared_ptr<ossia::effect_routing> routing, const Context& ctx) const;

  //! What makes one thing of all the pads that go to the main outlet, for the
  //! types that several cables to one inlet do not mix. None by default.
  virtual OutputMix makeMain(Process::PortType type, const Context& ctx) const;

  //! For the previews of what is rendered: the outlet is what this mix makes, or
  //! nothing. Nothing by default.
  virtual void show(Process::Outlet& outlet, const OutputMix& mix) const;
};

class SCORE_LIB_PROCESS_EXPORT OutputMixFactoryList final
    : public score::InterfaceList<OutputMixFactory>
{
public:
  ~OutputMixFactoryList();

  //! None if nothing here renders this type.
  OutputMix makePad(
      Process::PortType type, const std::shared_ptr<ossia::rack_pad>& pad,
      const Context& ctx) const;
  OutputMix makeLane(
      Process::PortType type, const std::shared_ptr<ossia::effect_lane>& lane,
      const std::shared_ptr<ossia::effect_grid_node>& grid,
      const std::shared_ptr<ossia::effect_routing>& routing,
      const Context& ctx) const;
  OutputMix makeDry(
      Process::PortType type, const std::shared_ptr<ossia::effect_grid_node>& grid,
      const std::shared_ptr<ossia::effect_routing>& routing, const Context& ctx) const;
  void show(Process::Outlet& outlet, const OutputMix& mix) const;
  OutputMix makeMain(Process::PortType type, const Context& ctx) const;
};
}
