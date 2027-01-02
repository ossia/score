#include "MessagesModel.hpp"

#include <Messages/MessagesCommands.hpp>

#include <State/Message.hpp>
#include <State/ValueSerialization.hpp>

#include <Process/DurationHolder.hpp>
#include <Process/Preset.hpp>
#include <Process/TimeValueSerialization.hpp>

#include <LocalTree/ScriptableReference.hpp>

#include <score/document/DocumentInterface.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>
#include <score/tools/Bind.hpp>
#include <score/tools/std/Optional.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/math.hpp>

#include <cmath>
#include <wobjectimpl.h>

#include <algorithm>
W_OBJECT_IMPL(Messages::ProcessModel)

SCORE_SERALIZE_DATASTREAM_DEFINE(Messages::Lane)
SCORE_SERALIZE_DATASTREAM_DEFINE(Messages::TimedMessage)
SCORE_SERALIZE_DATASTREAM_DEFINE(Messages::Change)

namespace Messages
{
namespace
{
//! Takes `out` (places before) from the list and puts `in` (places after) in
//! it, moving each element once at most
template <typename Index, typename T>
void exchangeIn(
    std::vector<T>& list, const std::vector<std::pair<Index, T>>& out,
    const std::vector<std::pair<Index, T>>& in)
{
  if(!out.empty())
  {
    auto write = list.begin() + out.front().first;
    auto read = write;
    auto next = out.begin();
    for(; read != list.end(); ++read)
    {
      if(next != out.end() && read - list.begin() == next->first)
        ++next;
      else
        *write++ = std::move(*read);
    }
    SCORE_ASSERT(next == out.end());
    list.erase(write, list.end());
  }
  if(!in.empty())
  {
    auto left = int64_t(list.size());
    list.resize(list.size() + in.size());
    auto place = int64_t(list.size());
    for(auto next = in.rbegin(); next != in.rend(); ++next)
    {
      SCORE_ASSERT(next->first < place);
      while(place - 1 > next->first)
        list[--place] = std::move(list[--left]);
      list[--place] = next->second;
    }
    SCORE_ASSERT(place == left);
  }
}
}

ProcessModel::ProcessModel(
    const TimeVal& duration, const Id<Process::ProcessModel>& id, QObject* parent)
    : Process::
          ProcessModel{duration, id, Metadata<ObjectKey_k, ProcessModel>::get(), parent}
{
  metadata().setInstanceName(*this);
}

ProcessModel::~ProcessModel() = default;

QString ProcessModel::prettyName() const noexcept
{
  if(m_lanes.size() == 1)
    return m_lanes.front().address.toString_unsafe();
  return tr("Messages");
}

int ProcessModel::laneIndex(int32_t id) const noexcept
{
  const auto it = m_laneIndex.find(id);
  return it != m_laneIndex.end() ? it->second : -1;
}

const Lane* ProcessModel::lane(int32_t id) const noexcept
{
  const int i = laneIndex(id);
  return i >= 0 ? &m_lanes[i] : nullptr;
}

const Lane* ProcessModel::lane(const State::AddressAccessor& addr) const noexcept
{
  const auto it = ossia::find_if(m_lanes, [&](const Lane& l) { return l.address == addr; });
  return it != m_lanes.end() ? &*it : nullptr;
}

int32_t ProcessModel::freeLaneId() const noexcept
{
  int32_t id = 0;
  for(const auto& l : m_lanes)
    id = std::max(id, l.id + 1);
  return id;
}

int64_t ProcessModel::firstAt(TimeVal date) const noexcept
{
  return std::lower_bound(
             m_messages.begin(), m_messages.end(), date,
             [](const TimedMessage& m, TimeVal d) { return m.date < d; })
         - m_messages.begin();
}

TimeVal ProcessModel::playedEnd() const noexcept
{
  if(loops())
    return startOffset() + loopDuration();
  const auto* holder = dynamic_cast<const Process::DurationHolder*>(parent());
  return startOffset() + (holder ? holder->latestEnd() : duration());
}

std::vector<TimeVal> ProcessModel::dates() const
{
  std::vector<TimeVal> r;
  for(const auto& m : m_messages)
    if(r.empty() || r.back() != m.date)
      r.push_back(m.date);
  return r;
}

State::MessageList ProcessModel::stateAt(TimeVal date) const
{
  State::MessageList r;
  for(auto i = std::size_t(firstAt(date));
      i < m_messages.size() && m_messages[i].date == date; i++)
    if(const auto* l = lane(m_messages[i].lane))
      r.push_back(State::Message{l->address, m_messages[i].value});
  return r;
}

void ProcessModel::indexLanes()
{
  m_laneIndex.clear();
  m_laneIndex.reserve(m_lanes.size());
  for(std::size_t i = 0; i < m_lanes.size(); i++)
    m_laneIndex[m_lanes[i].id] = int32_t(i);
}

void ProcessModel::exchange(
    const std::vector<std::pair<int32_t, Lane>>& lanesOut,
    const std::vector<std::pair<int32_t, Lane>>& lanesIn,
    const std::vector<std::pair<int64_t, TimedMessage>>& out,
    const std::vector<std::pair<int64_t, TimedMessage>>& in)
{
  const bool lanes = !lanesOut.empty() || !lanesIn.empty();
  if(lanes)
  {
    exchangeIn(m_lanes, lanesOut, lanesIn);
    indexLanes();
  }
  exchangeIn(m_messages, out, in);

  if(lanes)
  {
    lanesChanged();
    prettyNameChanged();
  }
  if(!out.empty() || !in.empty())
  {
    notifyMessages();
  }
}

void ProcessModel::notifyMessages()
{
  const bool selected = !m_selected.empty();
  m_selected.clear();
  messagesChanged();
  contentDurationChanged();
  if(selected)
    selectedMessagesChanged();
}

void ProcessModel::selectMessages(std::vector<int64_t> places)
{
  std::sort(places.begin(), places.end());
  places.erase(std::unique(places.begin(), places.end()), places.end());
  std::erase_if(places, [&](int64_t i) { return !ossia::valid_index(i, m_messages); });
  if(places == m_selected)
    return;
  m_selected = std::move(places);
  selectedMessagesChanged();
}

void ProcessModel::setLastSent(Sent s)
{
  if(s == m_sent)
    return;
  m_sent = std::move(s);
  lastSentChanged();
}

void ProcessModel::apply(const Change& c)
{
  exchange(c.lanesRemoved, c.lanesAdded, c.removed, c.added);
}

void ProcessModel::revert(const Change& c)
{
  exchange(c.lanesAdded, c.lanesRemoved, c.added, c.removed);
}

void ProcessModel::setContent(
    std::vector<Lane> lanes, std::vector<TimedMessage> messages)
{
  m_lanes = std::move(lanes);
  indexLanes();
  std::erase_if(messages, [&](const TimedMessage& m) {
    return laneIndex(m.lane) < 0 || !m.value.valid();
  });
  std::stable_sort(
      messages.begin(), messages.end(),
      [](const TimedMessage& a, const TimedMessage& b) { return a.date < b.date; });
  m_messages = std::move(messages);

  lanesChanged();
  prettyNameChanged();
  notifyMessages();
}

void ProcessModel::forEachAddress(
    const std::function<void(const State::AddressAccessor&)>& f) const
{
  for(const auto& l : m_lanes)
    f(l.address);
}

void ProcessModel::mapAddresses(const LocalTree::AddressMapping& map)
{
  bool changed = false;
  for(auto& l : m_lanes)
    if(auto next = map(l.address);
       next && (*next != l.address || next->address.anchor != l.address.address.anchor))
    {
      l.address = std::move(*next);
      changed = true;
    }
  if(!changed)
    return;
  lanesChanged();
  prettyNameChanged();
}

score::Command*
ProcessModel::changeAddresses(const LocalTree::AddressMapping& map) const
{
  Change c;
  auto lanes = m_lanes;
  for(int32_t i = 0; i < std::ssize(lanes); i++)
  {
    const auto next = map(lanes[i].address);
    if(!next || *next == lanes[i].address
       || ossia::any_of(lanes, [&](const Lane& l) { return l.address == *next; }))
      continue;
    c.lanesRemoved.emplace_back(i, lanes[i]);
    lanes[i].address = *next;
    c.lanesAdded.emplace_back(i, lanes[i]);
  }
  return c.empty() ? nullptr : new EditMessages{*this, std::move(c)};
}

QString ProcessModel::holderName() const
{
  return metadata().getName();
}

void ProcessModel::onAddressesChanged(QObject& receiver, std::function<void()> f)
{
  con(*this, &ProcessModel::lanesChanged, &receiver, std::move(f));
}

void ProcessModel::forEachValue(
    const std::function<
        void(int64_t, const State::AddressAccessor&, const ossia::value&)>& f) const
{
  for(int64_t i = 0; i < std::ssize(m_messages); i++)
    if(const auto* l = lane(m_messages[i].lane))
      f(i, l->address, m_messages[i].value);
}

void ProcessModel::setValues(const PlacedValues& values)
{
  for(const auto& [i, v] : values)
    if(ossia::valid_index(i, m_messages))
      m_messages[i].value = v;
  messagesChanged();
}

TimeVal ProcessModel::contentDuration() const noexcept
{
  if(m_messages.empty())
    return duration();
  return std::max(duration(), TimeVal{m_messages.back().date.impl + 1});
}

void ProcessModel::setDurationAndScale(const TimeVal& newDuration) noexcept
{
  const auto before = duration().impl;
  if(before > 0 && newDuration.impl > 0 && before != newDuration.impl
     && !m_messages.empty())
  {
    const double ratio = double(newDuration.impl) / double(before);
    for(auto& m : m_messages)
      m.date.impl = std::llround(double(m.date.impl) * ratio);
    setDuration(newDuration);
    notifyMessages();
    return;
  }
  setDuration(newDuration);
}

void ProcessModel::setDurationAndGrow(const TimeVal& newDuration) noexcept
{
  setDuration(newDuration);
}

void ProcessModel::setDurationAndShrink(const TimeVal& newDuration) noexcept
{
  setDuration(newDuration);
}

std::optional<Process::MagneticInfo>
ProcessModel::magneticPosition(const QObject* o, const TimeVal t) const noexcept
{
  if(m_messages.empty())
    return {};
  const auto i = std::size_t(firstAt(t));
  if(i == m_messages.size())
    return Process::MagneticInfo{m_messages.back().date, true};
  const TimeVal after = m_messages[i].date;
  if(i > 0)
    if(const TimeVal before = m_messages[i - 1].date; t - before < after - t)
      return Process::MagneticInfo{before, true};
  return Process::MagneticInfo{after, true};
}
}

