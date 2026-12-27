#include "Scene.hpp"

#include <Process/Style/NumberedLabel.hpp>

#include <State/ValueConversion.hpp>

#include <Process/TimeValueSerialization.hpp>

#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <ossia-qt/name_utils.hpp>

#include <QObject>

#include <algorithm>
#include <cmath>

SCORE_SERALIZE_DATASTREAM_DEFINE(Process::Scene)
SCORE_SERALIZE_DATASTREAM_DEFINE(Process::SceneMarker)
SCORE_SERALIZE_DATASTREAM_DEFINE(Process::SceneSettings)

namespace Process
{
bool sameMessages(const State::MessageList& a, const State::MessageList& b) noexcept
{
  return std::equal(
      a.begin(), a.end(), b.begin(), b.end(),
      [](const State::Message& l, const State::Message& r) {
    const auto& x = l.address.address.anchor;
    const auto& y = r.address.address.anchor;
    return l == r && bool(x) == bool(y)
           && (!x || (x->target == y->target && x->member == y->member));
  });
}

std::array<score::ColorRef, 6> sceneColors()
{
  return {&score::Skin::Base1, &score::Skin::Base2,     &score::Skin::Base3,
          &score::Skin::Base4, &score::Skin::Emphasis1, &score::Skin::Emphasis3};
}

static score::ColorRef colorAt(int index)
{
  const auto colors = sceneColors();
  return colors[index % colors.size()];
}

const Scene* SceneSettings::find(const Id<Scene>& id) const noexcept
{
  const int i = indexOf(id);
  return i >= 0 ? &scenes[i] : nullptr;
}

Scene* SceneSettings::find(const Id<Scene>& id) noexcept
{
  const int i = indexOf(id);
  return i >= 0 ? &scenes[i] : nullptr;
}

int SceneSettings::indexOf(const Id<Scene>& id) const noexcept
{
  auto it = ossia::find_if(scenes, [&](const Scene& s) { return s.id == id; });
  return it != scenes.end() ? int(it - scenes.begin()) : -1;
}

const Scene* SceneSettings::find(const QString& name) const noexcept
{
  const auto it = ossia::find_if(scenes, [&](const Scene& s) { return s.name == name; });
  return it != scenes.end() ? &*it : nullptr;
}

const Scene* SceneSettings::find(const ossia::value& v) const noexcept
{
  int index = -1;
  if(auto str = v.target<std::string>())
  {
    const auto name = QString::fromStdString(*str);
    if(auto s = find(name))
      return s;
    bool ok{};
    index = name.toInt(&ok);
    if(!ok)
      return nullptr;
  }
  else if(auto i = v.target<int32_t>())
    index = *i;
  else if(auto f = v.target<float>())
    index = int(*f);
  return ossia::valid_index(index, scenes) ? &scenes[index] : nullptr;
}

QString SceneSettings::nameOf(const Id<Scene>& id) const
{
  const auto s = find(id);
  return s ? s->name : QString{};
}

void SceneSettings::rename(const Id<Scene>& id, const QString& name)
{
  if(auto s = find(id); s && !name.isEmpty() && s->name != name)
  {
    s->name.clear();
    s->name = freeSceneName(*this, name);
  }
}

Scene& SceneSettings::add(const QString& name, std::optional<score::ColorRef> color)
{
  int32_t last = lastId;
  for(const auto& s : scenes)
    last = std::max(last, s.id.val());
  lastId = last + 1;

  Scene s;
  s.id = Id<Scene>{lastId};
  s.name = freeSceneName(*this, name.isEmpty() ? newSceneName(*this) : name);
  s.color = color ? *color : colorAt(lastId - 1);
  scenes.push_back(std::move(s));
  return scenes.back();
}

Scene& SceneSettings::addCopy(const Scene& scene)
{
  auto copy = scene;
  auto& added = add(copy.name, copy.color);
  copy.id = added.id;
  copy.name = std::move(added.name);
  return added = std::move(copy);
}

static auto firstMarker(auto& markers, const TimeVal& date)
{
  return std::ranges::lower_bound(markers, date, {}, &SceneMarker::date);
}

const SceneMarker* SceneSettings::markerAt(const TimeVal& date) const noexcept
{
  const auto it = firstMarker(markers, date);
  return it != markers.end() && it->date == date ? &*it : nullptr;
}

const SceneMarker* SceneSettings::nextMarker(const TimeVal& date) const noexcept
{
  const auto it = firstMarker(markers, date);
  return it != markers.end() ? &*it : nullptr;
}

void SceneSettings::setMarker(TimeVal date, const Id<Scene>& scene)
{
  date = std::max(date, TimeVal::zero());
  const auto it = firstMarker(markers, date);
  if(it != markers.end() && it->date == date)
    it->scene = scene;
  else
    markers.insert(it, {date, scene});
}

void SceneSettings::removeMarker(const TimeVal& date)
{
  std::erase_if(markers, [&](const SceneMarker& m) { return m.date == date; });
}

void SceneSettings::remove(const Id<Scene>& id)
{
  std::erase_if(scenes, [&](const Scene& s) { return s.id == id; });
  std::erase_if(markers, [&](const SceneMarker& m) { return m.scene == id; });
}

void SceneSettings::scaleMarkers(double factor)
{
  int64_t last = -1;
  for(auto& m : markers)
  {
    last = std::max<int64_t>(last + 1, std::llround(double(m.date.impl) * factor));
    m.date = TimeVal{last};
  }
}

static QString letteredName(int index)
{
  QString letters;
  for(int i = index; i >= 0; i = i / 26 - 1)
    letters.prepend(QChar(u'A' + i % 26));
  return QObject::tr("Scene %1").arg(letters);
}

QString sceneText(int index, const QString& name)
{
  return numberedText(index, name.isEmpty() ? letteredName(index) : name);
}

QString sceneText(const SceneSettings& scenes, const Id<Scene>& id)
{
  const int i = scenes.indexOf(id);
  return i >= 0 ? sceneText(i, scenes.scenes[i].name) : QString{};
}

QString describe(SceneAsker a)
{
  switch(a)
  {
    case SceneAsker::None:
      break;
    case SceneAsker::State:
      return QObject::tr("from a state");
    case SceneAsker::Launcher:
      return QObject::tr("from a launcher");
    case SceneAsker::Interface:
      return QObject::tr("by hand");
    case SceneAsker::Remote:
      return QObject::tr("from OSC");
    case SceneAsker::Script:
      return QObject::tr("from a script");
    case SceneAsker::Trigger:
      return QObject::tr("by its trigger");
    case SceneAsker::Marker:
      return QObject::tr("by a marker");
  }
  return {};
}

QString newSceneName(const SceneSettings& scenes)
{
  for(auto i = int(scenes.scenes.size());; i++)
    if(auto name = letteredName(i); !scenes.find(name))
      return name;
}

QString freeSceneName(const SceneSettings& scenes, const QString& name)
{
  if(!scenes.find(name))
    return name;

  // The rule of the other objects also replaces, one for one, the characters
  // that addresses cannot have: a scene keeps them.
  std::vector<QString> others;
  others.reserve(scenes.scenes.size());
  for(const auto& s : scenes.scenes)
    ossia::net::sanitize_name(others.emplace_back(s.name));
  const auto res = ossia::net::sanitize_name(name, others);
  const auto instance = res.lastIndexOf(QLatin1Char('.'));
  return name.left(instance) + res.mid(instance);
}

SceneMapping matchScenes(const SceneSettings& from, const SceneSettings& to)
{
  SceneMapping res;
  res.reserve(from.scenes.size());
  for(const auto& scene : from.scenes)
    if(auto s = to.find(scene.name))
      res.insert({scene.id, s->id});
  return res;
}

SceneMapping mergeScenes(const SceneSettings& from, SceneSettings& to)
{
  auto res = matchScenes(from, to);
  for(const auto& s : from.scenes)
  {
    if(res.find(s.id) != res.end())
      continue;
    res.insert({s.id, to.addCopy(s).id});
  }
  return res;
}
}

