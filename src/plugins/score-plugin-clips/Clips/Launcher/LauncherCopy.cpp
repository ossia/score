#include "LauncherCopy.hpp"

#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/PortFactory.hpp>
#include <Process/TimeValueSerialization.hpp>

#include <Clips/Commands/Edit.hpp>
#include <Clips/Launcher/LauncherModel.hpp>
#include <Clips/Launcher/Operations.hpp>
#include <Clips/Track/Copy.hpp>

#include <score/model/EntitySerialization.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <score/serialization/DataStreamVisitor.hpp>

#include <ossia/detail/algorithms.hpp>

#include <algorithm>

namespace Clips
{
std::vector<LauncherClip*> byId(const Launcher::Model& launcher)
{
  std::vector<LauncherClip*> res;
  res.reserve(launcher.clips.size());
  for(auto& clip : launcher.clips)
    res.push_back(&clip);
  std::ranges::sort(res, {}, [](const LauncherClip* c) { return c->id().val(); });
  return res;
}

void sortByCell(const Launcher::Model& launcher, std::vector<LauncherClip*>& clips)
{
  const Launcher::CellMap cells{launcher};
  const auto key = [&](const LauncherClip* c) {
    const auto i = cells.indexOf(c->id());
    return std::pair{i.row, i.lane};
  };
  std::ranges::sort(clips, {}, key);
}

namespace
{
void writeCells(
    JSONReader& r, const std::vector<LauncherClip*>& clips,
    const std::vector<Lane>& lanes, const Process::SceneSettings& scenes, auto&&... more)
{
  r.stream.StartObject();
  r.obj["Clips"] = clips;
  r.obj["Lanes"] = lanes;
  r.obj["Scenes"] = scenes;
  writeCopied(r, {clips.begin(), clips.end()});
  (more(), ...);
  r.stream.EndObject();
}

Process::SceneSettings scenesWith(const Launcher::Model& launcher, auto&& has)
{
  Process::SceneSettings scenes;
  for(const auto& row : launcher.rows())
    if(has(row))
      scenes.scenes.push_back({.id = row.scene, .name = row.name, .color = row.color});
  return scenes;
}
}

void copyCells(JSONReader& r, std::vector<LauncherClip*> clips)
{
  std::vector<Lane> lanes;
  Process::SceneSettings scenes;
  if(!clips.empty())
  {
    const auto& launcher = *safe_cast<const Launcher::Model*>(clips.front()->parent());
    sortByCell(launcher, clips);
    for(const auto& l : launcher.lanes())
      if(ossia::any_of(clips, [&](auto c) { return c->lane() == l.id; }))
        lanes.push_back(l);
    scenes = scenesWith(launcher, [&](const Launcher::Row& row) {
      return ossia::any_of(clips, [&](auto c) { return c->scene() == row.scene; });
    });
  }

  writeCells(r, clips, lanes, scenes);
}

void copyCellsOf(
    JSONReader& r, const Launcher::Model& launcher, const Id<Process::Scene>& scene)
{
  std::vector<LauncherClip*> clips;
  for(auto& c : launcher.clips)
    if(c.scene() == scene)
      clips.push_back(&c);
  sortByCell(launcher, clips);
  std::vector<Lane> lanes;
  for(const auto& l : launcher.lanes())
    if(ossia::contains(l.kept, scene)
       || ossia::any_of(clips, [&](auto c) { return c->lane() == l.id; }))
    {
      lanes.push_back(l);
      lanes.back().name = Launcher::laneName(launcher.lanes(), l);
      std::erase_if(lanes.back().kept, [&](const auto& k) { return k != scene; });
    }
  writeCells(r, clips, lanes, scenesWith(launcher, [&](const Launcher::Row& row) {
    return row.scene == scene;
  }));
}

void copyLane(JSONReader& r, const Launcher::Model& launcher, const Id<Lane>& id)
{
  const auto lane = launcher.lane(id);
  if(!lane)
    return;
  std::vector<LauncherClip*> clips;
  for(auto& c : launcher.clips)
    if(c.lane() == id)
      clips.push_back(&c);
  sortByCell(launcher, clips);
  const auto scenes = scenesWith(launcher, [&](const Launcher::Row& row) {
    return ossia::contains(lane->kept, row.scene)
           || ossia::any_of(clips, [&](auto c) { return c->scene() == row.scene; });
  });

  writeCells(r, clips, {*lane}, scenes, [&] {
    r.obj["LaneName"] = Launcher::laneName(launcher.lanes(), *lane);
    r.stream.Key("Ports");
    r.stream.StartObject();
    Process::readPorts(
        r, launcher.lanePorts().inletsOf(id), launcher.lanePorts().of(id));
    r.stream.EndObject();
    // For the same launcher only. Elsewhere, they tell what is not connected anymore.
    r.obj["Launcher"] = score::IDocument::unsafe_path(launcher);
    const auto cables = [&](const auto& ports) {
      std::vector<std::vector<Process::CableData>> res;
      for(const Process::Port* p : ports)
      {
        auto& of = res.emplace_back();
        for(const auto& c : p->cables())
          if(const auto cable = c.try_find(launcher.context()))
            of.push_back(cable->toCableData());
      }
      return res;
    };
    r.obj["InletCables"] = cables(launcher.lanePorts().inletsOf(id));
    r.obj["OutletCables"] = cables(launcher.lanePorts().of(id));
  });
}

bool isLaneCopy(const rapidjson::Value& copy)
{
  return isCopy(copy) && copy.HasMember("Ports") && copy.HasMember("Lanes")
         && copy["Lanes"].IsArray() && copy["Lanes"].Size() == 1;
}

std::vector<Id<LauncherClip>> loadCells(
    EditBuilder& edit, const Launcher::Model& launcher, const rapidjson::Value& copy,
    const CellOf& where, bool keepIds)
{
  std::vector<Id<LauncherClip>> res;
  if(!isCopy(copy))
    return res;

  const auto clips = copy["Clips"].GetArray();
  const auto paths = copy["Paths"].GetArray();
  res.reserve(clips.Size());
  for(rapidjson::SizeType i = 0; i < clips.Size(); i++)
  {
    ObjectPath from;
    from <<= JsonValue{paths[i]};
    const auto id = edit.load(launcher, clips[i], from, [&](LauncherClip& c) {
      if(!where)
        return;
      auto p = c.placement();
      std::tie(p.lane, p.scene) = where(i, {p.lane, p.scene});
      c.setPlacement(p);
    }, keepIds);
    Launcher::freeCell(edit, launcher, id);
    res.push_back(id);
  }
  edit.addCopied(copy);
  return res;
}
}
