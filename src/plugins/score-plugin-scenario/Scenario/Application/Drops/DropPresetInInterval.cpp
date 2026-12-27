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
static void loadPreset(
    const IntervalModel& interval, Scenario::Command::Macro& m,
    const Process::Preset& preset, QPointF pos)
{
  // A drop elsewhere than in the node view has no position: the node stays
  // around the one it was given.
  const Process::ProcessModel* proc = m.loadProcessFromPreset(interval, preset, pos);
  if(proc)
    placeNodesNear(
        m, interval, pos.isNull() ? proc->position() : pos, std::array{proc});

  // Finally we show the newly created rack
  m.showRack(interval);
}

void DropPresetInInterval::perform(
    const IntervalModel& interval, const score::DocumentContext& ctx,
    Scenario::Command::Macro& m, const QByteArray& presetData, QPointF pos)
{
  auto& procs = ctx.app.interfaces<Process::ProcessFactoryList>();
  if(auto preset = Process::Preset::fromJson(procs, presetData))
  {
    loadPreset(interval, m, *preset, pos);
  }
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
    perform(interval, ctx, m, json, pos);
    m.commit();
    return true;
  }
  else if(mime.hasUrls())
  {
    Scenario::Command::Macro m{new Scenario::Command::DropProcessInIntervalMacro, ctx};
    auto& procs = ctx.app.interfaces<Process::ProcessFactoryList>();
    bool ok = false;
    for(const QUrl& u : mime.urls())
    {
      const QString path = u.toLocalFile();
      if(QFileInfo{path}.suffix() != "scp")
        continue;
      if(auto preset = Process::Preset::fromFile(procs, path))
      {
        ok = true;
        loadPreset(interval, m, *preset, pos);
      }
    }

    if(ok)
    {
      m.commit();
      return true;
    }
  }

  return false;
}

}