template <>
SCORE_LIB_PROCESS_EXPORT void DataStreamReader::read(const Process::Scene& s)
{
  m_stream << s.id << s.name << s.color << s.messages << s.trigger << s.quantization
           << s.lateTolerance.has_value()
           << qint64(s.lateTolerance ? s.lateTolerance->count() : 0) << s.comment
           << s.triggerActive;
}

template <>
SCORE_LIB_PROCESS_EXPORT void DataStreamWriter::write(Process::Scene& s)
{
  bool hasLate{};
  qint64 late{};
  m_stream >> s.id >> s.name >> s.color >> s.messages >> s.trigger >> s.quantization
      >> hasLate >> late >> s.comment >> s.triggerActive;
  s.lateTolerance.reset();
  if(hasLate)
    s.lateTolerance.emplace(late);
}

template <>
SCORE_LIB_PROCESS_EXPORT void JSONReader::read(const Process::Scene& s)
{
  stream.StartObject();
  obj[strings.id] = s.id;
  obj[strings.Name] = s.name;
  obj[strings.Color] = s.color.name();
  if(!s.messages.empty())
    obj[strings.Messages] = s.messages;
  if(s.trigger.hasChildren())
  {
    obj["Trigger"] = s.trigger.toString();
    State::saveAnchors(*this, "TriggerAnchors", s.trigger);
  }
  if(!s.triggerActive)
    obj["TriggerActive"] = false;
  if(!s.comment.isEmpty())
    obj[strings.Comment] = s.comment;
  if(s.quantization)
    obj["Quantization"] = *s.quantization;
  if(s.lateTolerance)
    obj["LateTolerance"] = int64_t(s.lateTolerance->count());
  stream.EndObject();
}

