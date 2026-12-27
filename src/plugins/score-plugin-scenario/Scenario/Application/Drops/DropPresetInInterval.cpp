#include <Process/ProcessList.hpp>

#include <Scenario/Application/Drops/DropLayerInInterval.hpp>
#include <Scenario/Application/Drops/DropPresetInInterval.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ProcessCreation.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/tools/File.hpp>

#include <core/document/Document.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/thread.hpp>

#include <QApplication>
#include <QFile>
#include <QFileInfo>
#include <QUrl>

#include <array>

namespace Scenario
{
static Process::ProcessModel* loadPreset(
    const IntervalModel& interval, Scenario::Command::Macro& m,
    const Process::Preset& preset, QPointF pos)
{
  // A drop elsewhere than in the node view has no position: the node stays
  // around the one it was given.
  auto proc = m.loadProcessFromPreset(interval, preset, pos);
  if(proc)
    placeNodesNear(
        m, interval, pos.isNull() ? proc->position() : pos,
        std::array<const Process::ProcessModel*, 1>{proc});

  // Finally we show the newly created rack
  m.showRack(interval);
  return proc;
}

Process::ProcessModel* DropPresetInInterval::perform(
    const IntervalModel& interval, const score::DocumentContext& ctx,
    Scenario::Command::Macro& m, const QByteArray& presetData, QPointF pos)
{
  auto& procs = ctx.app.interfaces<Process::ProcessFactoryList>();
  if(auto preset = Process::Preset::fromJson(procs, presetData))
  {
    return loadPreset(interval, m, *preset, pos);
  }
  return nullptr;
}

bool DropPresetInInterval::canDrop(
    const score::DocumentContext&, const IntervalModel&,
    const QMimeData& mime) const
{
  if(isProcessesDrag(mime))
    return false;
  return mime.hasFormat(score::mime::processpreset())
         || ossia::any_of(mime.urls(), [](const QUrl& u) {
    return QFileInfo{u.toLocalFile()}.suffix() == "scp";
  });
}

bool DropPresetInInterval::drop(
    const score::DocumentContext& ctx, const IntervalModel& interval, QPointF pos,
    const QMimeData& mime)
{
  if(isProcessesDrag(mime))
    return false;
  if(mime.hasFormat(score::mime::processpreset()))
  {
    Scenario::Command::Macro m{new Scenario::Command::DropProcessInIntervalMacro, ctx};

    const auto json = mime.data(score::mime::processpreset());
    const auto process = perform(interval, ctx, m, json, pos);
    m.commit();
    if(process)
      score::SelectionDispatcher{ctx.selectionStack}.select(*process);
    return true;
  }
  else if(mime.hasUrls())
  {
    Scenario::Command::Macro m{new Scenario::Command::DropProcessInIntervalMacro, ctx};
    auto& procs = ctx.app.interfaces<Process::ProcessFactoryList>();
    bool ok = false;
    Selection dropped;
    for(const QUrl& u : mime.urls())
    {
      const QString path = u.toLocalFile();
      if(QFileInfo{path}.suffix() != "scp")
        continue;
      if(auto preset = Process::Preset::fromFile(procs, path))
      {
        ok = true;
        if(const auto process = loadPreset(interval, m, *preset, pos))
          dropped.append(*process);
      }
    }

    if(ok)
    {
      m.commit();
      score::SelectionDispatcher{ctx.selectionStack}.select(dropped);
      return true;
    }
  }

  return false;
}

}
