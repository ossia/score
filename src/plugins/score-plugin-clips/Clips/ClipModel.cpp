#include "ClipModel.hpp"

#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Process.hpp>
#include <Process/Style/Volume.hpp>
#include <Process/TimeValueSerialization.hpp>

#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/IntervalDurations.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>

#include <Clips/ClipPorts.hpp>
#include <Clips/Track/TrackClip.hpp>

#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>
#include <score/tools/Bind.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/math.hpp>
#include <ossia/editor/scenario/clip.hpp>
#include <ossia/math/safe_math.hpp>

#include <algorithm>

#include <cmath>
#include <wobjectimpl.h>
W_OBJECT_IMPL(Clips::ClipModel)

namespace Clips
{
TimeVal ContentLoop::fold(TimeVal date) const noexcept
{
  return TimeVal{ossia::clip_loop{start.impl, end.impl}.fold(date.impl)};
}

ContentLoop ClipSettings::loop(TimeVal contentDuration) const noexcept
{
  const auto l = ossia::clip_loop::of(
      {.loop_start = loopStart, .loop_length = loopLength}, contentDuration.impl);
  return {TimeVal{l.begin}, TimeVal{l.end}};
}

ClipSettings ClipSettings::bounded() const noexcept
{
  constexpr auto zero = TimeVal::zero();
  ClipSettings s = *this;
  for(auto t : {&s.length, &s.loopStart, &s.loopLength, &s.fadeIn, &s.fadeOut, &s.fadeInBefore, &s.fadeInAfter,
                &s.fadeOutBefore, &s.fadeOutAfter})
    *t = std::max(*t, zero);

  if(s.loopLength == zero)
    s.loopStart = zero;

  // A fade that goes on past the other end takes the room there is.
  const auto in = s.fadeIn + s.fadeInAfter;
  const auto out = s.fadeOut + s.fadeOutBefore;
  s.fadeOut = std::min(s.fadeOut, s.length);
  if(s.fadeInAfter > zero)
  {
    s.fadeIn = std::min(in, s.length - s.fadeOut);
    s.fadeInAfter = in - s.fadeIn;
  }
  else
  {
    s.fadeIn = std::min(s.fadeIn, s.length);
  }
  if(s.fadeOutBefore > zero)
  {
    s.fadeOut = std::min(out, s.length - s.fadeIn);
    s.fadeOutBefore = out - s.fadeOut;
  }
  else
  {
    s.fadeOut = std::min(s.fadeOut, s.length - s.fadeIn);
  }
  const auto bend = [](double b) { return b >= -1. && b <= 1. ? b : b > 1. ? 1. : -1.; };
  s.fadeInBend = bend(s.fadeInBend);
  s.fadeOutBend = bend(s.fadeOutBend);
  if(s.fadeIn + s.fadeInAfter == zero)
  {
    s.fadeInBefore = zero;
    s.fadeInBend = 0.;
  }
  if(s.fadeOut + s.fadeOutBefore == zero)
  {
    s.fadeOutAfter = zero;
    s.fadeOutBend = 0.;
  }
  s.gain = Process::boundedVolume(s.gain);
  s.crossfade &= s.fadeIn > zero;
  return s;
}

double ClipSettings::fadePower(double bend) noexcept
{
  return bend == 0. ? 1. : std::pow(16., -bend);
}

ClipSettings ClipSettings::part(TimeVal from, TimeVal to) const noexcept
{
  constexpr auto zero = TimeVal::zero();
  ClipSettings s = *this;
  s.length = to - from;
  // `gone`: on the side where the gain is zero
  const auto cut
      = [&](TimeVal& fade, TimeVal& gone, TimeVal& further, TimeVal skipped) {
    const auto left = fade + further - skipped;
    if(left <= zero)
    {
      fade = gone = further = zero;
      return;
    }
    gone = gone + skipped;
    fade = std::min(left, s.length);
    further = left - fade;
  };
  cut(s.fadeIn, s.fadeInBefore, s.fadeInAfter, from);
  cut(s.fadeOut, s.fadeOutAfter, s.fadeOutBefore, length - to);
  s.crossFades();
  return s;
}

void ClipSettings::crossFades() noexcept
{
  const auto both = std::min(fadeIn + fadeOut - length, fadeOut);
  if(both <= TimeVal::zero())
    return;
  fadeOut = fadeOut - both;
  fadeOutBefore = fadeOutBefore + both;
}

ClipModel::ClipModel(
    const Id<ClipModel>& id, TimeVal contentDuration, const score::DocumentContext& ctx,
    QObject* parent)
    : IdentifiedObject{id, Metadata<ObjectKey_k, ClipModel>::get(), parent}
    , BaseScenarioContainer{ctx, this}
{
  setContentDuration(contentDuration);
  m_settings.length = contentDuration;
  init();
}

ClipModel::~ClipModel()
{
  // What it loses from here on is no change of a clip: its owner is going too
  content().processes.removed.disconnect<&ClipModel::on_processRemoved>(this);
}

void ClipModel::init()
{
  if(const auto outlet = content().outlet.get())
  {
    m_settings.gain = Process::boundedVolume(outlet->gain());
    outlet->setGain(m_settings.gain);
    con(*outlet, &Process::AudioOutlet::gainChanged, this, [this](double gain) {
      gain = Process::boundedVolume(gain);
      if(std::exchange(m_settings.gain, gain) != gain)
        settingsChanged();
    });
  }
  auto& processes = content().processes;
  for(auto& proc : processes)
    watch(proc);
  const auto& duration = content().duration;
  con(duration, &Scenario::IntervalDurations::speedChanged, &content(),
      &Scenario::IntervalModel::unplayedChanged);
  con(duration, &Scenario::IntervalDurations::defaultDurationChanged, &content(),
      &Scenario::IntervalModel::unplayedChanged);
  processes.mutable_added.connect<&ClipModel::on_processAdded>(this);
  processes.removed.connect<&ClipModel::on_processRemoved>(this);
}

void ClipModel::watch(Process::ProcessModel& proc)
{
  con(proc, &Process::ProcessModel::contentDurationChanged, this,
      &ClipModel::contentChanged);
  // What fades depends on the ports it has
  if(!proc.madeByParent())
    return;
  con(proc, &Process::ProcessModel::outletsChanged, this, &ClipModel::contentChanged);
  // What is cabled to the outputs leaves it.
  const auto watchInlets = [this, &proc] {
    for(const auto in : proc.inlets())
      connect(
          in, &Process::Port::cablesChanged, this, &ClipModel::contentChanged,
          Qt::UniqueConnection);
  };
  con(proc, &Process::ProcessModel::inletsChanged, this, watchInlets);
  watchInlets();
}

void ClipModel::on_processAdded(Process::ProcessModel& proc)
{
  watch(proc);
  contentChanged();
}

void ClipModel::on_processRemoved(const Process::ProcessModel&)
{
  contentChanged();
}

std::unique_ptr<ClipModel> ClipModel::clone(
    const ClipModel& source, const score::DocumentContext& ctx, QObject* parent)
{
  QByteArray data;
  {
    DataStream::Serializer s{&data};
    s.readFrom(source);
  }
  DataStream::Deserializer s{data};
  auto res = std::make_unique<ClipModel>(s, ctx, parent);
  forgetCables(*res);
  return res;
}

void forgetCables(const QObject& copy)
{
  for(auto port : copy.findChildren<Process::Port*>())
    while(!port->cables().empty())
      port->removeCable(Path<Process::Cable>{port->cables().back()});
}

void ClipModel::resetExecution()
{
  content().reset();
  content().executionEvent(Scenario::IntervalExecutionEvent::Finished);
}

const TimeVal& ClipModel::contentDuration() const noexcept
{
  return content().duration.defaultDuration();
}

void ClipModel::setContentDuration(const TimeVal& t)
{
  endEvent().setDate(t);
  endTimeSync().setDate(t);
  Scenario::IntervalDurations::Algorithms::changeAllDurations(content(), t);
  for(auto& proc : content().processes)
    proc.setParentDuration(ExpandMode::GrowShrink, t);
}

void ClipModel::setSettings(const ClipSettings& s)
{
  const auto n = s.bounded();
  if(n == m_settings)
    return;

  const bool shifted = n.contentStart != m_settings.contentStart;
  const bool changedGain = n.gain != m_settings.gain;
  m_settings = n;
  if(const auto outlet = content().outlet.get(); outlet && changedGain)
    outlet->setGain(n.gain);
  settingsChanged();
  if(shifted)
    content().ancestorStartDateChanged();
  content().unplayedChanged();
}

ContentLoop ClipModel::loop(const ClipSettings& s) const noexcept
{
  const auto whole = contentDuration();
  if(!s.hasLoop() && !qobject_cast<const TrackClip*>(parent()) && !s.length.infinite())
  {
    const auto end = s.contentStart + s.length * content().duration.speed();
    if(s.contentStart >= TimeVal::zero() && end <= whole && end > s.contentStart)
      return {s.contentStart, end};
  }
  return s.loop(whole);
}

void ClipModel::setLoop(ClipSettings& s, ContentLoop l) const noexcept
{
  constexpr auto zero = TimeVal::zero();
  const auto whole = contentDuration();
  s.loopStart = s.loopLength = zero;
  l.start = std::max(l.start, zero);
  l.end = std::min(l.end, whole);
  if(l.end <= l.start || l == loop(s))
    return;
  s.loopStart = l.start;
  s.loopLength = l.length();
  if(!qobject_cast<const TrackClip*>(parent()))
    s.length = firstPass(s);
}

void ClipModel::startLooping(ClipSettings& s) const noexcept
{
  if(std::exchange(s.end, EndMode::Loop) != EndMode::Loop && !s.hasLoop()
     && qobject_cast<const TrackClip*>(parent()))
    setLoop(
        s, {s.contentStart, s.contentStart + s.length * content().duration.speed()});
}

TimeVal ClipModel::firstPass(const ClipSettings& s) const noexcept
{
  const double speed = content().duration.speed();
  if(s.end == EndMode::Loop && s.hasLoop() && speed > 0.)
  {
    const auto l = s.loop(contentDuration());
    return std::max(l.end - l.fold(s.contentStart), l.length()) * (1. / speed);
  }
  return s.length.infinite() ? contentDuration() : s.length;
}

bool ClipModel::isCue() const noexcept
{
  return !firstProcess() && !startState().empty();
}

const Process::ProcessModel* ClipModel::firstProcess() const noexcept
{
  for(const auto& proc : content().processes)
    if(!proc.madeByParent())
      return &proc;
  return nullptr;
}

bool ClipModel::canFade() const noexcept
{
  const auto& processes = content().processes;
  return !firstProcess() || fadePort(*this)
         || ossia::any_of(processes, [](const Process::ProcessModel& proc) {
              return !proc.madeByParent() && ossia::any_of(proc.outlets(), [](const Process::Outlet* o) {
                return o->type() != Process::PortType::Message
                       && o->type() != Process::PortType::Midi
                       && o->type() != Process::PortType::Geometry;
              });
            });
}

TimeVal ClipModel::contentShift() const noexcept
{
  const auto placed = qobject_cast<const TrackClip*>(parent());
  return (placed ? placed->start() : TimeVal::zero()) - m_settings.contentStart;
}

std::optional<TimeVal> ClipModel::dateAround(TimeVal date) const noexcept
{
  const auto placed = qobject_cast<const TrackClip*>(parent());
  const double speed = content().duration.speed();
  if(!placed || !(speed > 0.))
    return std::nullopt;
  return placed->start()
         + TimeVal{std::llround(double((date - m_settings.contentStart).impl) / speed)};
}

std::vector<std::pair<TimeVal, TimeVal>> ClipModel::unplayed() const
{
  const auto zero = TimeVal::zero();
  const auto whole = contentDuration();
  auto from = m_settings.contentStart;
  auto to = from + m_settings.length * content().duration.speed();
  if(m_settings.end == EndMode::Loop && whole > zero)
  {
    const auto l = m_settings.loop(whole);
    const auto start = l.fold(from);
    to = start + (to - from);
    // In a launcher it goes on until it is stopped.
    if(m_settings.hasLoop() && !qobject_cast<const TrackClip*>(parent()))
      to = std::max(to, l.end + l.length());
    from = start;
    if(to > l.end)
    {
      // It went back to the start of the loop
      const auto again = std::min(l.start + (to - l.end), l.end);
      std::vector<std::pair<TimeVal, TimeVal>> res;
      const auto add = [&](TimeVal a, TimeVal b) {
        if(b > a)
          res.emplace_back(a, b);
      };
      add(zero, std::min(from, l.start));
      add(again, from);
      add(l.end, whole);
      return res;
    }
  }
  std::vector<std::pair<TimeVal, TimeVal>> res;
  if(from > zero)
    res.emplace_back(zero, std::min(from, whole));
  if(to < whole)
    res.emplace_back(std::max(to, zero), whole);
  return res;
}
}

