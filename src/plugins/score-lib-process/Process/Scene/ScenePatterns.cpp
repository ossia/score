#include "ScenePatterns.hpp"

#include <Process/Dataflow/Port.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <algorithm>

namespace Process
{
bool choosesPattern(const Inlet& inlet) noexcept
{
  const auto control = qobject_cast<const ControlInlet*>(&inlet);
  return control && !control->patterns().empty();
}

bool isPatternSet(const Inlet& inlet) noexcept
{
  return choosesPattern(inlet)
         && (!inlet.cables().empty() || inlet.address().isSet());
}

namespace
{
//! The patterns by scene, while they are edited
struct ScenePatterns
{
  static constexpr int none = -1;

  std::vector<PatternRef> before;
  std::vector<PatternsEdit::Item> items;
  //! In the items
  std::vector<std::pair<Id<Scene>, int>> played;
  //! In the items too: those of the scenes that are not there
  std::vector<std::pair<QString, int>> away;
  int current{};
  int32_t lastId{};

  ScenePatterns(const ControlInlet& inlet, int cur)
      : before{inlet.patterns()}
      , current{std::clamp(cur, 0, std::max(int(before.size()) - 1, 0))}
  {
    items.reserve(before.size() + 1);
    for(int i = 0; const auto& p : before)
    {
      items.push_back({i++, p.id});
      lastId = std::max(lastId, p.id.val());
    }
    if(const auto follow = inlet.savedSceneFollow())
    {
      lastId = std::max(lastId, follow->otherwisePattern.val());
      for(const auto& [scene, id] : follow->patterns)
        lastId = std::max(lastId, id.val());
    }
  }

  void resolve(
      const Inlet& inlet, const SceneFollow& follow, const ObjectPath& interval,
      const SceneSettings& scenes)
  {
    const auto table = resolveFollow(inlet, follow, interval, scenes);
    played.reserve(scenes.scenes.size() + 1);
    for(const auto& s : scenes.scenes)
    {
      const auto it = table.values.find(s.id);
      const auto v = it != table.values.end() ? &it->second
                     : table.otherwise        ? &*table.otherwise
                                              : nullptr;
      const int n = v ? ossia::convert<int>(*v) : none;
      played.emplace_back(s.id, ossia::valid_index(n, items) ? n : none);
    }

    for(const auto& [id, name] : follow.names)
    {
      if(scenes.find(name))
        continue;
      if(const auto it = follow.patterns.find(id); it != follow.patterns.end())
        if(const int item = find(it->second); item != none)
          away.emplace_back(name, item);
    }
  }

  int find(const Id<StepPattern>& id) const noexcept
  {
    const auto it = ossia::find_if(items, [&](const auto& item) { return item.id == id; });
    return it != items.end() ? int(it - items.begin()) : none;
  }

  //! By the names, from some scenes to others
  void changeScenes(const SceneSettings& from, const SceneSettings& to)
  {
    for(const auto& s : from.scenes)
      if(const int item = of(s.id); item != none && !to.find(s.name))
        away.emplace_back(s.name, item);
    std::vector<std::pair<Id<Scene>, int>> next;
    next.reserve(to.scenes.size());
    for(const auto& [a, b] : matchScenes(from, to))
      if(has(a))
        next.emplace_back(b, of(a));
    played = std::move(next);
  }

  //! Each scene has a pattern: what was for its name, or a copy
  void complete(
      const SceneSettings& scenes, const ossia::flat_map<Id<Scene>, Id<Scene>>& copies)
  {
    for(int i = 0; i < std::ssize(scenes.scenes); i++)
    {
      const auto& scene = scenes.scenes[i];
      const auto& id = scene.id;
      const auto back
          = ossia::find_if(away, [&](const auto& p) { return p.first == scene.name; });
      if(back != away.end())
      {
        if(of(id) == none)
          set(id, back->second);
        away.erase(back);
      }
      if(has(id))
        continue;
      const auto copied = copies.find(id);
      int from = copied != copies.end()     ? of(copied->second)
                 : i > 0                    ? of(scenes.scenes[i - 1].id)
                 : scenes.scenes.size() > 1 ? of(scenes.scenes[1].id)
                                            : none;
      if(from == none)
        from = current;
      set(id, copy(from));
    }
  }

