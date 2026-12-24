// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "ScenarioRollbackStrategy.hpp"

#include <Scenario/Commands/Scenario/Creations/CreationMetaCommand.hpp>

#include <boost/range/adaptor/reversed.hpp>

void ScenarioRollbackStrategy::rollback(
    const score::DocumentContext& ctx, const std::vector<score::Command*>& cmds)
{
  for(const auto* cmd : boost::adaptors::reverse(cmds))
    Scenario::Command::CreationMetaCommand::undoStep(*cmd, ctx);
}
