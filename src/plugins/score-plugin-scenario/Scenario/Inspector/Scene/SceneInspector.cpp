#include "SceneInspector.hpp"

#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/SceneModel.hpp>
#include <Scenario/Inspector/Scene/ScenesWidget.hpp>

#include <Inspector/InspectorWidgetBase.hpp>

#include <score/document/DocumentContext.hpp>
#include <score/selection/SelectionDispatcher.hpp>

namespace Scenario
{
void selectScene(const IntervalModel& interval, const Id<Process::Scene>& scene)
{
  if(const auto model = interval.sceneModel(scene))
    score::SelectionDispatcher{interval.context().selectionStack}.select(*model);
}

QWidget* makeSceneInspector(
    const IdentifiedObjectAbstract& object, const IntervalModel& interval,
    const Id<Process::Scene>& scene, const score::DocumentContext& ctx, QWidget* parent)
{
  auto w = new Inspector::InspectorWidgetBase{object, ctx, parent, QObject::tr("Scene")};
  w->setObjectName(QStringLiteral("SceneInspector"));
  w->updateAreaLayout({new ScenesWidget{interval, scene, ctx, w}});
  return w;
}

QWidget* SceneInspectorFactory::make(
    const InspectedObjects& objects, const score::DocumentContext& ctx,
    QWidget* parent) const
{
  const auto scene = qobject_cast<const SceneModel*>(objects.first());
  return scene && scene->settings()
             ? makeSceneInspector(*scene, scene->interval(), scene->scene(), ctx, parent)
             : nullptr;
}

bool SceneInspectorFactory::matches(const InspectedObjects& objects) const
{
  return objects.size() == 1 && qobject_cast<const SceneModel*>(objects.first());
}
}
