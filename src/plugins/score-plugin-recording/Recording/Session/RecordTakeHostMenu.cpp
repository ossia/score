#include "RecordTakeHostMenu.hpp"
#include "RecordMenus.hpp"

#include <Process/Process.hpp>
#include <Process/ProcessContext.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <Recording/ApplicationPlugin.hpp>

#include <score/application/GUIApplicationContext.hpp>

#include <QMenu>

namespace Recording
{
void RecordTakeHostMenu::setupMenu(
    QMenu& menu, const Process::ProcessModel& host, TimeVal date,
    const std::optional<Selection>& selection, const Process::Context& ctx) const
{
  auto* plug = ctx.app.findGuiApplicationPlugin<Recording::ApplicationPlugin>();
  auto* box = Scenario::closestParentInterval(host.parent());
  if(!plug || !box)
    return;

  RecordMenuTarget target;
  target.box = const_cast<Scenario::IntervalModel*>(box);
  target.host = &host;
  target.point.date = date;
  target.dated = true;
  target.selection = selection;
  addRecordEntries(menu, *plug, ctx, target);
}

void RecordTakeHostMenu::setupIntervalMenu(
    QMenu& menu, const Scenario::IntervalModel& interval,
    const std::optional<Selection>& selection, const Process::Context& ctx) const
{
  auto* plug = ctx.app.findGuiApplicationPlugin<Recording::ApplicationPlugin>();
  if(!plug)
    return;
  RecordMenuTarget target;
  target.box = const_cast<Scenario::IntervalModel*>(&interval);
  target.selection = selection;
  addRecordEntries(menu, *plug, ctx, target);
}
}
