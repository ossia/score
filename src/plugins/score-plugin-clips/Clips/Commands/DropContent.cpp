#include "DropContent.hpp"

#include <Scenario/Application/Drops/DropLayerInInterval.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <Clips/Commands/Forwarding.hpp>
#include <Clips/Track/Copy.hpp>

#include <score/document/DocumentInterface.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QMimeData>
#include <QPointer>

namespace Clips
{
bool canDrop(const QMimeData& mime, const score::DocumentContext& ctx)
{
  return mime.hasFormat(clipsMimeType) || Scenario::canDropProcesses(mime, ctx);
}

std::vector<Dropped> askDropped(
    const QMimeData& mime, const QObject& receiver, const score::DocumentContext& ctx)
{
  const QPointer<const QObject> alive{&receiver};
  auto res = Scenario::droppedProcesses(mime, ctx, Process::dropChooserMenu(ctx));
  if(!alive)
    res.clear();
  return res;
}

std::optional<bool> isLoop(const Scenario::IntervalModel& content, const Dropped& d)
{
  if(!ossia::any_of(d.processes, [](const auto& p) { return p.knowsLoop; }))
    return std::nullopt;
  return ossia::any_of(content.processes, [](const auto& p) { return p.loops(); });
}

bool fillContent(
    Scenario::Command::Macro& macro, const Scenario::IntervalModel& content,
    const Dropped& d)
{
  score::Dispatcher_T dispatcher{macro};
  bool ok = false;
  if(d.preset)
    ok = macro.loadProcessFromPreset(content, *d.preset);
  else if(d.layer)
    ok = Scenario::DropLayerInInterval::perform(
        content, score::IDocument::documentContext(content), macro, *d.layer);
  for(const auto& p : d.processes)
    if(auto proc = macro.createProcessInNewSlot(content, p.creation))
    {
      ok = true;
      if(p.setup)
        p.setup(*proc, dispatcher);
    }
  if(ok)
  {
    forwardOutlets(macro, content);
    macro.showRack(content);
  }
  return ok;
}
}
