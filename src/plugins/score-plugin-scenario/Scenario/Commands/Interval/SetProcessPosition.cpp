// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "SetProcessPosition.hpp"

#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>

#include <score/model/path/PathSerialization.hpp>

namespace Scenario
{
namespace Command
{
PutProcessBefore::PutProcessBefore(
    const IntervalModel& cst, std::optional<Id<Process::ProcessModel>> proc,
    Id<Process::ProcessModel> proc2)
    : m_path{cst}
    , m_proc{std::move(proc)}
    , m_proc2{std::move(proc2)}
    , m_oldPosition{cst.processes.map().position(m_proc2)}
{
  SCORE_ASSERT(m_oldPosition >= 0);
}

void PutProcessBefore::undo(const score::DocumentContext& ctx) const
{
  m_path.find(ctx).processes.setPosition(m_proc2, m_oldPosition);
}

void PutProcessBefore::redo(const score::DocumentContext& ctx) const
{
  auto& processes = m_path.find(ctx).processes;
  if(m_proc == m_proc2)
    return;
  int position = m_proc ? processes.map().position(*m_proc) : -1;
  if(position > processes.map().position(m_proc2))
    position--;
  processes.setPosition(m_proc2, position);
}

void PutProcessBefore::serializeImpl(DataStreamInput& s) const
{
  s << m_path << m_proc << m_proc2 << m_oldPosition;
}

void PutProcessBefore::deserializeImpl(DataStreamOutput& s)
{
  s >> m_path >> m_proc >> m_proc2 >> m_oldPosition;
}

PutStateProcessBefore::PutStateProcessBefore(
    const StateModel& cst, std::optional<Id<Process::ProcessModel>> proc,
    Id<Process::ProcessModel> proc2)
    : m_path{cst}
    , m_proc{std::move(proc)}
    , m_proc2{std::move(proc2)}
    , m_oldPosition{cst.stateProcesses.map().position(m_proc2)}
{
  SCORE_ASSERT(m_oldPosition >= 0);
}

void PutStateProcessBefore::undo(const score::DocumentContext& ctx) const
{
  m_path.find(ctx).stateProcesses.setPosition(m_proc2, m_oldPosition);
}

void PutStateProcessBefore::redo(const score::DocumentContext& ctx) const
{
  auto& processes = m_path.find(ctx).stateProcesses;
  if(m_proc == m_proc2)
    return;
  int position = m_proc ? processes.map().position(*m_proc) : -1;
  if(position > processes.map().position(m_proc2))
    position--;
  processes.setPosition(m_proc2, position);
}

void PutStateProcessBefore::serializeImpl(DataStreamInput& s) const
{
  s << m_path << m_proc << m_proc2 << m_oldPosition;
}

void PutStateProcessBefore::deserializeImpl(DataStreamOutput& s)
{
  s >> m_path >> m_proc >> m_proc2 >> m_oldPosition;
}
}
}
