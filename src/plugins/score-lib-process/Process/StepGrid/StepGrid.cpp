#include "StepGrid.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/Scene/SceneFollow.hpp>

#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/math.hpp>
#include <ossia/detail/ssize.hpp>

#include <algorithm>

namespace Process
{
const StepLane* StepGrid::find(int32_t lane) const noexcept
{
  auto it = ossia::find_if(lanes, [&](const StepLane& l) { return l.lane == lane; });
  return it != lanes.end() ? &*it : nullptr;
}

StepLane* StepGrid::find(int32_t lane) noexcept
{
  return const_cast<StepLane*>(std::as_const(*this).find(lane));
}

StepLane& StepGrid::lane(int32_t id)
{
  if(auto l = find(id))
    return *l;
  StepLane l;
  l.lane = id;
  l.steps.resize(length);
  l.trigs.resize(length);
  return lanes.emplace_back(std::move(l));
}

static float sane(float v, float def, float lo, float hi) noexcept
{
  return ossia::safe_isfinite(v) ? std::clamp(v, lo, hi) : def;
}

void normalize(StepTrig& s) noexcept
{
  const StepTrig def;
  s.velocity = sane(s.velocity, def.velocity, 0.f, 1.f);
  s.velocityRandom = sane(s.velocityRandom, def.velocityRandom, 0.f, 1.f);
  s.offset = sane(s.offset, def.offset, -0.5f, 0.5f);
  s.offsetRandom = sane(s.offsetRandom, def.offsetRandom, 0.f, 0.5f);
  s.gate = sane(s.gate, def.gate, 0.f, 1.f);
  s.gateRandom = sane(s.gateRandom, def.gateRandom, 0.f, 1.f);
  s.pace = sane(s.pace, def.pace, -1.f, 1.f);
  s.ratchet = std::clamp<uint8_t>(s.ratchet, 1, 8);
  s.chance = sane(s.chance, def.chance, 0.f, 1.f);
  s.condition = std::min(s.condition, StepCondition::Cycle);
  s.cycleB = std::clamp<uint8_t>(s.cycleB, 1, 16);
  s.cycleA = std::clamp<uint8_t>(s.cycleA, 1, s.cycleB);
}

void normalize(StepGridShape& p) noexcept
{
  p.length = std::clamp(p.length, 1, StepGridShape::maxLength);
  p.division = std::clamp(p.division, 1, StepGridShape::maxDivision);
}

void normalize(StepGrid& p) noexcept
{
  normalize(static_cast<StepGridShape&>(p));
  if(std::ssize(p.lanes) > StepGrid::maxLanes)
    p.lanes.resize(StepGrid::maxLanes);
  for(StepLane& l : p.lanes)
  {
    l.length = std::clamp(l.length, 0, StepGrid::maxLength);
    l.division = std::clamp(l.division, 0, StepGrid::maxDivision);
    l.randomPerHit &= VelocityPerHit | PitchPerHit | TimingPerHit | GatePerHit;
    const int n = std::max({p.length, l.length, int(l.steps.size())});
    l.steps.resize(std::min(n, StepGrid::maxLength), StepState::Off);
    l.trigs.resize(l.steps.size());
    for(auto& s : l.steps)
      s = std::min(s, StepState::Tie);
    for(auto& t : l.trigs)
      normalize(t);
  }
}

static int loopLength(const StepGrid& p, const StepLane& l) noexcept
{
  return std::min(laneLength(p, l), int(l.steps.size()));
}

StepState stepState(const StepGrid& p, const StepLane& l, int step) noexcept
{
  return ossia::valid_index(step, l.steps) && step < laneLength(p, l) ? l.steps[step]
                                                                      : StepState::Off;
}

int blockStart(const StepGrid& p, const StepLane& l, int step) noexcept
{
  if(stepState(p, l, step) == StepState::Off)
    return -1;
  while(step > 0 && l.steps[step] == StepState::Tie && l.steps[step - 1] != StepState::Off)
    step--;
  return step;
}

int blockLength(const StepGrid& p, const StepLane& l, int start) noexcept
{
  if(stepState(p, l, start) == StepState::Off)
    return 0;
  int end = start + 1;
  while(stepState(p, l, end) == StepState::Tie)
    end++;
  return end - start;
}

void copyBlockSettings(StepTrig& to, const StepTrig& from) noexcept
{
  to.velocity = from.velocity;
  to.velocityRandom = from.velocityRandom;
  to.chance = from.chance;
  to.condition = from.condition;
  to.cycleA = from.cycleA;
  to.cycleB = from.cycleB;
}

//! What follows a step that is no longer the one it was tied to stands alone.
static void cutAfter(const StepGrid& p, StepLane& l, int step) noexcept
{
  if(stepState(p, l, step) == StepState::Tie)
  {
    copyBlockSettings(l.trigs[step], l.trigs[blockStart(p, l, step)]);
    l.steps[step] = StepState::On;
  }
}

bool drawBlock(const StepGrid& p, StepLane& l, int from, int to) noexcept
{
  if(from > to)
    std::swap(from, to);
  from = std::max(from, 0);
  to = std::min(to, loopLength(p, l) - 1);
  if(from > to)
    return false;
  if(blockStart(p, l, from) == from && blockLength(p, l, from) == to - from + 1
     && l.steps[from] == StepState::On)
    return false;
  cutAfter(p, l, to + 1);
  l.steps[from] = StepState::On;
  std::fill(l.steps.begin() + from + 1, l.steps.begin() + to + 1, StepState::Tie);
  return true;
}

bool eraseSteps(const StepGrid& p, StepLane& l, int from, int to) noexcept
{
  if(from > to)
    std::swap(from, to);
  from = std::max(from, 0);
  to = std::min(to, loopLength(p, l) - 1);
  if(from > to
     || std::all_of(l.steps.begin() + from, l.steps.begin() + to + 1, [](StepState s) {
          return s == StepState::Off;
        }))
    return false;
  cutAfter(p, l, to + 1);
  std::fill(l.steps.begin() + from, l.steps.begin() + to + 1, StepState::Off);
  std::fill(l.trigs.begin() + from, l.trigs.begin() + to + 1, StepTrig{});
  return true;
}

bool setStep(const StepGrid& p, StepLane& l, int step, StepState s) noexcept
{
  if(step < 0 || step >= loopLength(p, l))
    return false;
  if(s == StepState::Tie && (step == 0 || l.steps[step - 1] == StepState::Off))
    s = StepState::On;
  const auto before = l.steps[step];
  if(before == s)
    return false;
  switch(s)
  {
    case StepState::Off:
      cutAfter(p, l, step + 1);
      break;
    case StepState::On:
      if(before == StepState::Tie)
        return splitBlock(p, l, step);
      break;
    case StepState::Tie:
      if(before == StepState::On)
        return joinBlock(p, l, step);
      copyBlockSettings(l.trigs[step], StepTrig{});
      break;
  }
  l.steps[step] = s;
  return true;
}

bool splitBlock(const StepGrid& p, StepLane& l, int step) noexcept
{
  if(stepState(p, l, step) != StepState::Tie || blockStart(p, l, step) == step)
    return false;
  cutAfter(p, l, step);
  return true;
}

bool joinBlock(const StepGrid& p, StepLane& l, int start) noexcept
{
  if(start <= 0 || stepState(p, l, start) != StepState::On
     || stepState(p, l, start - 1) == StepState::Off)
    return false;
  l.steps[start] = StepState::Tie;
  copyBlockSettings(l.trigs[start], StepTrig{});
  return true;
}

bool euclideanSteps(
    const StepGrid& p, StepLane& l, int pulses, int rotation, StepCombine c) noexcept
{
  bool changed = false;
  const int n = loopLength(p, l);
  for(int i = 0; i < n; i++)
  {
    const bool hit = ossia::euclid_hit(i, n, pulses, rotation);
    const auto before = l.steps[i];
    switch(c)
    {
      case StepCombine::Replace:
        changed |= before != (hit ? StepState::On : StepState::Off);
        l.steps[i] = hit ? StepState::On : StepState::Off;
        break;
      case StepCombine::Add:
        if(hit && before == StepState::Off)
          changed |= drawBlock(p, l, i, i);
        break;
      case StepCombine::Mask:
        if(!hit && before != StepState::Off)
          changed |= eraseSteps(p, l, i, i);
        break;
    }
  }
  return changed;
}

bool rotateSteps(const StepGrid& p, StepLane& l, int by) noexcept
{
  const int n = loopLength(p, l);
  if(n <= 1 || (by %= n) == 0)
    return false;
  const int first = by > 0 ? n - by : -by;
  // What is brought to the start of the loop is tied to nothing.
  cutAfter(p, l, first);
  std::rotate(l.steps.begin(), l.steps.begin() + first, l.steps.begin() + n);
  std::rotate(l.trigs.begin(), l.trigs.begin() + first, l.trigs.begin() + n);
  cutAfter(p, l, 0);
  return true;
}

void randomSteps(const StepGrid& p, StepLane& l, std::mt19937& rng) noexcept
{
  std::uniform_real_distribution<float> unit{0.f, 1.f};
  const int beat = std::max(1, laneDivision(p, l) / 4);
  for(int i = 0; i < loopLength(p, l); i++)
  {
    const bool on = i > 0 && l.steps[i - 1] != StepState::Off;
    l.steps[i] = unit(rng) < (i % beat == 0 ? 0.55f : 0.25f) ? StepState::On
                 : on && unit(rng) < 0.3f                    ? StepState::Tie
                                                             : StepState::Off;
  }
}

StepLane copySteps(const StepGrid& p, const StepLane& l, int from, int count)
{
  StepLane res;
  const int n = loopLength(p, l);
  if(from < 0 || from >= n)
    return res;
  res.length = std::clamp(count, 0, n);
  for(int i = 0; i < res.length; i++)
  {
    const int s = (from + i) % n;
    res.steps.push_back(l.steps[s]);
    res.trigs.push_back(l.trigs[s]);
  }
  if(const int start = blockStart(p, l, from); start >= 0 && !res.steps.empty())
  {
    res.steps[0] = StepState::On;
    copyBlockSettings(res.trigs[0], l.trigs[start]);
  }
  return res;
}

bool pasteSteps(const StepGrid& p, StepLane& l, const StepLane& steps, int from) noexcept
{
  const int n = loopLength(p, l);
  const int count = std::min({steps.length, int(steps.steps.size()), n});
  if(from < 0 || from >= n || count <= 0 || steps.trigs.size() < steps.steps.size())
    return false;
  cutAfter(p, l, (from + count) % n);
  for(int i = 0; i < count; i++)
  {
    const int s = (from + i) % n;
    l.steps[s] = steps.steps[i];
    l.trigs[s] = steps.trigs[i];
  }
  cutAfter(p, l, 0);
  return true;
}

std::vector<std::pair<QString, ossia::value>>
StepGridInlets::patternNames(const std::vector<PatternRef>& patterns)
{
  std::vector<std::pair<QString, ossia::value>> res;
  res.reserve(patterns.size());
  for(int i = 0; const auto& p : patterns)
  {
    res.emplace_back(
        p.name.isEmpty() ? QObject::tr("Pattern %1").arg(i) : p.name,
        ossia::value{i});
    i++;
  }
  return res;
}

static bool hasPattern(
    const std::vector<PatternRef>& patterns, const Id<StepPattern>& id) noexcept
{
  return ossia::any_of(patterns, [&](const PatternRef& p) { return p.id == id; });
}

static std::vector<Id<StepPattern>> givePatternIds(
    const std::vector<PatternRef>& patterns, const std::vector<PatternRef>& before,
    const SceneFollow* follow, auto keeps)
{
  const Id<StepPattern> none;
  std::vector<Id<StepPattern>> res(patterns.size());
  int32_t last = 0;
  if(follow)
  {
    last = follow->otherwisePattern.val();
    for(const auto& [scene, id] : follow->patterns)
      last = std::max(last, id.val());
  }
  for(const auto& p : before)
    last = std::max(last, p.id.val());
  for(std::size_t i = 0; i < patterns.size(); i++)
    if(const auto& id = patterns[i].id;
       id != none && keeps(id) && !ossia::contains(res, id))
    {
      res[i] = id;
      last = std::max(last, id.val());
    }
  for(std::size_t i = 0; i < res.size(); i++)
    if(res[i] == none)
      res[i] = i < before.size() && before[i].id != none
                       && !ossia::contains(res, before[i].id)
                   ? before[i].id
                   : Id<StepPattern>{++last};
  return res;
}

std::vector<Id<StepPattern>> editedPatternIds(
    const std::vector<PatternRef>& edited, const std::vector<PatternRef>& before,
    const SceneFollow* follow)
{
  // One that is taken away is not one that is replaced
  const bool replaces = edited.size() == before.size()
                        || ossia::none_of(edited, [&](const PatternRef& p) {
    return p.id != Id<StepPattern>{} && hasPattern(before, p.id);
  });
  auto from = before;
  if(!replaces)
    for(auto& p : from)
      if(!hasPattern(edited, p.id))
        p.id = Id<StepPattern>{};
  return givePatternIds(edited, from, follow, [&](const Id<StepPattern>& id) {
    return hasPattern(before, id);
  });
}

std::vector<Id<StepPattern>>
loadedPatternIds(const std::vector<PatternRef>& loaded, const SceneFollow* follow)
{
  return givePatternIds(loaded, {}, follow, [](const Id<StepPattern>&) { return true; });
}

std::vector<Id<StepPattern>> presetPatternIds(
    const std::vector<PatternRef>& preset, const std::vector<PatternRef>& before,
    const SceneFollow* follow)
{
  const bool held = follow && !follow->patterns.empty();
  const bool known = held && ossia::any_of(follow->patterns, [&](const auto& p) {
    return p.second != Id<StepPattern>{} && hasPattern(preset, p.second);
  });
  return givePatternIds(
      preset, before, follow, [&](const Id<StepPattern>&) { return known || !held; });
}

std::unique_ptr<ControlInlet>
StepGridInlets::makePattern(const Id<Port>& id, QObject* parent)
{
  // The pattern list grows on demand: a plain index rather than a list of the
  // patterns that happen to exist right now.
  auto port = std::make_unique<IntSpinBox>(
      0, maxPatterns - 1, 0, QObject::tr("Pattern"), id, parent);
  port->setDescription(QObject::tr(
      "The pattern that plays, from 0 to 127. A change waits for the "
      "quantization."));
  return port;
}

std::unique_ptr<ControlInlet>
StepGridInlets::makeFollowingPattern(const Id<Port>& id, QObject* parent)
{
  auto port = makePattern(id, parent);
  port->setSceneFollow(automaticFollow());
  return port;
}

std::unique_ptr<ControlInlet>
StepGridInlets::makeQuantization(const Id<Port>& id, QObject* parent)
{
  // Rates, in the convention token_request::get_quantification_dates consumes:
  // above 1 subdivides the whole note, 1 and below counts bars, and 0 does not
  // quantize at all.
  std::vector<std::pair<QString, ossia::value>> rates
      = {{QObject::tr("Free"), 0.},     {QObject::tr("8 bars"), 0.125},
         {QObject::tr("4 bars"), 0.25}, {QObject::tr("2 bars"), 0.5},
         {QObject::tr("1 bar"), 1.},    {QObject::tr("1/2"), 2.},
         {QObject::tr("1/4"), 4.},      {QObject::tr("1/8"), 8.},
         {QObject::tr("1/16"), 16.},    {QObject::tr("1/32"), 32.}};
  auto port = std::make_unique<ComboBox>(
      std::move(rates), 1., QObject::tr("Quantization"), id, parent);
  port->setDescription(QObject::tr(
      "When a change of pattern happens: at the next bars or division of "
      "a bar, or at once with Free."));
  return port;
}

std::unique_ptr<ControlInlet>
StepGridInlets::makeFill(const Id<Port>& id, QObject* parent)
{
  auto port = std::make_unique<Toggle>(false, QObject::tr("Fill"), id, parent);
  port->setDescription(QObject::tr(
      "While on, plays the steps whose condition is Fill, and not those "
      "whose condition is Not fill."));
  return port;
}

std::unique_ptr<ControlInlet>
StepGridInlets::makeDensity(const Id<Port>& id, QObject* parent)
{
  auto port = std::make_unique<FloatSlider>(
      0.f, 1.f, 1.f, QObject::tr("Density"), id, parent);
  port->setDescription(QObject::tr(
      "Multiplies the chance of each step to play, from 0 to 1."));
  return port;
}

std::unique_ptr<ControlInlet>
StepGridInlets::makeVelocity(const Id<Port>& id, QObject* parent)
{
  auto port = std::make_unique<FloatSlider>(
      0.f, 1.f, 1.f, QObject::tr("Velocity"), id, parent);
  port->setDescription(QObject::tr(
      "Multiplies the velocity of the steps, from 0 to 1."));
  return port;
}

std::unique_ptr<ControlInlet>
StepGridInlets::makeRatchet(const Id<Port>& id, QObject* parent)
{
  auto port = std::make_unique<FloatSlider>(1.f, 8.f, 1.f, QObject::tr("Ratchet"), id, parent);
  port->setDescription(QObject::tr(
      "Multiplies the number of hits in each step, from 1 to 8."));
  return port;
}

std::unique_ptr<ControlInlet>
StepGridInlets::makePace(const Id<Port>& id, QObject* parent)
{
  auto port = std::make_unique<FloatSlider>(-1.f, 1.f, 0.f, QObject::tr("Pace"), id, parent);
  port->setDescription(QObject::tr(
      "Added to the pace of the steps: the hits of a step slow down with -1 and "
      "speed up with 1."));
  return port;
}

std::unique_ptr<ControlInlet>
StepGridInlets::makeRepeatTime(const Id<Port>& id, QObject* parent)
{
  // 0 leaves the steps' ratchets dividing their step.
  auto port = std::make_unique<TimeChooser>(
      0.f, 2.f, 0.f, QObject::tr("Repeat time"), id, parent);
  port->setDescription(QObject::tr(
      "Time between the hits of the steps that have more than one. 0 "
      "spreads them over the step."));
  return port;
}

std::unique_ptr<ControlInlet>
StepGridInlets::makeSwing(const Id<Port>& id, QObject* parent)
{
  auto port = std::make_unique<FloatSlider>(0.f, 1.f, 0.f, QObject::tr("Swing"), id, parent);
  port->setDescription(QObject::tr(
      "Delays every second step, from 0 (none) to 1 (half a step)."));
  return port;
}

void writeStep(JSONReader& s, const StepTrig& t)
{
  const StepTrig def;
  const auto num = [&](const auto& key, auto v, auto d) {
    if(v != d)
      s.obj[key] = v;
  };
  num("Velocity", t.velocity, def.velocity);
  num("VelocityRandom", t.velocityRandom, def.velocityRandom);
  num("Chance", t.chance, def.chance);
  num("Offset", t.offset, def.offset);
  num("OffsetRandom", t.offsetRandom, def.offsetRandom);
  num("Gate", t.gate, def.gate);
  num("GateRandom", t.gateRandom, def.gateRandom);
  num("Ratchet", int(t.ratchet), int(def.ratchet));
  num("Pace", t.pace, def.pace);
  if(t.condition != def.condition)
  {
    s.obj["Condition"] = int(t.condition);
    s.obj["CycleA"] = int(t.cycleA);
    s.obj["CycleB"] = int(t.cycleB);
  }
}

void readStep(const rapidjson::Value& obj, StepTrig& t) noexcept
{
  const auto num = [&](const char* key, float& field) {
    if(auto it = obj.FindMember(key); it != obj.MemberEnd() && it->value.IsNumber())
      field = it->value.GetDouble();
  };
  const auto byte = [&](const char* key, uint8_t def) {
    float v = def;
    num(key, v);
    return uint8_t(ossia::safe_isfinite(v) ? std::clamp(v, 0.f, 255.f) : def);
  };
  num("Velocity", t.velocity);
  num("VelocityRandom", t.velocityRandom);
  num("Chance", t.chance);
  num("Offset", t.offset);
  num("OffsetRandom", t.offsetRandom);
  num("Gate", t.gate);
  num("GateRandom", t.gateRandom);
  num("Pace", t.pace);
  t.ratchet = byte("Ratchet", t.ratchet);
  t.condition = StepCondition(byte("Condition", uint8_t(t.condition)));
  t.cycleA = byte("CycleA", t.cycleA);
  t.cycleB = byte("CycleB", t.cycleB);
  normalize(t);
}
}