template <>
void DataStreamReader::read(const Clips::ClipModel& clip)
{
  readFrom(static_cast<const Scenario::BaseScenarioContainer&>(clip));
  const auto& s = clip.m_settings;
  m_stream << s.contentStart << s.length << s.loopStart << s.loopLength << s.fadeIn << s.fadeOut << s.fadeInBefore
           << s.fadeInAfter << s.fadeOutBefore << s.fadeOutAfter << s.fadeInBend
           << s.fadeOutBend << (int32_t)s.end << s.crossfade;
  insertDelimiter();
}

template <>
void DataStreamWriter::write(Clips::ClipModel& clip)
{
  writeTo(static_cast<Scenario::BaseScenarioContainer&>(clip));
  auto& s = clip.m_settings;
  int32_t end{};
  m_stream >> s.contentStart >> s.length >> s.loopStart >> s.loopLength >> s.fadeIn >> s.fadeOut >> s.fadeInBefore
      >> s.fadeInAfter >> s.fadeOutBefore >> s.fadeOutAfter >> s.fadeInBend
      >> s.fadeOutBend >> end >> s.crossfade;
  s.end = Clips::EndMode{end};
  checkDelimiter();
}

template <>
void JSONReader::read(const Clips::ClipModel& clip)
{
  readFrom(static_cast<const Scenario::BaseScenarioContainer&>(clip));
  const auto& s = clip.m_settings;
  obj["ContentStart"] = s.contentStart;
  obj["Length"] = s.length;
  const auto time = [&](std::string_view key, TimeVal t) {
    if(t != TimeVal::zero())
      obj[key] = t;
  };
  time("LoopStart", s.loopStart);
  time("LoopLength", s.loopLength);
  time("FadeIn", s.fadeIn);
  time("FadeOut", s.fadeOut);
  time("FadeInBefore", s.fadeInBefore);
  time("FadeInAfter", s.fadeInAfter);
  time("FadeOutBefore", s.fadeOutBefore);
  time("FadeOutAfter", s.fadeOutAfter);
  if(s.fadeInBend != 0.)
    obj["FadeInBend"] = s.fadeInBend;
  if(s.fadeOutBend != 0.)
    obj["FadeOutBend"] = s.fadeOutBend;
  if(s.end != Clips::EndMode::Stop)
    obj["End"] = (int)s.end;
  if(s.crossfade)
    obj["Crossfade"] = true;
}

