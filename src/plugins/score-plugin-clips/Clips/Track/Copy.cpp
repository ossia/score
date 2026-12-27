#include "Copy.hpp"

#include <Process/Dataflow/CableCopy.hpp>
#include <Process/Style/ScenarioStyle.hpp>
#include <Process/Style/Volume.hpp>
#include <Process/TimeValueSerialization.hpp>

#include <Clips/Commands/Edit.hpp>
#include <Clips/Track/TrackModel.hpp>

#include <Scenario/Commands/SameContent.hpp>

#include <Dataflow/Commands/CableHelpers.hpp>

#include <score/document/DocumentInterface.hpp>
#include <score/model/EntitySerialization.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <score/serialization/DataStreamVisitor.hpp>

#include <core/document/Document.hpp>

#include <ossia/detail/algorithms.hpp>

#include <algorithm>

SCORE_SERALIZE_DATASTREAM_DEFINE(Clips::Lane)

template <>
void DataStreamReader::read(const Clips::Lane& l)
{
  m_stream << l.id << l.name << l.color << l.gain << l.kept << l.track
           << l.ignoresScenes;
}

template <>
void DataStreamWriter::write(Clips::Lane& l)
{
  m_stream >> l.id >> l.name >> l.color >> l.gain >> l.kept >> l.track
      >> l.ignoresScenes;
}

template <>
void JSONReader::read(const Clips::Lane& l)
{
  stream.StartObject();
  obj[strings.id] = l.id;
  obj[strings.Name] = l.name;
  obj[strings.Color] = l.color.name();
  if(l.gain != 1.)
    obj["Gain"] = l.gain;
  if(!l.kept.empty())
    obj["Kept"] = l.kept;
  if(!l.track.isEmpty())
    obj["Track"] = l.track;
  if(l.ignoresScenes)
    obj["IgnoresScenes"] = l.ignoresScenes;
  stream.EndObject();
}

template <>
void JSONWriter::write(Clips::Lane& l)
{
  l.id <<= obj[strings.id];
  l.name = obj[strings.Name].toString();
  if(auto v = obj.tryGet(strings.Color))
    if(auto ref = score::ColorRef::ColorFromString(v->toString()))
      l.color = *ref;
  if(auto v = obj.tryGet("Gain"))
    l.gain = Process::boundedVolume(v->toDouble());
  if(auto v = obj.tryGet("Kept"))
    l.kept <<= *v;
  if(auto v = obj.tryGet("Track"))
    l.track = v->toString();
  if(auto v = obj.tryGet("IgnoresScenes"))
    l.ignoresScenes = v->toBool();
}