template <>
SCORE_LIB_PROCESS_EXPORT void DataStreamReader::read(const Process::StepTrig& s)
{
  m_stream << s.velocity << s.velocityRandom << s.offset << s.offsetRandom << s.gate
           << s.gateRandom << s.pace << s.chance << s.condition << s.cycleA << s.cycleB
           << s.ratchet;
}

template <>
SCORE_LIB_PROCESS_EXPORT void DataStreamWriter::write(Process::StepTrig& s)
{
  m_stream >> s.velocity >> s.velocityRandom >> s.offset >> s.offsetRandom >> s.gate
      >> s.gateRandom >> s.pace >> s.chance >> s.condition >> s.cycleA >> s.cycleB
      >> s.ratchet;
}

template <>
SCORE_LIB_PROCESS_EXPORT void DataStreamReader::read(const Process::StepLane& l)
{
  m_stream << l.lane << l.length << l.division << l.steps << l.trigs << l.randomPerHit;
}

template <>
SCORE_LIB_PROCESS_EXPORT void DataStreamWriter::write(Process::StepLane& l)
{
  m_stream >> l.lane >> l.length >> l.division >> l.steps >> l.trigs >> l.randomPerHit;
}

template <>
SCORE_LIB_PROCESS_EXPORT void DataStreamReader::read(const Process::StepGrid& p)
{
  m_stream << p.id << p.length << p.division << p.name << p.lanes;
}