template <>
void JSONWriter::write(Clips::ClipModel& clip)
{
  writeTo(static_cast<Scenario::BaseScenarioContainer&>(clip));
  auto& s = clip.m_settings;
  s.contentStart <<= obj["ContentStart"];
  s.length <<= obj["Length"];
  const auto time = [&](const std::string& key, TimeVal& t) {
    if(auto v = obj.tryGet(key))
      t <<= *v;
  };
  time("LoopStart", s.loopStart);
  time("LoopLength", s.loopLength);
  time("FadeIn", s.fadeIn);
  time("FadeOut", s.fadeOut);
  time("FadeInBefore", s.fadeInBefore);
  time("FadeInAfter", s.fadeInAfter);
  time("FadeOutBefore", s.fadeOutBefore);
  time("FadeOutAfter", s.fadeOutAfter);
  if(auto v = obj.tryGet("FadeInBend"))
    s.fadeInBend = v->toDouble();
  if(auto v = obj.tryGet("FadeOutBend"))
    s.fadeOutBend = v->toDouble();
  if(auto v = obj.tryGet("End"))
    if(const int end = v->toInt(); end >= 0 && end <= (int)Clips::EndMode::Hold)
      s.end = Clips::EndMode{end};
  if(auto v = obj.tryGet("Crossfade"))
    s.crossfade = v->toBool();
  s = s.bounded();
}
