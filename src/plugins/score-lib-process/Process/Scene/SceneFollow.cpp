#include "SceneFollow.hpp"

#include <State/ValueSerialization.hpp>

#include <Process/Dataflow/Port.hpp>

#include <score/model/path/PathSerialization.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/network/domain/domain.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <algorithm>

SCORE_SERALIZE_DATASTREAM_DEFINE(Process::SceneFollow)

namespace Process
{
bool SceneFollow::isFor(
    const ObjectPath& interval, const SceneSettings& scenes) const noexcept
{
  // The root interval has the same path in every document
  return owner == interval && ossia::all_of(names, [&](const auto& n) {
    const auto s = scenes.find(n.first);
    return s ? s->name == n.second : !scenes.find(n.second);
  });
}

void SceneFollow::setScenes(const ObjectPath& interval, const SceneSettings& scenes)
{
  owner = interval;
  names.clear();
  names.reserve(scenes.scenes.size());
  for(const auto& s : scenes.scenes)
    names.emplace_back(s.id, s.name);
}

bool SceneFollow::plays(const Id<StepPattern>& pattern) const noexcept
{
  return pattern != Id<StepPattern>{}
         && (otherwisePattern == pattern || ossia::any_of(patterns, [&](const auto& p) {
    return p.second == pattern;
  }));
}

SceneFollow
matchFollow(const SceneFollow& f, const ObjectPath& interval, const SceneSettings& scenes)
{
  if(!f.hasTable() || f.isFor(interval, scenes))
    return f;

  SceneSettings from;
  from.scenes.reserve(f.names.size());
  for(const auto& [id, name] : f.names)
    from.scenes.push_back({id, name, {}, {}});

  SceneFollow res;
  res.otherwise = f.otherwise;
  res.otherwisePattern = f.otherwisePattern;
  res.automatic = f.automatic;
  res.enabled = f.enabled;
  for(const auto& [a, b] : matchScenes(from, scenes))
  {
    if(auto it = f.values.find(a); it != f.values.end())
      res.values.insert({b, it->second});
    if(auto it = f.patterns.find(a); it != f.patterns.end())
      res.patterns.insert({b, it->second});
  }
  res.setScenes(interval, scenes);
  return res;
}

//! For each scene, which of what an inlet offers goes with it: by name if some
//! have the same, else in order. -1: none
static std::vector<int> matchOffered(
    const SceneSettings& scenes,
    const std::vector<std::pair<QString, ossia::value>>& offered)
{
  const auto named = [&](const Scene& s) {
    const auto it = ossia::find_if(offered, [&](const auto& v) {
      return v.first.compare(s.name, Qt::CaseInsensitive) == 0;
    });
    return it != offered.end() ? int(it - offered.begin()) : -1;
  };
  std::vector<int> res;
  res.reserve(scenes.scenes.size());
  for(const auto& s : scenes.scenes)
    res.push_back(named(s));
  if(ossia::none_of(res, [](int i) { return i >= 0; }))
    for(int i = 0; i < std::ssize(res); i++)
      res[i] = std::min(i, int(offered.size()) - 1);
  return res;
}

SceneFollow
makeFollow(const Inlet& inlet, const ObjectPath& interval, const SceneSettings& scenes)
{
  SceneFollow res;
  res.setScenes(interval, scenes);

  auto control = qobject_cast<const ControlInlet*>(&inlet);
  const ossia::value current = control ? control->value() : ossia::value{0.f};
  auto offered = control ? control->namedValues()
                         : std::vector<std::pair<QString, ossia::value>>{};
  ossia::remove_erase_if(
      offered, [](const auto& v) { return !canFollowScenes(v.second); });

  if(!offered.empty())
  {
    const auto matched = matchOffered(scenes, offered);
    for(std::size_t i = 0; i < matched.size(); i++)
      if(matched[i] >= 0)
        res.values.insert({scenes.scenes[i].id, offered[matched[i]].second});
    return res;
  }

  // An integer in a range, e.g. the index of a pattern
  std::optional<std::pair<int, int>> range;
  if(control && current.get_type() == ossia::val_type::INT)
  {
    const auto min = ossia::get_min(control->domain().get());
    const auto max = ossia::get_max(control->domain().get());
    if(min.valid() && max.valid())
      range.emplace(ossia::convert<int>(min), ossia::convert<int>(max));
  }

  for(int i = 0; i < std::ssize(scenes.scenes); i++)
  {
    const auto& s = scenes.scenes[i];
    if(range)
      res.values.insert({s.id, std::min(range->first + i, range->second)});
    else
      res.values.insert({s.id, current});
  }
  return res;
}

static int
patternIndex(const std::vector<PatternRef>& patterns, const Id<StepPattern>& id) noexcept
{
  const auto it
      = ossia::find_if(patterns, [&](const PatternRef& p) { return p.id == id; });
  return it != patterns.end() ? int(it - patterns.begin()) : -1;
}

SceneFollow resolveFollow(
    const Inlet& inlet, const SceneFollow& f, const ObjectPath& interval,
    const SceneSettings& scenes)
{
  auto res = matchFollow(f, interval, scenes);
  if(std::exchange(res.automatic, false))
  {
    auto made = makeFollow(inlet, interval, scenes);
    res.values = std::move(made.values);
    res.otherwise.reset();
    res.otherwisePattern = Id<StepPattern>{};
    res.owner = std::move(made.owner);
    res.names = std::move(made.names);
  }

  const auto control = qobject_cast<const ControlInlet*>(&inlet);
  const auto patterns = control ? control->patterns() : std::vector<PatternRef>{};
  const auto held = std::exchange(res.patterns, SceneFollow::Patterns{});
  bool gone = false;
  for(const auto& [scene, id] : held)
  {
    if(const int i = patternIndex(patterns, id); i >= 0)
    {
      res.values.insert_or_assign(scene, ossia::value{i});
    }
    else
    {
      res.values.erase(scene);
      gone = true;
    }
  }
  if(const int i = patternIndex(patterns, std::exchange(res.otherwisePattern, Id<StepPattern>{}));
     i >= 0)
    res.otherwise = ossia::value{i};

  // The other scenes have a value but not the one whose pattern is gone
  if(gone && res.otherwise)
  {
    for(const auto& s : scenes.scenes)
      if(!held.contains(s.id))
        res.values.insert({s.id, *res.otherwise});
    res.otherwise.reset();
  }
  return res;
}

void holdPatterns(SceneFollow& f, const std::vector<PatternRef>& patterns)
{
  if(patterns.empty() || f.automatic)
    return;
  const auto held = [&](const ossia::value& v) -> const PatternRef* {
    const int i = ossia::convert<int>(v);
    return ossia::valid_index(i, patterns) ? &patterns[i] : nullptr;
  };
  for(auto it = f.values.begin(); it != f.values.end();)
  {
    if(const auto p = held(it->second))
    {
      f.patterns.insert_or_assign(it->first, p->id);
      it = f.values.erase(it);
    }
    else
    {
      ++it;
    }
  }
  if(const auto p = f.otherwise ? held(*f.otherwise) : nullptr)
  {
    f.otherwisePattern = p->id;
    f.otherwise.reset();
  }
}

std::optional<SceneFollow> followPatterns(
    const SceneFollow& f, const std::vector<PatternRef>& before,
    const std::vector<PatternRef>& after, const ObjectPath& interval,
    const SceneSettings& scenes)
{
  const auto same = [](const PatternRef& a, const PatternRef& b) { return a.id == b.id; };
  if(before.empty() || after.empty()
     || (before.size() <= after.size()
         && std::equal(before.begin(), before.end(), after.begin(), same)))
    return {};

  if(!f.automatic)
  {
    auto res = f;
    holdPatterns(res, before);
    return res == f ? std::optional<SceneFollow>{} : std::move(res);
  }

  auto res = matchFollow(f, interval, scenes);
  const auto now = matchOffered(scenes, StepGridInlets::patternNames(before));
  const auto next = matchOffered(scenes, StepGridInlets::patternNames(after));
  bool moved = false;
  for(std::size_t i = 0; i < scenes.scenes.size(); i++)
  {
    const auto id = now[i] >= 0 ? before[now[i]].id : Id<StepPattern>{};
    if(res.patterns.insert({scenes.scenes[i].id, id}).second)
      moved |= id != (next[i] >= 0 ? after[next[i]].id : Id<StepPattern>{});
  }
  if(!moved)
    return {};
  res.setScenes(interval, scenes);
  return res;
}

SceneFollow automaticFollow()
{
  SceneFollow res;
  res.automatic = true;
  return res;
}

bool canFollowScenes(const ossia::value& v) noexcept
{
  return v.valid();
}

bool canFollowScenes(const Inlet& inlet) noexcept
{
  if(auto c = qobject_cast<const ControlInlet*>(&inlet))
    return !c->changesPorts && canFollowScenes(c->value());
  return qobject_cast<const ValueInlet*>(&inlet);
}
}

