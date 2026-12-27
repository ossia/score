#include <Scenario/Application/Drops/DropPresetInInterval.hpp>
#include <Scenario/Application/Drops/DropLayerInInterval.hpp>
#include <Scenario/Application/Drops/DropPresetInScenario.hpp>
#include <Scenario/Application/Drops/PresetDrop.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Metadata/ChangeElementName.hpp>
#include <Scenario/Commands/Scenario/ScenarioPreset.hpp>
#include <Scenario/Process/Algorithms/Accessors.hpp>
#include <Scenario/Process/ScenarioModel.hpp>
#include <Scenario/Process/ScenarioPresenter.hpp>

#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/selection/SelectionDispatcher.hpp>

#include <QFile>
#include <QFileInfo>
#include <QPointer>
#include <QUrl>

namespace Scenario
{

DropPresetInScenario::DropPresetInScenario()
{
  m_acceptableSuffixes.push_back("scp");
}

bool DropPresetInScenario::drop(
    const ScenarioPresenter& pres, QPointF pos, const QMimeData& mime)
{
  if(isProcessesDrag(mime))
    return false;
  auto& procs = pres.context().context.app.interfaces<Process::ProcessFactoryList>();
  std::shared_ptr<Process::Preset> preset;

  if(mime.hasUrls())
  {
    const QString file = mime.urls()[0].toLocalFile();
    const QFileInfo info{file};
    // We do not want to catch every file
    if(info.suffix() != "scp" || !info.isReadable())
      return false;
    preset = Process::Preset::fromFile(procs, file);
  }
  else if(mime.hasFormat(score::mime::processpreset()))
  {
    preset = Process::Preset::fromJson(procs, mime.data(score::mime::processpreset()));
  }
  else
  {
    return false;
  }

  if(!preset)
    return true;

  if(preset->key.key == Metadata<ConcreteKey_k, Scenario::ProcessModel>::get())
  {
    const QPointer<const Scenario::ProcessModel> scenario{&pres.model()};
    const auto& ctx = pres.context().context;
    const auto what = chooseSameKindDrop(
        {SameKindDrop::NewBox, SameKindDrop::AddContent, SameKindDrop::ReplaceContent});
    if(!what || !scenario)
      return true;
    if(*what != SameKindDrop::NewBox)
    {
      using Scenario::Command::ScenarioPresetContent;
      if(auto cmd = Command::loadScenarioPreset(
             *scenario, *preset,
             *what == SameKindDrop::AddContent ? ScenarioPresetContent::Add
                                               : ScenarioPresetContent::Replace,
             ctx))
        CommandDispatcher<>{ctx.commandStack}.submit(cmd);
      return true;
    }
  }

  Scenario::Command::Macro m{
      new Scenario::Command::AddProcessInNewBoxMacro, pres.context().context};

  // Create a box.
  const Scenario::ProcessModel& scenar = pres.model();
  const Scenario::Point pt = pres.toScenarioPoint(pos);

  const TimeVal t = TimeVal::fromMsecs(5000);

  auto& interval = m.createBox(scenar, pt.date, pt.date + t, pt.y);

  // The box is always in the void, not after anything that would start it
  addStartOnPlayTrigger(m, Scenario::startTimeSync(interval, scenar));

  const auto process = m.loadProcessFromPreset(interval, *preset);
  m.showRack(interval);
  m.submit(new Scenario::Command::ChangeElementName{interval, preset->name});
  m.commit();
  if(process)
    score::SelectionDispatcher{pres.context().context.selectionStack}.select(*process);

  return true;
}

}
