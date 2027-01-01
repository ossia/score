#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>
#include <Scenario/Execution/ScenarioExecution.hpp>

#include <Clips/Launcher/LauncherModel.hpp>
#include <Engine/ApplicationPlugin.hpp>
#include <Execution/DocumentPlugin.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentContext.hpp>

#include <core/document/Document.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QDebug>

namespace Clips::Launcher
{
namespace
{
Scenario::ScenarioExecution* transport()
{
  const auto plug = score::GUIAppContext()
                        .findGuiApplicationPlugin<Scenario::ScenarioApplicationPlugin>();
  return plug ? &plug->execution() : nullptr;
}

void resume()
{
  if(const auto t = transport())
    t->resumeDocument();
}

//! The transport acts on the document shown
bool isShown(const Model& launcher)
{
  if(&launcher.context().document == score::GUIAppContext().documents.currentDocument())
    return true;
  qWarning() << "Clip launcher:" << launcher.metadata().getName()
             << "is not in the document shown, the one that plays";
  return false;
}

//! Not for a clip in toggle mode which this press turns off
bool starts(const Model& launcher, const Request& r)
{
  if(r.kind == Request::Start)
    return true;
  if(r.kind != Request::Press || !r.clip)
    return false;
  const auto it = launcher.clips.find(*r.clip);
  return it != launcher.clips.end()
         && (it->launch().mode != LaunchMode::Toggle
             || launcher.status(it->lane()).playing != it->id());
}

//! What is pending is taken by the launcher once it is executed.
void startDocument(const Model& launcher)
{
  const auto exec = launcher.context().findPlugin<Execution::DocumentPlugin>();
  if(!exec)
    return;
  QObject::connect(
      exec, &Execution::DocumentPlugin::finished, &launcher, &Model::forgetPending,
      Qt::UniqueConnection);
  if(exec->isPlaying())
    return resume();
  if(auto plug = score::GUIAppContext()
                     .findGuiApplicationPlugin<Engine::ApplicationPlugin>())
    plug->execution().request_play_global(true);
}
}

void launch(const Model& launcher, const Request& r)
{
  auto& model = const_cast<Model&>(launcher);
  if(launcher.executing())
  {
    const bool resumes = starts(launcher, r);
    model.requested(r);
    if(resumes)
      resume();
    return;
  }
  const bool asks = r.kind == Request::Press || r.kind == Request::Start;
  if(asks && !isShown(launcher))
    return;
  model.setPending(r);
  if(asks)
    startDocument(launcher);
}

//! Its clips start together, and what has none stops, as when the scene starts.
static void launchHere(
    const Model& launcher, const Id<Process::Scene>& scene, double quantization)
{
  auto& model = const_cast<Model&>(launcher);
  const bool runs = launcher.executing();
  if(!runs && !isShown(launcher))
    return;
  bool starts = false;
  for(const auto& lane : launcher.lanes())
  {
    if(lane.ignoresScenes)
      continue;
    Request r{.lane = lane.id, .quantization = quantization, .kind = Request::StopLane};
    if(const auto clip = launcher.at(lane.id, scene))
    {
      r = {.clip = clip->id(), .quantization = quantization, .kind = Request::Start};
      starts = true;
    }
    else if(!runs || ossia::contains(lane.kept, scene))
    {
      continue;
    }
    runs ? model.requested(r) : model.setPending(r);
  }
  if(starts && !runs)
    startDocument(launcher);
  else if(starts)
    resume();
}

void launchScene(const Model& launcher, const Id<Process::Scene>& scene)
{
  const auto src = Scenario::closestParentWithScenes(launcher);
  const int index = src ? src.settings->indexOf(scene) : -1;
  if(index < 0)
    return;
  if(!launcher.followsScenes())
    return launchHere(
        launcher, scene,
        Scenario::sceneQuantization(*src.interval, src.settings->scenes[index]));
  if(!src.interval->sceneStatus().running)
  {
    if(!isShown(launcher))
      return;
    const_cast<Model&>(launcher).setPending(scene);
    startDocument(launcher);
    return;
  }
  Process::SceneRequest r;
  r.scene = index;
  r.asker = Process::SceneAsker::Launcher;
  const_cast<Scenario::IntervalModel*>(src.interval)->sceneRequested(r);
  resume();
}
}
