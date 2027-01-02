#include "SceneHolder.hpp"

#include <LocalTree/ScriptableReference.hpp>

namespace Process
{
SceneHolder::~SceneHolder() = default;
SceneContent::~SceneContent() = default;
PatternHolder::~PatternHolder() = default;

void SceneContent::saveScene(JSONReader& r, const Id<Scene>&) const
{
  r.stream.StartObject();
  r.stream.EndObject();
}

score::Command* SceneContent::loadScene(const rapidjson::Value&, const Id<Scene>&) const
{
  return nullptr;
}

score::Command* SceneContent::clearScene(const Id<Scene>&) const
{
  return nullptr;
}

score::Command* SceneContent::changeLevel(const SceneLevelChange&) const
{
  return nullptr;
}

QObject* launchedHolder(const State::Address& a, const score::DocumentContext& ctx)
{
  QString member;
  QObject* object{};
  if(a.anchor)
  {
    object = a.anchor->resolve(ctx);
    member = a.anchor->member;
  }
  if(!object)
    object = LocalTree::publishedObject(a, ctx, member);
  if(member != QStringLiteral("scene/launch") || !dynamic_cast<SceneHolder*>(object))
    return nullptr;
  return object;
}
}