namespace Clips
{
std::vector<TrackClip*> byId(const Track::Model& track)
{
  std::vector<TrackClip*> res;
  res.reserve(track.clips.size());
  for(auto& clip : track.clips)
    res.push_back(&clip);
  std::ranges::sort(res, {}, [](const TrackClip* c) { return c->id().val(); });
  return res;
}

void writeCopied(JSONReader& r, const std::vector<QObject*>& clips)
{
  std::vector<ObjectPath> paths;
  QObjectList objects;
  paths.reserve(clips.size());
  objects.reserve(clips.size());
  for(auto clip : clips)
  {
    paths.push_back(score::IDocument::unsafe_path(*clip));
    objects.push_back(clip);
  }

  Dataflow::SerializedCables cables;
  if(!clips.empty())
  {
    const auto& ctx = score::IDocument::documentContext(*clips.front());
    const auto inside = [&](const ObjectPath& p) {
      return std::ranges::any_of(paths, [&](const ObjectPath& q) {
        return p.vec().size() > q.vec().size()
               && std::equal(q.vec().begin(), q.vec().end(), p.vec().begin());
      });
    };
    for(auto& c : Dataflow::saveCables(objects, ctx))
      if(inside(c.second.source.unsafePath()) && inside(c.second.sink.unsafePath()))
        cables.push_back(std::move(c));
  }
  r.obj["Paths"] = paths;
  r.obj["Cables"] = cables;
  if(!clips.empty())
    r.obj["OriginDocument"] = score::IDocument::copyOrigin(
        score::IDocument::documentContext(*clips.front()).document);
}

std::vector<Process::CableData> copiedCables(const rapidjson::Value& copy)
{
  std::vector<Process::CableData> cables;
  if(auto it = copy.FindMember("Cables"); it != copy.MemberEnd() && it->value.IsArray())
  {
    for(const auto& c : it->value.GetArray())
    {
      if(!c.IsArray() || c.Size() != 2)
        continue;
      Process::CableData data;
      data <<= JsonValue{c[1]};
      cables.push_back(std::move(data));
    }
  }
  return cables;
}

void copyClips(
    JSONReader& r, const std::vector<TrackClip*>& clips, TimeVal origin,
    const std::vector<int>& rows)
{
  r.stream.StartObject();
  r.obj["Clips"] = clips;
  r.obj["Origin"] = origin;
  writeCopied(r, {clips.begin(), clips.end()});
  if(std::ranges::any_of(rows, [](int row) { return row != 0; }))
    r.obj["Rows"] = rows;
  r.stream.EndObject();
}

namespace
{
//! Inside the clips of a track or of a launcher: from the clip on
struct InnerCable
{
  int32_t from{}, to{};
  QString source, sink;
  Process::CableType type{};
  int32_t order{};
  bool enabled{};
  bool operator==(const InnerCable&) const noexcept = default;
};

template <typename Clips>
std::vector<InnerCable> innerCables(
    const std::vector<Process::CableData>& cables, const Clips& clips)
{
  const auto in = [&](const ObjectPath& path) {
    const auto& p = path.vec();
    for(const auto& [id, clip] : clips)
    {
      const auto& q = clip.vec();
      if(p.size() > q.size() && std::equal(q.begin(), q.end(), p.begin()))
        return std::pair{
            id, ObjectPath{std::vector<ObjectIdentifier>(p.begin() + q.size(), p.end())}
                    .toString()};
    }
    return std::pair{-1, QString{}};
  };
  std::vector<InnerCable> res;
  res.reserve(cables.size());
  for(const auto& c : cables)
  {
    auto [from, source] = in(c.source.unsafePath());
    auto [to, sink] = in(c.sink.unsafePath());
    if(from >= 0 && to >= 0)
      res.push_back(
          {from, to, std::move(source), std::move(sink), c.type, c.order, c.enabled});
  }
  return res;
}
}

template <typename Owner>
rapidjson::Document keepSame(
    EditBuilder& edit, const Owner& owner, const rapidjson::Value& copy,
    PresetCables cables)
{
  using Clip = typename std::decay_t<decltype(owner.clips)>::value_type;
  const auto& ctx = score::IDocument::documentContext(owner);
  rapidjson::Document res;
  res.CopyFrom(copy, res.GetAllocator());
  auto saved = res["Clips"].GetArray();
  auto paths = res["Paths"].GetArray();

  using Paths = std::vector<std::pair<int32_t, ObjectPath>>;
  Paths from, here;
  QObjectList clips;
  from.reserve(saved.Size());
  here.reserve(owner.clips.size());
  clips.reserve(owner.clips.size());
  for(auto& clip : owner.clips)
  {
    clips.push_back(const_cast<Clip*>(&clip));
    here.emplace_back(clip.id().val(), score::IDocument::unsafe_path(clip));
  }

  struct Same
  {
    int32_t id;
    decltype(std::declval<const Clip&>().placement()) placement;
  };
  std::vector<Same> same;
  same.reserve(saved.Size());
  for(rapidjson::SizeType i = 0; i < saved.Size(); i++)
  {
    JSONObject::Deserializer s{saved[i]};
    Clip made{s, ctx, const_cast<Owner*>(&owner)};
    const auto id = made.id().val();
    ObjectPath path;
    path <<= JsonValue{paths[i]};
    from.emplace_back(id, std::move(path));

    const auto it = owner.clips.find(made.id());
    if(it == owner.clips.end())
      continue;
    auto placement = made.placement();
    made.setPlacement(it->placement());
    if(Scenario::playedContent(made) == Scenario::playedContent(*it))
      same.push_back({id, std::move(placement)});
  }

  if(cables == PresetCables::Own)
  {
    std::vector<Process::CableData> old;
    for(auto& c : Dataflow::saveCables(clips, ctx))
      old.push_back(std::move(c.second));
    const auto before = innerCables(old, here);
    const auto after = innerCables(copiedCables(copy), from);
    const auto isSame = [&](int32_t id) {
      return ossia::any_of(same, [&](const Same& s) { return s.id == id; });
    };
    const auto changes = [&](const std::vector<InnerCable>& a,
                             const std::vector<InnerCable>& b) {
      bool changed = false;
      for(const auto& c : a)
        if(!ossia::contains(b, c) || !isSame(c.from) || !isSame(c.to))
          changed |= std::erase_if(same, [&](const Same& s) {
            return s.id == c.from || s.id == c.to;
          }) > 0;
      return changed;
    };
    while(changes(before, after) || changes(after, before))
      ;
  }

  const auto find = [&](int32_t id) {
    return ossia::find_if(same, [&](const Same& s) { return s.id == id; });
  };
  for(const auto& clip : owner.clips)
  {
    if(const auto it = find(clip.id().val()); it != same.end())
      edit.place(owner, clip.id(), it->placement);
    else
      edit.remove(owner, clip.id());
  }
  for(rapidjson::SizeType i = saved.Size(); i-- > 0;)
  {
    if(find(from[i].first) == same.end())
      continue;
    saved.Erase(saved.Begin() + i);
    paths.Erase(paths.Begin() + i);
  }
  return res;
}

template rapidjson::Document
keepSame(EditBuilder&, const Track::Model&, const rapidjson::Value&, PresetCables);

bool isCopy(const rapidjson::Value& copy)
{
  return copy.IsObject() && copy.HasMember("Clips") && copy["Clips"].IsArray()
         && copy.HasMember("Paths") && copy["Paths"].IsArray()
         && copy["Paths"].Size() == copy["Clips"].Size();
}

bool hasOwnColor(const score::ModelMetadata& clip) noexcept
{
  return &clip.getColor().getBrush()
         != &Process::Style::instance().IntervalDefaultBackground();
}

namespace
{
//! Where the clips of a launcher go on a track: each row after the previous one,
//! the lanes one above the other.
struct Rows
{
  std::vector<std::pair<int, TimeVal>> rows;
  std::vector<int> lanes;
  std::vector<Lane> described;