  int of(const Id<Scene>& scene) const noexcept
  {
    const auto it = ossia::find_if(played, [&](auto& p) { return p.first == scene; });
    return it != played.end() ? it->second : none;
  }
  //! The scenes that are not in the table, even by their name
  void forgetOthers(
      const SceneFollow& follow, const ObjectPath& interval, const SceneSettings& scenes)
  {
    const auto known = matchFollow(follow, interval, scenes);
    ossia::remove_erase_if(played, [&](const auto& p) {
      return !known.patterns.contains(p.first) && !known.values.contains(p.first);
    });
  }
  bool has(const Id<Scene>& scene) const noexcept
  {
    return ossia::any_of(played, [&](auto& p) { return p.first == scene; });
  }
  void set(const Id<Scene>& scene, int item)
  {
    const auto it = ossia::find_if(played, [&](auto& p) { return p.first == scene; });
    if(it != played.end())
      it->second = item;
    else
      played.emplace_back(scene, item);
  }
  bool isPlayed(int item) const noexcept
  {
    const auto is = [&](const auto& p) { return p.second == item; };
    return ossia::any_of(played, is) || ossia::any_of(away, is);
  }

  //! Without room for one more, the same
  int copy(int item)
  {
    if(std::ssize(items) >= StepGridInlets::maxPatterns)
      return item;
    items.push_back({items[item].from, Id<StepPattern>{++lastId}});
    return int(items.size()) - 1;
  }

  void erase(int item)
  {
    if(item == none || items.size() < 2 || isPlayed(item))
      return;
    items.erase(items.begin() + item);
    for(auto& p : played)
      if(p.second > item)
        p.second--;
    for(auto& p : away)
      if(p.second > item)
        p.second--;
    if(current > item || current == std::ssize(items))
      current--;
  }

  void remove(const Id<Scene>& scene)
  {
    const auto it = ossia::find_if(played, [&](auto& p) { return p.first == scene; });
    if(it == played.end())
      return;
    const int item = it->second;
    played.erase(it);
    erase(item);
  }

  //! Those of the scenes first
  void sort(const SceneSettings& scenes)
  {
    std::vector<int> order;
    order.reserve(items.size());
    const auto add = [&](int i) {
      if(i != none && !ossia::contains(order, i))
        order.push_back(i);
    };
    for(const auto& s : scenes.scenes)
      add(of(s.id));
    for(int i = 0; i < std::ssize(items); i++)
      add(i);
    const auto at
        = [&](int i) { return i == none ? none : int(ossia::find(order, i) - order.begin()); };
    std::vector<PatternsEdit::Item> sorted;
    sorted.reserve(items.size());
    for(int i : order)
      sorted.push_back(items[i]);
    items = std::move(sorted);
    current = at(current);
    for(auto& p : played)
      p.second = at(p.second);
    for(auto& p : away)
      p.second = at(p.second);
  }

  SceneFollow follow(const ObjectPath& interval, const SceneSettings& scenes) const
  {
    auto res = automaticFollow();
    for(const auto& s : scenes.scenes)
      if(const int i = of(s.id); i != none)
        res.patterns.insert({s.id, items[i].id});
      else
        res.patterns.insert({s.id, Id<StepPattern>{}});
    res.setScenes(interval, scenes);
    for(int32_t id = SceneSettings::firstUnknown; const auto& [name, item] : away)
    {
      if(scenes.find(name))
        continue;
      res.patterns.insert({Id<Scene>{id}, items[item].id});
      res.names.emplace_back(Id<Scene>{id++}, name);
    }
    return res;
  }

  PatternsEdit result(std::optional<SceneFollow> f) const
  {
    return {.items = items, .current = current, .follow = std::move(f)};
  }

