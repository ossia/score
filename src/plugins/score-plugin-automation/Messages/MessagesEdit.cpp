#include "MessagesEdit.hpp"

#include <State/MessageListSerialization.hpp>
#include <State/ValueSerialization.hpp>

#include <Process/ProcessMimeSerialization.hpp>
#include <Process/State/MessageNode.hpp>
#include <Process/TimeValueSerialization.hpp>
#include <Process/ValueTakeFile.hpp>

#include <score/document/DocumentContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/tree/TreeNodeSerialization.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/flicks.hpp>
#include <ossia/detail/hash_map.hpp>

#include <QMimeData>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace Messages
{
Kind defaultKind(const ossia::value& v) noexcept
{
  return v.get_type() == ossia::val_type::IMPULSE ? Kind::Event : Kind::State;
}

Change exchangeMessages(
    const ProcessModel& p, std::span<const int64_t> removed,
    std::vector<TimedMessage> added, bool replace)
{
  const auto& all = p.messages();
  std::vector<int64_t> out(removed.begin(), removed.end());
  for(auto& m : added)
    m.date = std::max(m.date, TimeVal::zero());
  std::stable_sort(added.begin(), added.end(), [](const auto& a, const auto& b) {
    return a.date < b.date;
  });
  if(replace)
  {
    for(const auto& m : added)
      for(auto i = p.firstAt(m.date); i < std::ssize(all) && all[i].date == m.date; i++)
        if(all[i].lane == m.lane)
          out.push_back(i);
  }
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());

  Change c;
  c.removed.reserve(out.size());
  for(auto i : out)
    c.removed.emplace_back(i, all[i]);

  c.added.reserve(added.size());
  std::size_t gone = 0;
  for(auto& m : added)
  {
    const auto after = p.firstAt(TimeVal{m.date.impl + 1});
    while(gone < out.size() && out[gone] < after)
      gone++;
    const auto place = after - int64_t(gone) + std::ssize(c.added);
    c.added.emplace_back(place, std::move(m));
  }
  return c;
}

Change addMessages(const ProcessModel& p, const DatedMessages& messages, bool replace)
{
  ossia::hash_map<State::AddressAccessor, int32_t> lanes;
  lanes.reserve(p.lanes().size());
  for(const auto& l : p.lanes())
    lanes.emplace(l.address, l.id);

  std::vector<Lane> fresh;
  std::vector<std::pair<int32_t, Lane>> before, decided;
  const auto decide = [](Lane& l, const DatedMessage& m) {
    l.kind = m.kind.value_or(defaultKind(m.message.value));
    l.provisional = !m.kind && !m.message.value.valid();
  };
  std::vector<TimedMessage> added;
  added.reserve(messages.size());
  const int32_t firstId = p.freeLaneId();
  int32_t id = firstId;
  for(const auto& m : messages)
  {
    if(!m.message.address.isSet())
      continue;
    const auto [it, isNew] = lanes.try_emplace(m.message.address, id);
    if(isNew)
    {
      decide(
          fresh.emplace_back(Lane{m.message.address, id, Kind::State, m.muted, false}), m);
      id++;
    }
    else if(m.kind || m.message.value.valid())
    {
      if(it->second >= firstId)
      {
        if(auto& l = fresh[it->second - firstId]; l.provisional)
          decide(l, m);
      }
      else if(const auto* lane = p.lane(it->second);
              lane->provisional
              && ossia::none_of(before, [&](const auto& b) { return b.second.id == lane->id; }))
      {
        const auto place = p.laneIndex(lane->id);
        before.emplace_back(place, *lane);
        decide(decided.emplace_back(place, *lane).second, m);
      }
    }
    if(m.message.value.valid())
      added.push_back({m.date, m.message.value, it->second});
  }
  auto c = exchangeMessages(p, {}, std::move(added), replace);
  std::ranges::sort(before, {}, &std::pair<int32_t, Lane>::first);
  std::ranges::sort(decided, {}, &std::pair<int32_t, Lane>::first);
  c.lanesRemoved = std::move(before);
  c.lanesAdded = std::move(decided);
  c.lanesAdded.reserve(c.lanesAdded.size() + fresh.size());
  for(auto& l : fresh)
    c.lanesAdded.emplace_back(
        int32_t(p.lanes().size() + (&l - fresh.data())), std::move(l));
  return c;
}

