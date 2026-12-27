#pragma once
#include <Process/Commands/ProcessCommandFactory.hpp>
#include <Process/Dataflow/Cable.hpp>

#include <score/command/Command.hpp>
#include <score/model/path/Path.hpp>

#include <score_lib_process_export.h>

#include <vector>

namespace Process
{
class Inlet;

//! The cables of an inlet, from bottom to top (Cable::order).
SCORE_LIB_PROCESS_EXPORT
std::vector<Cable*> orderedCables(const Inlet& inlet, const score::DocumentContext& ctx);

/**
 * @brief Puts the cables of an inlet in an order, from bottom to top.
 *
 * Those of the inlet that are not in the list stay below, as they were. A
 * cable added later goes on top.
 */
class SCORE_LIB_PROCESS_EXPORT ReorderCables final : public score::Command
{
  SCORE_COMMAND_DECL(Process::CommandFactoryName(), ReorderCables, "Reorder cables")
public:
  ReorderCables(
      const Inlet& inlet, const std::vector<Cable*>& bottomToTop,
      const score::DocumentContext& ctx);

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;

protected:
  void serializeImpl(DataStreamInput& s) const override;
  void deserializeImpl(DataStreamOutput& s) override;

private:
  std::vector<Path<Cable>> m_cables;
  std::vector<int32_t> m_old;
};
}