template <>
SCORE_LIB_PROCESS_EXPORT void JSONWriter::write(Process::Scene& s)
{
  s.id <<= obj[strings.id];
  s.name = obj[strings.Name].toString();
  auto color = obj.tryGet(strings.Color);
  auto ref = color ? score::ColorRef::ColorFromString(color->toString()) : std::nullopt;
  s.color = ref ? *ref : Process::colorAt(s.id.val() - 1);
  if(auto m = obj.tryGet(strings.Messages))
    s.messages <<= *m;
  if(auto t = obj.tryGet("Trigger"))
    if(auto expr = State::parseExpression(t->toString()))
    {
      s.trigger = *std::move(expr);
      State::loadAnchors(*this, "TriggerAnchors", s.trigger);
    }
  if(auto a = obj.tryGet("TriggerActive"))
    s.triggerActive = a->toBool();
  if(auto c = obj.tryGet(strings.Comment))
    s.comment = c->toString();
  if(auto q = obj.tryGet("Quantization"))
    s.quantization = q->toDouble();
  if(auto l = obj.tryGet("LateTolerance"))
    s.lateTolerance.emplace(l->toInt());
}

template <>
SCORE_LIB_PROCESS_EXPORT void DataStreamReader::read(const Process::SceneMarker& s)
{
  m_stream << s.date << s.scene;
}

template <>
SCORE_LIB_PROCESS_EXPORT void DataStreamWriter::write(Process::SceneMarker& s)
{
  m_stream >> s.date >> s.scene;
}

template <>
SCORE_LIB_PROCESS_EXPORT void JSONReader::read(const Process::SceneMarker& s)
{
  stream.StartObject();
  obj[strings.Date] = s.date;
  obj["Scene"] = s.scene;
  stream.EndObject();
}

template <>
SCORE_LIB_PROCESS_EXPORT void JSONWriter::write(Process::SceneMarker& s)
{
  s.date <<= obj[strings.Date];
  s.scene <<= obj["Scene"];
}

template <>
SCORE_LIB_PROCESS_EXPORT void DataStreamReader::read(const Process::SceneSettings& s)
{
  m_stream << s.scenes << s.markers << s.quantization << qint64(s.lateTolerance.count())
           << s.lastId;
}

template <>
SCORE_LIB_PROCESS_EXPORT void DataStreamWriter::write(Process::SceneSettings& s)
{
  qint64 late{};
  m_stream >> s.scenes >> s.markers >> s.quantization >> late >> s.lastId;
  s.lateTolerance = std::chrono::milliseconds{late};
}

template <>
SCORE_LIB_PROCESS_EXPORT void JSONReader::read(const Process::SceneSettings& s)
{
  stream.StartObject();
  obj["List"] = s.scenes;
  if(!s.markers.empty())
    obj["Markers"] = s.markers;
  if(s.quantization)
    obj["Quantization"] = *s.quantization;
  if(s.lateTolerance.count() > 0)
    obj["LateTolerance"] = int64_t(s.lateTolerance.count());
  obj["LastId"] = s.lastId;
  stream.EndObject();
}

template <>
SCORE_LIB_PROCESS_EXPORT void JSONWriter::write(Process::SceneSettings& s)
{
  s.scenes <<= obj["List"];
  if(auto q = obj.tryGet("Quantization"))
    s.quantization = q->toDouble();
  if(auto l = obj.tryGet("LateTolerance"))
    s.lateTolerance = std::chrono::milliseconds{l->toInt()};
  if(auto l = obj.tryGet("LastId"))
    s.lastId = l->toInt();
  for(const auto& scene : s.scenes)
    s.lastId = std::max(s.lastId, scene.id.val());
  if(auto m = obj.tryGet("Markers"))
  {
    std::vector<Process::SceneMarker> markers;
    markers <<= *m;
    s.markers.clear();
    for(const auto& marker : markers)
      if(s.find(marker.scene))
        s.setMarker(marker.date, marker.scene);
  }
}