  static int read(const rapidjson::Value& clip, const char* key)
  {
    const auto it = clip.FindMember(key);
    return it != clip.MemberEnd() && it->value.IsInt() ? it->value.GetInt() : 0;
  }

  static TimeVal lengthOf(const rapidjson::Value& clip)
  {
    TimeVal res{};
    if(const auto it = clip.FindMember("Clip");
       it != clip.MemberEnd() && it->value.IsObject())
      if(const auto v = it->value.FindMember("Length"); v != it->value.MemberEnd())
        res <<= JsonValue{v->value};
    return res;
  }

  explicit Rows(const rapidjson::Value& copy)
  {
    if(!copy.HasMember("Lanes"))
      return;
    described <<= JsonValue{copy["Lanes"]};
    // In the order of the copy, which is the one of the scenes
    TimeVal length{}, date{};
    for(const auto& clip : copy["Clips"].GetArray())
    {
      const int scene = read(clip, "Scene");
      if(rows.empty() || rows.back().first != scene)
      {
        date = date + length;
        length = TimeVal::zero();
        rows.emplace_back(scene, date);
      }
      length = std::max(length, lengthOf(clip));
      if(const int lane = read(clip, "Lane"); !ossia::contains(lanes, lane))
        lanes.push_back(lane);
    }
  }

  void place(const rapidjson::Value& clip, Placement& p) const
  {
    const auto row = std::ranges::find(
        rows, read(clip, "Scene"), [](const auto& r) { return r.first; });
    if(row != rows.end())
      p.start = row->second;
    const auto lane = std::ranges::find(lanes, read(clip, "Lane"));
    p.layer = int32_t(lane - lanes.begin());
    if(const auto l = laneOf(clip))
      p.settings.gain *= l->gain;
  }

  const Lane* laneOf(const rapidjson::Value& clip) const
  {
    const auto lane = std::ranges::find(
        described, read(clip, "Lane"), [](const Lane& l) { return l.id.val(); });
    return lane != described.end() ? &*lane : nullptr;
  }