  bool changes(int cur) const noexcept
  {
    if(items.size() != before.size() || current != cur)
      return true;
    for(int i = 0; i < std::ssize(items); i++)
      if(items[i] != PatternsEdit::Item{i, before[i].id})
        return true;
    return false;
  }
};
}

std::optional<PatternsEdit>
editPatterns(const ControlInlet& inlet, int current, const SceneChange& change)
{
  const auto saved = inlet.savedSceneFollow();
  const auto& before = change.before;
  const auto& after = change.after;
  if(!saved || !saved->enabled || (before.scenes.empty() && after.scenes.empty()))
    return {};
  // What sets the inlet chooses by number: none goes, nor to another place
  const bool set = isPatternSet(inlet);

  ScenePatterns p{inlet, current};
  if(p.items.empty())
    return {};
  if(after.scenes.empty())
  {
    p.resolve(inlet, *saved, change.interval, before);
    if(!set)
      p.sort(before);
    return p.result(automaticFollow());
  }

  if(before.scenes.empty() && !saved->hasTable())
  {
    // They were not made for scenes: the user says when they are
    if(p.items.size() > 1)
    {
      auto off = *saved;
      off.enabled = false;
      return p.result(std::move(off));
    }
    p.played.emplace_back(after.scenes.front().id, 0);
  }
  else
  {
    p.resolve(
        inlet, *saved, change.interval, before.scenes.empty() ? after : before);
    if(before.scenes.empty())
      p.forgetOthers(*saved, change.interval, after);
  }

  p.complete(after, change.copies);
  if(!set)
    for(const auto& s : before.scenes)
      if(!after.find(s.id))
        p.remove(s.id);

  auto follow = p.follow(change.interval, after);
  if(!p.changes(current) && follow == *saved)
    return {};
  return p.result(std::move(follow));
}

std::optional<PatternsEdit>
changeLevel(const ControlInlet& inlet, int current, const SceneLevelChange& change)
{
  const auto saved = inlet.savedSceneFollow();
  const auto& [before, from, after, to] = change;
  if(!saved || !saved->enabled || (from.scenes.empty() && to.scenes.empty()))
    return {};
  if(from.scenes.empty() && !saved->hasTable())
    return editPatterns(inlet, current, {after, from, to, {}});

  ScenePatterns p{inlet, current};
  if(p.items.empty())
    return {};
  const auto result = [&](SceneFollow follow) -> std::optional<PatternsEdit> {
    if(!p.changes(current) && follow == *saved)
      return {};
    return p.result(std::move(follow));
  };
  if(to.scenes.empty())
  {
    p.resolve(inlet, *saved, before, from);
    return result(p.follow(before, from));
  }

  if(from.scenes.empty())
  {
    p.resolve(inlet, *saved, after, to);
    p.forgetOthers(*saved, after, to);
  }
  else
  {
    p.resolve(inlet, *saved, before, from);
    p.changeScenes(from, to);
  }
  p.complete(to, {});
  return result(p.follow(after, to));
}

PatternsEdit followScenes(
    const ControlInlet& inlet, int current, const ObjectPath& interval,
    const SceneSettings& scenes)
{
  ScenePatterns p{inlet, current};
  const auto saved = inlet.savedSceneFollow();
  const auto f = saved ? *saved : automaticFollow();
  if(f.hasTable())
    p.resolve(inlet, f, interval, scenes);
  for(int i = 0, last = int(p.items.size()) - 1; const auto& s : scenes.scenes)
  {
    if(p.of(s.id) == ScenePatterns::none && last >= 0)
      p.set(s.id, i <= last && !p.isPlayed(i) ? i : p.copy(last));
    i++;
  }
  return p.result(p.follow(interval, scenes));
}

PatternsEdit leaveScenes(
    const ControlInlet& inlet, int current, const ObjectPath& interval,
    const SceneSettings& scenes)
{
  ScenePatterns p{inlet, current};
  const auto saved = inlet.savedSceneFollow();
  const auto f = saved ? *saved : automaticFollow();
  p.resolve(inlet, f, interval, scenes);
  p.sort(scenes);
  auto res = p.follow(interval, scenes);
  res.enabled = false;
  return p.result(std::move(res));
}

std::optional<PatternsEdit> sharePattern(
    const ControlInlet& inlet, int current, const ObjectPath& interval,
    const SceneSettings& scenes, const Id<Scene>& scene, int pattern)
{
  const auto saved = inlet.savedSceneFollow();
  if(!saved)
    return {};
  ScenePatterns p{inlet, current};
  p.resolve(inlet, *saved, interval, scenes);
  const int old = p.of(scene);
  if(!ossia::valid_index(pattern, p.items) || pattern == old || !scenes.find(scene))
    return {};
  p.set(scene, pattern);
  p.erase(old);
  return p.result(p.follow(interval, scenes));
}

std::optional<PatternsEdit> separatePattern(
    const ControlInlet& inlet, int current, const ObjectPath& interval,
    const SceneSettings& scenes, const Id<Scene>& scene)
{
  const auto saved = inlet.savedSceneFollow();
  if(!saved)
    return {};
  ScenePatterns p{inlet, current};
  p.resolve(inlet, *saved, interval, scenes);
  const int item = p.of(scene);
  if(item == ScenePatterns::none
     || ossia::count_if(p.played, [&](auto& e) { return e.second == item; }) < 2)
    return {};
  const int copy = p.copy(item);
  if(copy == item)
    return {};
  p.set(scene, copy);
  return p.result(p.follow(interval, scenes));
}
}