Change replaceMessages(const ProcessModel& p, const DatedMessages& messages)
{
  const auto& before = p.lanes();
  std::vector<Lane> lanes;
  lanes.reserve(before.size() + messages.size());
  lanes.assign(before.begin(), before.end());
  ossia::hash_map<State::AddressAccessor, std::size_t> places;
  places.reserve(lanes.capacity());
  for(std::size_t i = 0; i < lanes.size(); i++)
    places.emplace(lanes[i].address, i);

  Change c;
  std::vector<TimedMessage> added;
  added.reserve(messages.size());
  std::vector<uint8_t> used(before.size());
  int32_t id = p.freeLaneId();
  for(const auto& m : messages)
  {
    if(!m.message.address.isSet())
      continue;
    const auto [it, isNew] = places.try_emplace(m.message.address, lanes.size());
    if(isNew)
    {
      lanes.push_back({m.message.address, id++, defaultKind(m.message.value)});
      used.push_back(false);
    }
    auto& lane = lanes[it->second];
    if(!std::exchange(used[it->second], true) && m.kind)
      lane.kind = *m.kind;
    if(m.message.value.valid())
      added.push_back({std::max(m.date, TimeVal::zero()), m.message.value, lane.id});
  }
  std::stable_sort(added.begin(), added.end(), [](const auto& a, const auto& b) {
    return a.date < b.date;
  });

  std::vector<uint8_t> emptied(before.size());
  for(const auto& m : p.messages())
    if(const int i = p.laneIndex(m.lane); i >= 0)
      emptied[i] = !used[i];

  int32_t place = 0;
  for(std::size_t i = 0; i < lanes.size(); i++)
  {
    const bool known = i < before.size();
    const bool gone = known && emptied[i];
    if(gone || !known || lanes[i] != before[i])
    {
      if(known)
        c.lanesRemoved.emplace_back(int32_t(i), before[i]);
      if(!gone)
        c.lanesAdded.emplace_back(place, std::move(lanes[i]));
    }
    place += !gone;
  }

  const auto& all = p.messages();
  const auto same = [](const TimedMessage& a, const TimedMessage& b) {
    return a == b && a.value.get_type() == b.value.get_type();
  };
  if(!std::equal(all.begin(), all.end(), added.begin(), added.end(), same))
  {
    c.removed.reserve(all.size());
    for(const auto& m : all)
      c.removed.emplace_back(std::ssize(c.removed), m);
    c.added.reserve(added.size());
    for(auto& m : added)
      c.added.emplace_back(std::ssize(c.added), std::move(m));
  }
  return c;
}

Change
addState(const ProcessModel& p, TimeVal date, const State::MessageList& messages)
{
  DatedMessages dated;
  dated.reserve(messages.size());
  for(const auto& m : messages)
    dated.push_back({date, m, {}});
  return addMessages(p, dated);
}

Change addLane(
    const ProcessModel& p, const State::AddressAccessor& addr, Kind kind,
    bool provisional)
{
  Change c;
  if(addr.isSet() && !p.lane(addr))
    c.lanesAdded.emplace_back(
        int32_t(p.lanes().size()),
        Lane{addr, p.freeLaneId(), kind, false, provisional});
  return c;
}

Change removeMessages(const ProcessModel& p, std::span<const int64_t> messages)
{
  return exchangeMessages(p, messages, {}, false);
}

TimeVal
boundedDelta(const ProcessModel& p, std::span<const int64_t> messages, TimeVal delta)
{
  if(messages.empty())
    return TimeVal::zero();
  TimeVal first = p.messages()[messages.front()].date;
  for(auto i : messages)
    first = std::min(first, p.messages()[i].date);
  return std::max(delta, TimeVal{-first.impl});
}

Change moveMessages(
    const ProcessModel& p, std::span<const int64_t> messages, TimeVal delta, bool copy)
{
  delta = boundedDelta(p, messages, delta);
  if(delta == TimeVal::zero())
    return {};
  std::vector<TimedMessage> added;
  added.reserve(messages.size());
  for(auto i : messages)
  {
    added.push_back(p.messages()[i]);
    added.back().date = added.back().date + delta;
  }
  return exchangeMessages(
      p, copy ? std::span<const int64_t>{} : messages, std::move(added), true);
}

Change setValue(
    const ProcessModel& p, std::span<const int64_t> messages, const ossia::value& v)
{
  Change c;
  if(!v.valid())
    return c;
  for(auto i : messages)
  {
    const auto& m = p.messages()[i];
    if(m.value == v && m.value.get_type() == v.get_type())
      continue;
    c.removed.emplace_back(i, m);
    c.added.emplace_back(i, TimedMessage{m.date, v, m.lane});
  }
  return c;
}

namespace
{
template <typename F>
Change changeLanes(const ProcessModel& p, std::span<const int32_t> lanes, F&& f)
{
  Change c;
  for(int32_t i = 0; i < std::ssize(p.lanes()); i++)
  {
    const auto& before = p.lanes()[i];
    if(!ossia::contains(lanes, before.id))
      continue;
    Lane after = before;
    f(after);
    if(after == before)
      continue;
    c.lanesRemoved.emplace_back(i, before);
    c.lanesAdded.emplace_back(i, std::move(after));
  }
  return c;
}
}