template <>
SCORE_LIB_PROCESS_EXPORT void DataStreamWriter::write(Process::StepGrid& p)
{
  m_stream >> p.id >> p.length >> p.division >> p.name >> p.lanes;
}

template <>
SCORE_LIB_PROCESS_EXPORT void JSONReader::read(const Process::StepLane& l)
{
  stream.StartObject();
  obj["Lane"] = l.lane;
  std::string steps;
  steps.reserve(l.steps.size());
  for(auto s : l.steps)
    steps.push_back(
        s == Process::StepState::On    ? '1'
        : s == Process::StepState::Tie ? '2'
                                       : '-');
  obj["Pattern"] = steps;
  if(l.length > 0)
    obj["Length"] = l.length;
  if(l.division > 0)
    obj["Division"] = l.division;
  if(l.randomPerHit != 0)
    obj["RandomPerHit"] = (int)l.randomPerHit;

  // Only the steps that differ from the defaults.
  const Process::StepTrig def;
  if(std::any_of(l.trigs.begin(), l.trigs.end(), [&](auto& t) { return t != def; }))
  {
    stream.Key("Steps");
    stream.StartArray();
    for(std::size_t i = 0; i < l.trigs.size(); i++)
    {
      const auto& t = l.trigs[i];
      if(t == def)
        continue;
      stream.StartObject();
      obj["Step"] = (int)i;
      Process::writeStep(*this, t);
      stream.EndObject();
    }
    stream.EndArray();
  }
  stream.EndObject();
}