  void color(const rapidjson::Value& clip, score::ModelMetadata& meta) const
  {
    if(hasOwnColor(meta))
      return;
    if(const auto lane = laneOf(clip))
      meta.setColor(lane->color);
  }
};
template <typename TrackOf>
std::vector<Id<TrackClip>> load(
    EditBuilder& edit, const TrackOf& trackOf, const rapidjson::Value& copy,
    TimeVal date, bool keepIds, bool stacked)
{
  std::vector<Id<TrackClip>> res;
  if(!isCopy(copy))
    return res;

  TimeVal origin{};
  if(auto it = copy.FindMember("Origin"); it != copy.MemberEnd())
    origin <<= JsonValue{it->value};

  const Rows rows{copy};
  const auto clips = copy["Clips"].GetArray();
  const auto paths = copy["Paths"].GetArray();
  res.reserve(clips.Size());
  for(rapidjson::SizeType i = 0; i < clips.Size(); i++)
  {
    ObjectPath from;
    from <<= JsonValue{paths[i]};
    res.push_back(edit.load(trackOf(i), clips[i], from, [&](TrackClip& c) {
      auto p = c.placement();
      if(!rows.rows.empty())
      {
        rows.place(clips[i], p);
        rows.color(clips[i], c.metadata());
        if(!stacked)
          p.layer = 0;
      }
      p.start = p.start - origin + date;
      c.setPlacement(p);
    }, keepIds));
  }
  edit.addCopied(copy);
  return res;
}
}

int copiedRow(const rapidjson::Value& copy, std::size_t clip)
{
  if(const auto lanes = copy.FindMember("Lanes");
     lanes != copy.MemberEnd() && lanes->value.IsArray())
  {
    std::vector<Lane> all;
    all <<= JsonValue{lanes->value};
    const auto id = Rows::read(copy["Clips"][rapidjson::SizeType(clip)], "Lane");
    const auto it = std::ranges::find(all, id, [](const Lane& l) { return l.id.val(); });
    return it != all.end() ? int(it - all.begin()) : 0;
  }
  const auto it = copy.FindMember("Rows");
  if(it == copy.MemberEnd() || !it->value.IsArray() || clip >= it->value.Size()
     || !it->value[rapidjson::SizeType(clip)].IsInt())
    return 0;
  return std::max(0, it->value[rapidjson::SizeType(clip)].GetInt());
}

TimeVal copiedLength(const rapidjson::Value& copy)
{
  if(!isCopy(copy) || copy["Clips"].Empty())
    return TimeVal::zero();
  const Rows rows{copy};
  TimeVal start{TimeVal::infinity}, end{};
  for(const auto& clip : copy["Clips"].GetArray())
  {
    Placement p;
    if(!rows.rows.empty())
      rows.place(clip, p);
    else if(const auto it = clip.FindMember("Start"); it != clip.MemberEnd())
      p.start <<= JsonValue{it->value};
    p.settings.length = Rows::lengthOf(clip);
    start = std::min(start, p.start);
    end = std::max(end, p.end());
  }
  return end - start;
}

int copiedRows(const rapidjson::Value& copy)
{
  int rows = 0;
  if(isCopy(copy))
    for(rapidjson::SizeType i = 0; i < copy["Clips"].Size(); i++)
      rows = std::max(rows, copiedRow(copy, i) + 1);
  return rows;
}

std::vector<Id<TrackClip>> loadCopy(
    EditBuilder& edit, const Track::Model& track, const rapidjson::Value& copy,
    TimeVal date, bool keepIds)
{
  return load(edit, [&](rapidjson::SizeType) -> const Track::Model& {
    return track;
  }, copy, date, keepIds, true);
}

std::vector<std::pair<const Track::Model*, Id<TrackClip>>> loadCopy(
    EditBuilder& edit, std::span<const Track::Model* const> tracks,
    const rapidjson::Value& copy, TimeVal date)
{
  std::vector<std::pair<const Track::Model*, Id<TrackClip>>> res;
  if(std::size_t(copiedRows(copy)) > tracks.size())
    return res;
  const auto trackOf = [&](rapidjson::SizeType i) -> const Track::Model& {
    return *tracks[copiedRow(copy, i)];
  };
  auto ids = load(edit, trackOf, copy, date, false, false);
  res.reserve(ids.size());
  for(std::size_t i = 0; i < ids.size(); i++)
    res.emplace_back(&trackOf(i), ids[i]);
  return res;
}
}