namespace
{
QString kindName(Messages::Kind k)
{
  return k == Messages::Kind::Event ? QStringLiteral("Event") : QStringLiteral("State");
}
}

template <>
SCORE_PLUGIN_AUTOMATION_EXPORT void DataStreamReader::read(const Messages::Lane& l)
{
  m_stream << l.address << l.id << quint8(l.kind) << l.muted << l.provisional;
}

template <>
SCORE_PLUGIN_AUTOMATION_EXPORT void DataStreamWriter::write(Messages::Lane& l)
{
  quint8 kind{};
  m_stream >> l.address >> l.id >> kind >> l.muted >> l.provisional;
  l.kind = kind == quint8(Messages::Kind::Event) ? Messages::Kind::Event
                                                 : Messages::Kind::State;
}

template <>
SCORE_PLUGIN_AUTOMATION_EXPORT void
DataStreamReader::read(const Messages::TimedMessage& m)
{
  m_stream << m.date << m.lane << m.value;
}

template <>
SCORE_PLUGIN_AUTOMATION_EXPORT void DataStreamWriter::write(Messages::TimedMessage& m)
{
  m_stream >> m.date >> m.lane >> m.value;
}

template <>
SCORE_PLUGIN_AUTOMATION_EXPORT void DataStreamReader::read(const Messages::Change& c)
{
  auto write = [&](const auto& list) {
    m_stream << qint64(list.size());
    for(const auto& [place, e] : list)
      m_stream << qint64(place) << e;
  };
  write(c.lanesRemoved);
  write(c.lanesAdded);
  write(c.removed);
  write(c.added);
  insertDelimiter();
}

