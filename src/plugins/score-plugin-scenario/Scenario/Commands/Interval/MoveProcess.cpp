#include "MoveProcess.hpp"

#include <Process/ProcessHost.hpp>

#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <score/document/DocumentContext.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <score/tools/IdentifierGeneration.hpp>

namespace Scenario::Command
{

MoveProcess::MoveProcess(
    const IntervalModel& src, const IntervalModel& tgt,
    Id<Process::ProcessModel> processId, bool addSlot)
    : m_src{src}
    , m_tgt{tgt}
    , m_oldId{processId}
    , m_newId{Process::newProcessId(tgt.processes)}
    , m_oldIndex{src.processes.map().position(processId)}
    , m_oldScenes{scenePlacements(src.processes.at(processId))}
    , m_oldColor{src.processes.at(processId).metadata().getColor()}
    , m_oldSmall{src.smallView()}
    , m_tgtSmall{tgt.smallView()}
    , m_oldFull{src.fullView()}
    , m_tgtFull{tgt.fullView()}
    , m_oldCenter{src.nodalCenter()}
    , m_tgtCenter{tgt.nodalCenter()}
    , m_oldScale{src.nodalScale()}
    , m_tgtScale{tgt.nodalScale()}
    , m_addedSlot{addSlot}
    , m_oldVisible{src.smallViewVisible()}
    , m_tgtVisible{tgt.smallViewVisible()}
{
}

void MoveProcess::undo(const score::DocumentContext& ctx) const
{
  auto& src = m_src.find(ctx);
  auto& tgt = m_tgt.find(ctx);

  Process::ProcessModel& proc = tgt.processes.at(m_newId);
  const bool newCanvas = !src.hasNodalSlot();
  moveProcess(
      tgt, src, proc, m_oldId, {.index = m_oldIndex, .scenes = &m_oldScenes}, false,
      ctx);
  proc.metadata().setColor(m_oldColor);

  // The part of a nodal canvas in view, where the canvas comes back or goes
  // away: one that stays may have been moved since. Before the slots, whose
  // views read it.
  if(newCanvas)
  {
    src.setNodalCenter(m_oldCenter);
    src.setNodalScale(m_oldScale);
  }
  if(!tgt.hasNodalSlot())
  {
    tgt.setNodalCenter(m_tgtCenter);
    tgt.setNodalScale(m_tgtScale);
  }

  // Both intervals as they were: their slots, the nodal one included, its
  // place and height, and whether they showed them.
  src.replaceSmallView(m_oldSmall);
  src.replaceFullView(m_oldFull);
  src.setSmallViewVisible(m_oldVisible);
  tgt.replaceSmallView(m_tgtSmall);
  tgt.replaceFullView(m_tgtFull);
  tgt.setSmallViewVisible(m_tgtVisible);
}

void MoveProcess::redo(const score::DocumentContext& ctx) const
{
  auto& src = m_src.find(ctx);
  auto& tgt = m_tgt.find(ctx);

  moveProcess(src, tgt, src.processes.at(m_oldId), m_newId, {}, m_addedSlot, ctx);
}

void MoveProcess::serializeImpl(DataStreamInput& s) const
{
  s << m_src << m_tgt << m_oldId << m_newId << m_oldSmall << m_oldFull << m_oldIndex
    << m_oldScenes << m_oldColor << m_addedSlot << m_tgtSmall << m_tgtFull << m_oldVisible
    << m_tgtVisible << m_oldCenter << m_tgtCenter << m_oldScale << m_tgtScale;
}

void MoveProcess::deserializeImpl(DataStreamOutput& s)
{
  s >> m_src >> m_tgt >> m_oldId >> m_newId >> m_oldSmall >> m_oldFull >> m_oldIndex
      >> m_oldScenes >> m_oldColor >> m_addedSlot >> m_tgtSmall >> m_tgtFull >> m_oldVisible
      >> m_tgtVisible >> m_oldCenter >> m_tgtCenter >> m_oldScale >> m_tgtScale;
}
}
