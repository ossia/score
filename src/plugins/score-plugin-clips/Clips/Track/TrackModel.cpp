#include "TrackModel.hpp"

#include <Process/Dataflow/CableCopy.hpp>
#include <Process/Dataflow/PortSerialization.hpp>
#include <Process/LiveTake.hpp>
#include <Process/Preset.hpp>
#include <Process/ProcessMetadata.hpp>
#include <Process/TimeValueSerialization.hpp>

#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/IntervalDurations.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>

#include <Clips/ClipPorts.hpp>
#include <Clips/Commands/Edit.hpp>
#include <Clips/Launcher/LanePorts.hpp>
#include <Clips/Track/Copy.hpp>

#include <score/document/DocumentContext.hpp>
#include <score/model/EntityMapSerialization.hpp>
#include <score/model/EntitySerialization.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>
#include <score/tools/Bind.hpp>

#include <ossia/detail/algorithms.hpp>

#include <algorithm>
#include <tuple>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Clips::Track::Model)

namespace Clips::Track
{
Model::Model(
    const TimeVal& duration, const Id<Process::ProcessModel>& id,
    const score::DocumentContext& ctx, QObject* parent)
    : Process::ProcessModel{duration, id, "Track", parent}
    , m_context{ctx}
{
  metadata().setInstanceName(*this);
  init();
}

Model::~Model() = default;

std::optional<int64_t> Model::pictureRank(const QObject& object) const noexcept
{
  const auto clip = qobject_cast<const TrackClip*>(&object);
  if(!clip)
    return std::nullopt;
  return (int64_t{clip->layer()} << 32) + clip->id_val();
}

void Model::init()
{
  m_userPorts.attach();

  for(auto& clip : clips)
    on_clipAdded(clip);
  clips.mutable_added.connect<&Model::on_clipAdded>(this);
  if(m_armed)
    Process::RecordArm::instance().setHost(*this, true);
}

void Model::on_clipAdded(TrackClip& clip)
{
  con(*this, &Process::ProcessModel::resetExecution, &clip.clip(),
      &ClipModel::resetExecution);
  con(clip.metadata(), &score::ModelMetadata::NameChanged, this,
      &Model::contentsChanged);
  con(clip.metadata(), &score::ModelMetadata::ColorChanged, this,
      &Model::contentsChanged);
  con(clip.clip(), &ClipModel::contentChanged, this, &Model::contentsChanged);
  for(const bool input : {true, false})
  {
    const auto ports = portsInClips(m_userPorts, input);
    for(int i = 0; i < std::ssize(ports); i++)
      addPort(clip.clip(), *ports[i], ports[i]->name(), i, m_context);
  }
  for(const Process::Outlet* o : m_userPorts.outlets())
    if(!isInClips(*o))
      addPort(clip.clip(), *o, o->name(), 0, m_context);
}

Model& Model::Ports::track() const noexcept
{
  return static_cast<Model&>(m_process);
}

bool Model::Ports::canAdd(bool input, Process::PortType type) const noexcept
{
  if(type == Process::PortType::Audio && !input)
    return ossia::none_of(outlets(), [](auto* p) {
      return p->type() == Process::PortType::Audio;
    });
  return input || type == Process::PortType::Message
         || ForwardedOutlets::canAdd(input, type);
}

std::vector<Process::Port*> Model::Ports::counterparts(const Process::Port& port) const
{
  std::vector<Process::Port*> res;
  for(auto& clip : track().clips)
    if(const auto inner = findPort(clip.clip(), port, track().m_context))
      res.push_back(inner);
  return res;
}

const Process::Inlet*
Model::Ports::output(const QObject& inside, Process::PortType type) const noexcept
{
  const auto clip = clipAround(inside);
  return clip ? Clips::output(*clip, type) : nullptr;
}

std::vector<Process::UserPorts::NewPort>
Model::Ports::newInletsFor(const QObject& inside) const
{
  auto res = ForwardedOutlets::newInletsFor(inside);
  offerFade(res, inside);
  return res;
}

std::vector<Process::UserPorts::NewPort>
Model::Ports::newOutletsFor(const QObject&) const
{
  std::vector<NewPort> res;
  const auto offer = [&](Process::PortType type) {
    if(canAdd(false, type))
      res.push_back({Process::portTypeKey(type), [this, type] {
        return makeAdd(false, type, {});
      }});
  };
  for(const auto type : Launcher::LanePorts::types)
    offer(type);
  offer(Process::PortType::Message);
  return res;
}

bool Model::Ports::canAddFor(
    const QObject&, bool input, Process::PortType type) const noexcept
{
  return canAdd(input, type);
}

QByteArray Model::Ports::saveCounterpart(const Process::Port& port) const
{
  return saveInClips(
      track().clips, port, track().m_context, [](const TrackClip&) { return true; });
}

void Model::Ports::loadCounterpart(bool input, int, const QByteArray& data)
{
  loadInClips(track().clips, input, data, track().m_context);
}

void Model::Ports::inserted(Process::Port& port)
{
  auto& self = track();
  connect(&port, &Process::Port::nameChanged, &self, [this, &port](const QString& n) {
    for(const auto inner : counterparts(port))
      inner->setName(n);
  });
  const auto all
      = portsInClips(*this, qobject_cast<const Process::Inlet*>(&port) != nullptr);
  const int position = int(ossia::find(all, &port) - all.begin());
  for(auto& clip : self.clips)
    addPort(clip.clip(), port, port.name(), position, self.m_context);
}

void Model::Ports::removed(Process::Port& port)
{
  auto& self = track();
  QObject::disconnect(&port, nullptr, &self, nullptr);
  for(auto& clip : self.clips)
    removePort(clip.clip(), port, self.m_context);
}

QString Model::prettyName() const noexcept
{
  return tr("Track");
}

std::vector<TrackClip*> Model::clipsByDate() const
{
  std::vector<TrackClip*> res;
  res.reserve(clips.size());
  for(auto& clip : clips)
    res.push_back(&clip);
  std::ranges::sort(res, {}, [](const TrackClip* c) {
    return std::tuple{c->start(), c->layer(), c->id().val()};
  });
  return res;
}

QString Model::kind() const
{
  const TrackClip* first{};
  for(const auto& clip : clips)
    if(clip.clip().firstProcess()
       && (!first || clip.id().val() < first->id().val()))
      first = &clip;
  return first ? first->clip().firstProcess()->prettyShortName() : QString{};
}

void Model::setLane(const QString& lane)
{
  if(m_lane == lane)
    return;
  m_lane = lane;
  laneChanged(lane);
}

void Model::setArmed(bool b)
{
  if(b != m_armed)
  {
    m_armed = b;
    Process::RecordArm::instance().setHost(*this, b);
    armedChanged(b);
  }
}

TimeVal Model::contentDuration() const noexcept
{
  TimeVal end = TimeVal::zero();
  for(const auto& clip : clips)
    end = std::max(end, clip.end());
  return end;
}

std::optional<Process::MagneticInfo>
Model::magneticPosition(const QObject* o, const TimeVal t) const noexcept
{
  std::optional<Process::MagneticInfo> res;
  const auto closer = [&](TimeVal d) {
    if(!res || std::abs(d.impl - t.impl) < std::abs(res->time.impl - t.impl))
      res = Process::MagneticInfo{d, true};
  };
  // Clips move with those selected in the other tracks: not towards themselves.
  const bool withClips = qobject_cast<const Model*>(o);
  for(const auto& clip : clips)
  {
    if(&clip == o || (withClips && clip.selection.get()))
      continue;
    closer(clip.start());
    closer(clip.end());
  }
  return res;
}

void Model::setDurationAndScale(const TimeVal& newDuration) noexcept
{
  if(duration() > TimeVal::zero())
  {
    const double scale = newDuration / duration();
    for(auto& clip : clips)
    {
      auto p = clip.placement();
      p.start = p.start * scale;
      p.settings.contentStart = p.settings.contentStart * scale;
      p.settings.length = p.settings.length * scale;
      for(auto t :
          {&p.settings.loopStart, &p.settings.loopLength, &p.settings.fadeIn, &p.settings.fadeOut, &p.settings.fadeInBefore,
           &p.settings.fadeInAfter, &p.settings.fadeOutBefore, &p.settings.fadeOutAfter})
        *t = *t * scale;

      const auto d = clip.clip().contentDuration() * scale;
      clip.clip().endEvent().setDate(d);
      clip.clip().endTimeSync().setDate(d);
      Scenario::IntervalDurations::Algorithms::scaleAllDurations(clip.content(), d);
      for(auto& proc : clip.content().processes)
        proc.setParentDuration(ExpandMode::Scale, d);
      Scenario::scaleSceneMarkers(clip.content(), scale);
      clip.setPlacement(p);
    }
    clipsChanged();
  }
  setDuration(newDuration);
}

void Model::setDurationAndGrow(const TimeVal& newDuration) noexcept
{
  setDuration(newDuration);
}

void Model::setDurationAndShrink(const TimeVal& newDuration) noexcept
{
  setDuration(newDuration);
}

Selection Model::selectableChildren() const noexcept
{
  Selection s;
  for(auto& clip : clips)
    s.append(clip);
  return s;
}

Selection Model::selectedChildren() const noexcept
{
  Selection s;
  for(auto& clip : clips)
    if(clip.selection.get())
      s.append(clip);
  return s;
}

void Model::setSelection(const Selection& s) const noexcept
{
  for(auto& clip : clips)
    clip.selection.set(s.contains(&clip));
}

void Model::ancestorStartDateChanged()
{
  for(auto& clip : clips)
    clip.content().ancestorStartDateChanged();
}

void Model::ancestorTempoChanged()
{
  for(auto& clip : clips)
    clip.content().ancestorTempoChanged();
}

Edit Model::presetEdit(const Process::Preset& preset, PresetCables cables) const
{
  const auto copy = readJson(preset.data);
  if(!isCopy(copy))
    return {};

  EditBuilder edit{m_context};
  loadCopy(edit, *this, keepSame(edit, *this, copy, cables), TimeVal::zero(), true);
  auto res = edit.finish();
  if(cables == PresetCables::OfHost)
    res.forgetCables();
  return res;
}

void Model::loadPreset(const Process::Preset& preset)
{
  presetEdit(preset).redo(m_context);
}

Process::Preset Model::savePreset() const noexcept
{
  Process::Preset p;
  p.name = this->metadata().getName();
  p.key = {this->concreteKey(), {}};

  JSONReader r;
  copyClips(r, clipsByDate(), TimeVal::zero());
  p.data = r.toByteArray();
  return p;
}
}

