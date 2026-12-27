#include <Process/Commands/Properties.hpp>
#include <Process/Dataflow/NodeItemGeometry.hpp>
#include <Process/ProcessMimeSerialization.hpp>
#include <Scenario/Application/Drops/DropProcessInInterval.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddLayerInNewSlot.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Interval/ResizeInterval.hpp>
#include <Scenario/Commands/Metadata/ChangeElementName.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioEditor.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/selection/SelectionDispatcher.hpp>

#include <QPointer>

namespace Scenario
{

class DropProcessInIntervalHelper
{
public:
  DropProcessInIntervalHelper(
      const Scenario::IntervalModel& interval, std::optional<TimeVal> maxdur)
      : m_context{score::IDocument::documentContext(interval)}
      , m_macro{new Command::AddProcessInNewBoxMacro, m_context}
      , m_itv{interval}
  {
    // If the interval has no processes and nothing after, we will resize it
    if(interval.processes.empty() && maxdur)
    {
      if(auto resizer = m_context.app.interfaces<Scenario::IntervalResizerList>().make(
             m_itv, *maxdur))
        m_macro.submit(resizer);
    }
  }

  template <typename F>
  Process::ProcessModel* addProcess(F&& fun)
  {
    return fun(m_macro, m_itv);
  }

  void commit()
  {
    m_macro.showRack(m_itv);
    m_macro.commit();
  }

  Scenario::Command::Macro& macro() { return m_macro; }

private:
  const score::DocumentContext& m_context;
  Scenario::Command::Macro m_macro;
  const Scenario::IntervalModel& m_itv;
};

bool DropProcessInInterval::canDrop(
    const score::DocumentContext& ctx, const IntervalModel& cst,
    const QMimeData& mime) const
{
  if(mime.hasFormat("score/object-item-model-index"))
  {
    const auto proc = score::unmarshall<Path<Process::ProcessModel>>(
                          mime.data("score/object-item-model-index"))
                          .try_find(ctx);
    return proc
           && (proc->parent() == &cst || !mime.hasFormat(score::mime::layerdata()));
  }
  return ctx.app.interfaces<Process::ProcessDropHandlerList>().canDrop(mime, ctx);
}

bool DropProcessInInterval::drop(
    const score::DocumentContext& ctx, const IntervalModel& cst, QPointF pos,
    const QMimeData& mime)
{
  if(mime.hasFormat("score/object-item-model-index"))
  {
    auto dat = score::unmarshall<Path<Process::ProcessModel>>(
        mime.data("score/object-item-model-index"));
    auto proc = dat.try_find(ctx);
    if(!proc)
      return false;
    // Into its own interval: shown in a slot of it. Into another one it moves,
    // which the layer drop does with what the drag also carries.
    if(proc->parent() == &cst)
    {
      CommandDispatcher<>{ctx.commandStack}.submit(
          new Scenario::Command::AddLayerInNewSlot{cst, proc->id()});
      return true;
    }
    if(mime.hasFormat(score::mime::layerdata()))
      return false;
    return true;
  }

  const auto& handlers = ctx.app.interfaces<Process::ProcessDropHandlerList>();

  // The menus run their own event loop: the interval can go away meanwhile
  const QPointer alive{&cst};
  bool cancelled{};
  auto res = handlers.getDrop(mime, ctx, Process::dropChooserMenu(ctx), &cancelled);
  if(!alive)
    return true;
  if(!res.empty())
  {
    auto t = handlers.getMaxDuration(res);
    DropProcessInIntervalHelper dropper(cst, t);

    score::Dispatcher_T disp{dropper.macro()};
    Selection dropped;
    for(const auto& proc : res)
    {
      auto p = dropper.addProcess(
          [&](Scenario::Command::Macro& m,
              const IntervalModel& itv) -> Process::ProcessModel* {
        // Dropped on the timeline: no position in the node view, the node goes
        // where new ones do
        const QPointF at = pos.isNull() ? newProcessPosition(itv) : pos;
        auto* const created = m.createProcessInNewSlot(itv, proc.creation, at);
        // There, or as close to it as the nodes already there allow
        if(created)
        {
          // It has no size before it is drawn
          const QRectF drawn = nodeRect(*created, ctx);
          const QSizeF size
              = nodeFootprint(*created).expandedTo({drawn.right(), drawn.bottom()});
          // The inputs and the outputs of a clip go out of its way
          std::vector<const Process::ProcessModel*> ignored{created};
          for(const auto& other : itv.processes)
            if(other.madeByParent())
              ignored.push_back(&other);
          m.setProperty<Process::ProcessModel::p_position>(
              *created, freeProcessPositionNear(
                            itv, at, size, ignored,
                            Process::NodeItemGeometry::TitleHeight));
        }
        return created;
          });
      if(p)
        dropped.append(*p);
      if(p && proc.setup)
      {
        proc.setup(*p, disp);
      }
    }

    dropper.commit();
    score::SelectionDispatcher{ctx.selectionStack}.select(dropped);
    return true;
  }
  // Cancelled in the chooser: the drop is over, no other handler asks again
  return cancelled;
}
}