template <>
SCORE_PLUGIN_AUTOMATION_EXPORT void DataStreamWriter::write(Messages::Change& c)
{
  auto read = [&](auto& list) {
    qint64 n{};
    m_stream >> n;
    list.resize(n);
    for(auto& [place, e] : list)
    {
      qint64 p{};
      m_stream >> p >> e;
      place = p;
    }
  };
  read(c.lanesRemoved);
  read(c.lanesAdded);
  read(c.removed);
  read(c.added);
  checkDelimiter();
}

template <>
SCORE_PLUGIN_AUTOMATION_EXPORT void JSONReader::read(const Messages::Lane& l)
{
  stream.StartObject();
  obj["Id"] = l.id;
  obj["Address"] = l.address;
  obj["Kind"] = kindName(l.kind);
  if(l.muted)
    obj["Muted"] = true;
  if(l.provisional)
    obj["Provisional"] = true;
  stream.EndObject();
}

template <>
SCORE_PLUGIN_AUTOMATION_EXPORT void JSONWriter::write(Messages::Lane& l)
{
  l.id = obj["Id"].toInt();
  l.address <<= obj["Address"];
  if(auto k = obj.tryGet("Kind"); k && k->toString() == kindName(Messages::Kind::Event))
    l.kind = Messages::Kind::Event;
  if(auto m = obj.tryGet("Muted"))
    l.muted = m->toBool();
  if(auto p = obj.tryGet("Provisional"))
    l.provisional = p->toBool();
}