template <>
void DataStreamReader::read(const Clips::Track::Model& proc)
{
  proc.m_userPorts.write(*this);
  m_stream << proc.m_lane << proc.m_armed << (int32_t)proc.clips.size();
  for(const auto* clip : Clips::byId(proc))
    readFrom(*clip);
  insertDelimiter();
}

template <>
void DataStreamWriter::write(Clips::Track::Model& proc)
{
  proc.m_userPorts.load(*this);
  int32_t n = 0;
  m_stream >> proc.m_lane >> proc.m_armed >> n;
  for(; n-- > 0;)
    proc.clips.add(new Clips::TrackClip{*this, proc.m_context, &proc});
  checkDelimiter();
}

template <>
void JSONReader::read(const Clips::Track::Model& proc)
{
  proc.m_userPorts.write(*this);
  if(!proc.m_lane.isEmpty())
    obj["Lane"] = proc.m_lane;
  if(proc.m_armed)
    obj["Armed"] = proc.m_armed;
  obj["Clips"] = Clips::byId(proc);
}

template <>
void JSONWriter::write(Clips::Track::Model& proc)
{
  proc.m_userPorts.load(*this);
  if(auto v = obj.tryGet("Lane"))
    proc.m_lane = v->toString();
  if(auto v = obj.tryGet("Armed"))
    proc.m_armed = v->toBool();
  for(const auto& json : obj["Clips"].toArray())
  {
    JSONObject::Deserializer s{json};
    proc.clips.add(new Clips::TrackClip{s, proc.m_context, &proc});
  }
}
