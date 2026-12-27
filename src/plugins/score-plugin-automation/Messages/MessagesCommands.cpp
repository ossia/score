#include "MessagesCommands.hpp"

#include <LocalTree/ScriptableReference.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <score/serialization/DataStreamVisitor.hpp>

namespace Messages
{
EditMessages::EditMessages(const ProcessModel& p, Change change)
    : m_path{p}
    , m_change{std::move(change)}
{
  const auto& ctx = score::IDocument::documentContext(p);
  for(auto& [place, lane] : m_change.lanesAdded)
    if(!lane.address.address.anchor)
      LocalTree::anchor(lane.address, ctx);
}

void EditMessages::undo(const score::DocumentContext& ctx) const
{
  m_path.find(ctx).revert(m_change);
}

void EditMessages::redo(const score::DocumentContext& ctx) const
{
  m_path.find(ctx).apply(m_change);
}

void EditMessages::serializeImpl(DataStreamInput& s) const
{
  s << m_path << m_change;
}

void EditMessages::deserializeImpl(DataStreamOutput& s)
{
  s >> m_path >> m_change;
}

bool submit(const score::DocumentContext& ctx, const ProcessModel& p, Change change)
{
  if(change.empty())
    return false;
  std::vector<int64_t> added;
  added.reserve(change.added.size());
  for(const auto& [place, m] : change.added)
    added.push_back(place);
  CommandDispatcher<>{ctx.commandStack}.submit<EditMessages>(p, std::move(change));
  if(!added.empty())
    const_cast<ProcessModel&>(p).selectMessages(std::move(added));
  return true;
}
}