template <>
SCORE_PLUGIN_AUTOMATION_EXPORT void JSONReader::read(const Messages::TimedMessage& m)
{
  stream.StartArray();
  readFrom(m.date);
  stream.Int(m.lane);
  readFrom(m.value);
  stream.EndArray();
}

template <>
SCORE_PLUGIN_AUTOMATION_EXPORT void JSONWriter::write(Messages::TimedMessage& m)
{
  if(!base.IsArray() || base.Size() != 3)
    return;
  m.date <<= JsonValue{base[0]};
  m.lane = JsonValue{base[1]}.toInt();
  m.value <<= JsonValue{base[2]};
}

template <>
void DataStreamReader::read(const Messages::ProcessModel& p)
{
  m_stream << p.m_lanes << p.m_messages;
  insertDelimiter();
}

template <>
void DataStreamWriter::write(Messages::ProcessModel& p)
{
  m_stream >> p.m_lanes >> p.m_messages;
  p.indexLanes();
  checkDelimiter();
}

template <>
void JSONReader::read(const Messages::ProcessModel& p)
{
  obj["Addresses"] = p.m_lanes;
  obj["Messages"] = p.m_messages;
}

template <>
void JSONWriter::write(Messages::ProcessModel& p)
{
  std::vector<Messages::Lane> lanes;
  std::vector<Messages::TimedMessage> messages;
  lanes <<= obj["Addresses"];
  messages <<= obj["Messages"];
  p.setContent(std::move(lanes), std::move(messages));
}

namespace Messages
{
void ProcessModel::loadPreset(const Process::Preset& preset)
{
  const rapidjson::Document doc = readJson(preset.data);
  JSONWriter wr{doc};
  std::vector<Lane> lanes;
  std::vector<TimedMessage> messages;
  if(auto l = wr.obj.tryGet("Addresses"))
    lanes <<= *l;
  if(auto m = wr.obj.tryGet("Messages"))
    messages <<= *m;
  const auto& ctx = score::IDocument::documentContext(*this);
  for(auto& lane : lanes)
  {
    lane.address.address.anchor.reset();
    LocalTree::anchor(lane.address, ctx);
  }
  setContent(std::move(lanes), std::move(messages));
}

Process::Preset ProcessModel::savePreset() const noexcept
{
  Process::Preset p;
  p.name = metadata().getName();
  p.key = {concreteKey(), {}};

  JSONReader r;
  r.stream.StartObject();
  r.obj["Addresses"] = m_lanes;
  r.obj["Messages"] = m_messages;
  r.stream.EndObject();
  p.data = r.toByteArray();
  return p;
}
}