Change setKind(const ProcessModel& p, std::span<const int32_t> lanes, Kind k)
{
  return changeLanes(p, lanes, [k](Lane& l) {
    l.kind = k;
    l.provisional = false;
  });
}

Change setMuted(const ProcessModel& p, std::span<const int32_t> lanes, bool muted)
{
  return changeLanes(p, lanes, [muted](Lane& l) { l.muted = muted; });
}

Change
setAddress(const ProcessModel& p, int32_t lane, const State::AddressAccessor& addr)
{
  if(!addr.isSet() || p.lane(addr))
    return {};
  return changeLanes(p, std::span{&lane, 1}, [&](Lane& l) { l.address = addr; });
}

Change removeLanes(const ProcessModel& p, std::span<const int32_t> lanes)
{
  Change c;
  for(int32_t i = 0; i < std::ssize(p.lanes()); i++)
    if(ossia::contains(lanes, p.lanes()[i].id))
      c.lanesRemoved.emplace_back(i, p.lanes()[i]);
  for(int64_t i = 0; i < std::ssize(p.messages()); i++)
    if(ossia::contains(lanes, p.messages()[i].lane))
      c.removed.emplace_back(i, p.messages()[i]);
  return c;
}

Change thinOut(const ProcessModel& p, std::span<const int32_t> lanes, double rate)
{
  const auto& all = p.messages();
  struct State
  {
    std::vector<int64_t> kept;
    bool wanted{};
  };
  std::vector<State> states(p.lanes().size());
  for(std::size_t i = 0; i < states.size(); i++)
    states[i].wanted = p.lanes()[i].kind == Kind::State
                       && ossia::contains(lanes, p.lanes()[i].id);

  const int64_t period
      = rate > 0. ? std::max<int64_t>(
            1, std::llround(double(ossia::flicks_per_second<int64_t>) / rate))
                  : 0;
  std::vector<int64_t> removed;
  for(int64_t i = 0; i < std::ssize(all); i++)
  {
    const int l = p.laneIndex(all[i].lane);
    if(l < 0 || !states[l].wanted)
      continue;
    auto& kept = states[l].kept;
    if(!kept.empty() && period > 0
       && all[kept.back()].date.impl / period == all[i].date.impl / period)
    {
      removed.push_back(kept.back());
      kept.pop_back();
    }
    if(!kept.empty() && all[kept.back()].value == all[i].value)
      removed.push_back(i);
    else
      kept.push_back(i);
  }
  std::sort(removed.begin(), removed.end());
  return removeMessages(p, removed);
}

void toMimeData(
    const ProcessModel& p, std::span<const int64_t> messages, QMimeData& mime)
{
  if(messages.empty())
    return;
  std::vector<int64_t> sorted(messages.begin(), messages.end());
  std::sort(sorted.begin(), sorted.end());

  const TimeVal first = p.messages()[sorted.front()].date;
  std::vector<Lane> lanes;
  std::vector<TimedMessage> list;
  list.reserve(sorted.size());
  for(auto i : sorted)
  {
    list.push_back(p.messages()[i]);
    list.back().date = list.back().date - first;
  }
  for(const auto& l : p.lanes())
    if(ossia::any_of(list, [&](const TimedMessage& m) { return m.lane == l.id; }))
      lanes.push_back(l);

  JSONReader r;
  r.stream.StartObject();
  r.obj["Addresses"] = lanes;
  r.obj["Messages"] = list;
  r.obj["OriginDocument"] = score::IDocument::copyOrigin(
      score::IDocument::documentContext(p).document);
  r.stream.EndObject();
  mime.setData(score::mime::timedmessages(), r.toByteArray());

  if(list.back().date == TimeVal::zero())
  {
    State::MessageList state;
    state.reserve(list.size());
    for(const auto& m : list)
      if(const auto* l = p.lane(m.lane))
        state.push_back(State::Message{l->address, m.value});
    Mime<State::MessageList>::Serializer{mime}.serialize(state);
  }
}

