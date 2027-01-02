#include "SceneModel.hpp"

#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Scenario::SceneModel)

namespace Scenario
{
SceneModel::SceneModel(const Id<SceneModel>& id, IntervalModel& interval)
    : IdentifiedObject{id, QStringLiteral("SceneModel"), &interval}
{
}

SceneModel::~SceneModel()
{
  processes.clear();
}

const IntervalModel& SceneModel::interval() const noexcept
{
  return *static_cast<const IntervalModel*>(parent());
}

const Process::Scene* SceneModel::settings() const noexcept
{
  const auto s = interval().sceneSettings();
  return s ? s->find(scene()) : nullptr;
}
}