template <>
SCORE_LIB_PROCESS_EXPORT void DataStreamReader::read(const Process::SceneFollow& f)
{
  m_stream << int32_t(f.values.size());
  for(const auto& [id, v] : f.values)
    m_stream << id << v;
  m_stream << int32_t(f.patterns.size());
  for(const auto& [id, pattern] : f.patterns)
    m_stream << id << pattern;
  m_stream << f.otherwisePattern << f.otherwise << f.owner << int32_t(f.names.size());
  for(const auto& [id, name] : f.names)
    m_stream << id << name;
  m_stream << f.automatic << f.enabled;
  insertDelimiter();
}

template <>
SCORE_LIB_PROCESS_EXPORT void DataStreamWriter::write(Process::SceneFollow& f)
{
  int32_t n{};
  m_stream >> n;
  for(int32_t i = 0; i < n; i++)
  {
    Id<Process::Scene> id;
    ossia::value v;
    m_stream >> id >> v;
    f.values.insert({id, std::move(v)});
  }
  m_stream >> n;
  for(int32_t i = 0; i < n; i++)
  {
    Id<Process::Scene> id;
    Id<Process::StepPattern> pattern;
    m_stream >> id >> pattern;
    f.patterns.insert({id, pattern});
  }
  m_stream >> f.otherwisePattern >> f.otherwise >> f.owner >> n;
  for(int32_t i = 0; i < n; i++)
  {
    auto& [id, name] = f.names.emplace_back();
    m_stream >> id >> name;
  }
  m_stream >> f.automatic >> f.enabled;
  checkDelimiter();
}