template <>
SCORE_LIB_PROCESS_EXPORT void JSONWriter::write(Process::StepLane& l)
{
  l.lane = obj["Lane"].toInt();
  for(char c : obj["Pattern"].toStdString())
    l.steps.push_back(
        c == '1'   ? Process::StepState::On
        : c == '2' ? Process::StepState::Tie
                   : Process::StepState::Off);
  if(auto v = obj.tryGet("Length"))
    l.length = v->toInt();
  if(auto v = obj.tryGet("Division"))
    l.division = v->toInt();
  if(auto v = obj.tryGet("RandomPerHit"))
    l.randomPerHit = uint8_t(v->toInt());

  l.trigs.resize(l.steps.size());
  if(auto steps = obj.tryGet("Steps"))
  {
    for(const auto& v : steps->toArray())
    {
      if(!v.IsObject())
        continue;
      const auto it = v.FindMember("Step");
      const double i
          = it != v.MemberEnd() && it->value.IsNumber() ? it->value.GetDouble() : -1.;
      if(i >= 0. && i < double(l.trigs.size()))
        Process::readStep(v, l.trigs[int(i)]);
    }
  }
}

template <>
SCORE_LIB_PROCESS_EXPORT void JSONReader::read(const Process::StepGrid& p)
{
  stream.StartObject();
  if(!p.name.isEmpty())
    obj["Name"] = p.name;
  if(p.id != Id<Process::StepPattern>{})
    obj["Id"] = p.id.val();
  obj["Length"] = p.length;
  obj["Division"] = p.division;
  obj["Lanes"] = p.lanes;
  stream.EndObject();
}

template <>
SCORE_LIB_PROCESS_EXPORT void JSONWriter::write(Process::StepGrid& p)
{
  if(auto v = obj.tryGet("Name"))
    p.name = v->toString();
  if(auto v = obj.tryGet("Id"))
    p.id = Id<Process::StepPattern>{v->toInt()};
  p.length = obj["Length"].toInt();
  p.division = obj["Division"].toInt();
  p.lanes <<= obj["Lanes"];
  Process::normalize(p);
}