namespace
{
//! The states of a part of a scenario, each at the date of its event
DatedMessages fromScenario(const QByteArray& data)
{
  DatedMessages r;
  const auto doc = readJson(data);
  if(!doc.IsObject() || !doc.HasMember("States") || !doc["States"].IsArray())
    return r;
  ossia::hash_map<int32_t, int64_t> dates;
  if(auto evs = doc.FindMember("Events"); evs != doc.MemberEnd() && evs->value.IsArray())
    for(const auto& e : evs->value.GetArray())
      if(e.HasMember("id") && e.HasMember("Date"))
        dates[e["id"].GetInt()] = JsonValue{e["Date"]}.to<TimeVal>().impl;
  for(const auto& s : doc["States"].GetArray())
  {
    if(!s.HasMember("Messages"))
      continue;
    int64_t date = 0;
    if(s.HasMember("Event") && s["Event"].IsInt())
      if(auto it = dates.find(s["Event"].GetInt()); it != dates.end())
        date = it->second;
    for(auto& m : Process::flatten(JsonValue{s["Messages"]}.to<Process::MessageNode>()))
      r.push_back({TimeVal{date}, std::move(m), {}});
  }
  std::stable_sort(
      r.begin(), r.end(), [](const auto& a, const auto& b) { return a.date < b.date; });
  if(!r.empty())
  {
    const TimeVal first = r.front().date;
    for(auto& m : r)
      m.date = m.date - first;
  }
  return r;
}
}

bool canRead(const QMimeData& mime)
{
  return mime.hasFormat(score::mime::timedmessages())
         || mime.hasFormat(score::mime::messagelist()) || mime.hasFormat(score::mime::scenariodata());
}

DatedMessages fromMimeData(const QMimeData& mime)
{
  DatedMessages r;
  if(mime.hasFormat(score::mime::timedmessages()))
  {
    const rapidjson::Document doc = readJson(mime.data(score::mime::timedmessages()));
    if(!doc.IsObject() || !doc.HasMember("Addresses") || !doc.HasMember("Messages"))
      return r;
    const auto lanes = JsonValue{doc["Addresses"]}.to<std::vector<Lane>>();
    const auto list = JsonValue{doc["Messages"]}.to<std::vector<TimedMessage>>();
    r.reserve(list.size());
    for(const auto& m : list)
      if(auto l = ossia::find_if(lanes, [&](const Lane& l) { return l.id == m.lane; });
         l != lanes.end())
        r.push_back({m.date, State::Message{l->address, m.value}, l->kind, l->muted});
  }
  else if(mime.hasFormat(score::mime::messagelist()))
  {
    for(auto& m : Mime<State::MessageList>::Deserializer{mime}.deserialize())
      r.push_back({TimeVal::zero(), std::move(m), {}});
  }
  else if(mime.hasFormat(score::mime::scenariodata()))
  {
    r = fromScenario(mime.data(score::mime::scenariodata()));
  }
  return r;
}

static bool copiedFrom(const QMimeData& mime, const score::DocumentContext& ctx)
{
  for(const auto format : {score::mime::timedmessages(), score::mime::scenariodata()})
  {
    if(!mime.hasFormat(format))
      continue;
    const auto doc = readJson(mime.data(format));
    if(!doc.IsObject())
      return false;
    const auto it = doc.FindMember("OriginDocument");
    return it != doc.MemberEnd() && it->value.IsString()
           && QString::fromUtf8(it->value.GetString())
                  == score::IDocument::copyOrigin(ctx.document);
  }
  return false;
}

DatedMessages fromMimeData(const QMimeData& mime, const score::DocumentContext& to)
{
  auto r = fromMimeData(mime);
  if(ossia::any_of(r, [](const auto& m) { return m.message.address.address.anchored(); })
     && !copiedFrom(mime, to))
    for(auto& m : r)
      m.message.address.address.anchor.reset();
  return r;
}

namespace
{
constexpr double takeRate = 48000.;
}

QByteArray toValueTake(const ProcessModel& p, int32_t lane, TimeVal length)
{
  constexpr double flicks = ossia::flicks_per_second<double>;
  std::vector<Process::ValueTakeEvent> events;
  for(const auto& m : p.messages())
    if(m.lane == lane)
      events.push_back(
          {std::llround(double(m.date.impl) * takeRate / flicks), &m.value});
  Process::ValueTakeHeader h;
  h.rate = takeRate;
  h.frames = std::llround(double(length.impl) * takeRate / flicks);
  if(!events.empty())
    h.frames = std::max(h.frames, events.back().frame + 1);
  return QByteArray::fromStdString(Process::valueTakeJson(h, events));
}

DatedMessages fromValueTake(
    const QByteArray& json, const State::AddressAccessor& addr, TimeVal start)
{
  DatedMessages r;
  const auto take = Process::readValueTake(
      std::string_view{json.constData(), std::size_t(json.size())});
  if(!take || !(take->header.rate > 0.))
    return r;
  double flicks = ossia::flicks_per_second<double> / take->header.rate;
  if(take->header.tempo > 0.)
    flicks *= take->header.tempo / ossia::root_tempo;
  r.reserve(take->events.size());
  for(const auto& [frame, value] : take->events)
    r.push_back(
        {TimeVal{start.impl + std::llround(double(frame) * flicks)},
         State::Message{addr, value},
         {}});
  return r;
}
}