template <>
SCORE_LIB_PROCESS_EXPORT void JSONReader::read(const Process::SceneFollow& f)
{
  stream.StartObject();
  if(!f.enabled)
    obj["Enabled"] = false;
  if(f.automatic)
    obj["Automatic"] = true;
  if(!f.hasTable())
  {
    stream.EndObject();
    return;
  }
  obj["Owner"] = f.owner;
  stream.Key("Scenes");
  stream.StartArray();
  for(const auto& [id, name] : f.names)
  {
    stream.StartObject();
    obj["id"] = id.val();
    obj["Name"] = name;
    if(auto it = f.values.find(id); it != f.values.end())
      obj["Value"] = it->second;
    if(auto it = f.patterns.find(id); it != f.patterns.end())
      obj["Pattern"] = it->second.val();
    stream.EndObject();
  }
  stream.EndArray();
  if(f.otherwise)
    obj["Otherwise"] = *f.otherwise;
  if(f.otherwisePattern != Id<Process::StepPattern>{})
    obj["OtherwisePattern"] = f.otherwisePattern.val();
  stream.EndObject();
}

template <>
SCORE_LIB_PROCESS_EXPORT void JSONWriter::write(Process::SceneFollow& f)
{
  if(auto it = obj.tryGet("Enabled"))
    f.enabled = it->toBool();
  if(auto it = obj.tryGet("Automatic"))
    f.automatic = it->toBool();
  if(auto it = obj.tryGet("Owner"))
    f.owner <<= *it;
  if(auto it = obj.tryGet("Scenes"))
  {
    for(const auto& elt : it->toArray())
    {
      const JsonValue s{elt};
      const Id<Process::Scene> id{s["id"].toInt()};
      f.names.emplace_back(id, s["Name"].toString());
      if(auto v = elt.FindMember("Value"); v != elt.MemberEnd())
      {
        ossia::value value;
        value <<= JsonValue{v->value};
        if(Process::canFollowScenes(value))
          f.values.insert({id, std::move(value)});
      }
      if(auto v = elt.FindMember("Pattern"); v != elt.MemberEnd() && v->value.IsInt())
        f.patterns.insert({id, Id<Process::StepPattern>{v->value.GetInt()}});
    }
  }
  if(auto it = obj.tryGet("OtherwisePattern"))
    f.otherwisePattern = Id<Process::StepPattern>{it->toInt()};
  if(auto it = obj.tryGet("Otherwise"))
  {
    ossia::value value;
    value <<= *it;
    if(Process::canFollowScenes(value))
      f.otherwise = std::move(value);
  }
}
