// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include <Process/Scene/SceneFollow.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/PortSerialization.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/PresetHelpers.hpp>

#include <score/tools/File.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/math.hpp>
#include <ossia/detail/ssize.hpp>

#include <Scenario/Document/Interval/PatternRow.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>

#include <Patternist/Commands/PatternProperties.hpp>
#include <Patternist/PatternModel.hpp>
#include <Patternist/PatternParsing.hpp>

#include <QWidget>

#include <cmath>
#include <wobjectimpl.h>

W_OBJECT_IMPL(Patternist::ProcessModel)

namespace Patternist
{
//! A value that is not a number takes the default, the rest is held to the
//! range: documents and pastes can carry anything, NaN included.
static float sane(float v, float def, float lo, float hi) noexcept
{
  return std::isfinite(v) ? std::clamp(v, lo, hi) : def;
}

void normalize(Pattern& p) noexcept
{
  normalize(static_cast<Process::StepGridShape&>(p));
  if(std::ssize(p.lanes) > Pattern::maxLanes)
    p.lanes.resize(Pattern::maxLanes);
  for(Lane& lane : p.lanes)
  {
    lane.length = std::clamp(lane.length, 0, Pattern::maxLength);
    lane.division = std::clamp(lane.division, 0, Pattern::maxDivision);
    lane.velocity = sane(lane.velocity, Lane{}.velocity, 0.f, 1.f);
    lane.randomPerHit &= Lane::VelocityPerHit | Lane::PitchPerHit | Lane::TimingPerHit
                       | Lane::GatePerHit;
    if(std::ssize(lane.pattern) > Pattern::maxLength)
      lane.pattern.resize(Pattern::maxLength);

    const int n = std::max(p.length, lane.length);
    if(std::ssize(lane.pattern) < n)
      lane.pattern.resize(n, Note::Rest);
    lane.params.resize(lane.pattern.size());
    for(StepParams& s : lane.params)
    {
      normalize(static_cast<Process::StepTrig&>(s));
      s.pitch = std::clamp<int8_t>(s.pitch, -48, 48);
      s.pitchRandom = std::clamp<uint8_t>(s.pitchRandom, 0, 24);
    }
  }
}

static std::unique_ptr<Process::ControlInlet> makeFill(QObject* parent)
{
  return Process::StepGridInlets::makeFill(Id<Process::Port>(2), parent);
}

static std::unique_ptr<Process::ControlInlet> makeDensity(QObject* parent)
{
  return Process::StepGridInlets::makeDensity(Id<Process::Port>(3), parent);
}

static std::unique_ptr<Process::ControlInlet> makeVelocity(QObject* parent)
{
  return Process::StepGridInlets::makeVelocity(Id<Process::Port>(4), parent);
}

static std::unique_ptr<Process::ControlInlet> makeSwing(QObject* parent)
{
  return Process::StepGridInlets::makeSwing(Id<Process::Port>(5), parent);
}

static std::unique_ptr<Process::ControlInlet> makeRatchet(QObject* parent)
{
  return Process::StepGridInlets::makeRatchet(Id<Process::Port>(6), parent);
}

static std::unique_ptr<Process::ControlInlet> makePace(QObject* parent)
{
  return Process::StepGridInlets::makePace(Id<Process::Port>(7), parent);
}

static std::unique_ptr<Process::ControlInlet> makeRepeatTime(QObject* parent)
{
  return Process::StepGridInlets::makeRepeatTime(Id<Process::Port>(8), parent);
}

static std::unique_ptr<Process::ControlInlet> makePatternSelect(QObject* parent)
{
  return Process::StepGridInlets::makePattern(Id<Process::Port>(0), parent);
}

static std::unique_ptr<Process::ControlInlet> makeSwitchQuantification(QObject* parent)
{
  return Process::StepGridInlets::makeQuantization(Id<Process::Port>(1), parent);
}

static std::vector<Patternist::Note> fromInts(std::initializer_list<int> e)
{
  std::vector<Patternist::Note> l;
  for(int v : e)
    switch(v)
    {
      case 0:
        l.push_back(Note::Rest);
        break;
      case 1:
        l.push_back(Note::Note);
        break;
      case 2:
        l.push_back(Note::Legato);
        break;
    }
  return l;
}
ProcessModel::ProcessModel(
    const TimeVal& duration, const Id<Process::ProcessModel>& id, QObject* parent)
    : Process::ProcessModel{
          duration, id, Metadata<ObjectKey_k, ProcessModel>::get(), parent}
    , patternSelect{Process::StepGridInlets::makeFollowingPattern(Id<Process::Port>(0), this)}
    , switchQuantification{makeSwitchQuantification(this)}
    , fill{makeFill(this)}
    , density{makeDensity(this)}
    , velocity{makeVelocity(this)}
    , swing{makeSwing(this)}
    , ratchet{makeRatchet(this)}
    , pace{makePace(this)}
    , repeatTime{makeRepeatTime(this)}
    , outlet{std::make_unique<Process::MidiOutlet>(
          "MIDI Out", Id<Process::Port>(0), this)}
    , accent{std::make_unique<Process::ValueOutlet>(
          "Accent", Id<Process::Port>(1), this)}
    , slide{std::make_unique<Process::ValueOutlet>("Slide", Id<Process::Port>(2), this)}
{
  Pattern pattern;
  pattern.length = 16;
  pattern.lanes.push_back(
      Lane{fromInts({0, 0, 1, 0, 1, 0, 0, 0, 1, 0, 1, 0, 1, 0, 1, 0}), 38});
  pattern.lanes.push_back(
      Lane{fromInts({1, 0, 0, 0, 1, 0, 1, 0, 1, 0, 0, 0, 1, 0, 1, 0}), 36});
  normalize(pattern);
  m_patterns.push_back(pattern);
  metadata().setInstanceName(*this);
  init();
}

ProcessModel::ProcessModel(
    const TimeVal& duration, const QString& customData,
    const Id<Process::ProcessModel>& id, QObject* parent)
    : Patternist::ProcessModel{duration, id, parent}
{
  if(QFile f{customData}; f.open(QIODevice::ReadOnly))
    if(auto data = score::mapAsByteArray(f); !data.isEmpty())
      if(auto pat = parsePatterns(data); pat.size() > 0)
      {
        this->m_patterns = std::move(pat);
        sanitize();
      }
}

void ProcessModel::init()
{
  // Whatever a document held: the editor, the layer and the engine rely on at
  // least one pattern, all of them normalized, and on a valid selection.
  sanitize();

  m_inlets.push_back(patternSelect.get());
  m_inlets.push_back(switchQuantification.get());
  m_inlets.push_back(fill.get());
  m_inlets.push_back(density.get());
  m_inlets.push_back(velocity.get());
  m_inlets.push_back(swing.get());
  m_inlets.push_back(ratchet.get());
  m_inlets.push_back(pace.get());
  m_inlets.push_back(repeatTime.get());
  for(auto* port :
       {fill.get(), density.get(), velocity.get(), swing.get(), ratchet.get(), pace.get(),
        repeatTime.get()})
    port->displayHandledExplicitly = false;

  connect(
      this, &ProcessModel::patternsChanged, this,
      &Process::ProcessModel::contentDurationChanged);
  connect(this, &ProcessModel::shownPatternChanged, this, [this] {
    contentDurationChanged();
  });

  // The pattern grid is the whole body: no widget shows these controls there,
  // so the node shows them as ports, folded or not (documents saved before
  // carry them as "Hidden").
  patternSelect->displayHandledExplicitly = false;
  switchQuantification->displayHandledExplicitly = false;
  patternSelect->visibleWhenFolded = true;
  switchQuantification->visibleWhenFolded = true;

  // A document written before this port existed carries the pattern in the
  // property alone: seed the port from it before listening, or the selector
  // would show 0 while another pattern plays.
  if(ossia::convert<int>(patternSelect->value()) != m_currentPattern)
    patternSelect->setValue(m_currentPattern);

  // The port is the only selector: the property follows it, so the layer keeps
  // drawing the pattern the port picked. Execution reads the port itself, so an
  // automated value never comes back through here to grow the list.
  connect(
      patternSelect.get(), &Process::ControlInlet::valueChanged, this,
      [this](const ossia::value& v) { selectPattern(ossia::convert<int>(v), false); });
  m_outlets.push_back(outlet.get());
  m_outlets.push_back(accent.get());
  m_outlets.push_back(slide.get());
}

ProcessModel::~ProcessModel()
{
  // The editor draws from this model: it cannot outlive it, not even until a
  // deferred deletion.
  if(auto ui = externalUI)
  {
    externalUI = nullptr;
    delete ui;
  }
}

void ProcessModel::sanitize()
{
  if(m_patterns.empty())
  {
    Pattern p;
    p.lanes.push_back(Lane{std::vector<Note>(p.length, Note::Rest), 36});
    m_patterns.push_back(std::move(p));
  }
  if(std::ssize(m_patterns) > maxPatterns)
    m_patterns.resize(maxPatterns);
  for(auto& p : m_patterns)
    normalize(p);
  const auto follow = patternSelect->savedSceneFollow();
  Process::setPatternIds(
      m_patterns,
      Process::loadedPatternIds(Process::patternRefs(m_patterns), follow));
  if(follow)
    patternSelect->setSceneFollow(*follow);
  m_channel = std::clamp(m_channel, 1, 16);
  m_currentPattern = std::clamp(m_currentPattern, 0, int(m_patterns.size()) - 1);
  m_shown.reset(m_currentPattern);
  m_shown.setPatterns(m_patterns, false);
}

void ProcessModel::setChannel(int n)
{
  n = std::clamp(n, 1, 16);
  if(n != m_channel)
  {
    m_channel = n;
    channelChanged(n);
  }
}

int ProcessModel::channel() const noexcept
{
  return m_channel;
}

Pattern emptied(Pattern p)
{
  p.name.clear();
  p.id = Id<Process::StepPattern>{};
  for(auto& lane : p.lanes)
    std::fill(lane.pattern.begin(), lane.pattern.end(), Note::Rest);
  return p;
}

void ProcessModel::setCurrentPattern(int n)
{
  selectPattern(n, true);
}

void ProcessModel::selectPattern(int n, bool asked)
{
  // The port's own range: a remote-control write reaches setValue without any
  // clamp, and growing the list to meet it would allocate without bound.
  n = std::clamp(n, 0, maxPatterns - 1);
  if(m_patterns.empty())
    return;

  bool changed = false;
  const auto follow = patternSelect->savedSceneFollow();
  if(n >= std::ssize(m_patterns))
  {
    const auto pattern = emptied(
        m_patterns[std::clamp(m_currentPattern, 0, int(m_patterns.size()) - 1)]);

    m_grown.resize(m_patterns.size(), false);
    while(n >= std::ssize(m_patterns))
    {
      m_patterns.push_back(pattern);
      m_grown.push_back(true);
    }
    Process::setPatternIds(
        m_patterns,
        Process::loadedPatternIds(Process::patternRefs(m_patterns), follow));
    changed = true;
  }
  else
  {
    // Patterns made by selecting past the end, and still untouched, go away
    // when the selection comes back below them: undoing a selection then
    // gives the list back as it was.
    m_grown.resize(m_patterns.size(), false);
    while(std::ssize(m_patterns) - 1 > std::max(n, 0) && m_grown.back()
          && !(follow && follow->plays(m_patterns.back().id)))
    {
      m_patterns.pop_back();
      m_grown.pop_back();
      changed = true;
    }
  }
  if(changed)
  {
    m_shown.setPatterns(m_patterns, Scenario::followsScenes(*patternSelect));
    patternsChanged();
  }

  n = std::clamp(n, 0, int(std::ssize(m_patterns)) - 1);
  if(n != m_currentPattern)
  {
    m_currentPattern = n;
    currentPatternChanged(n);
    // With the scenes nobody chose it: only its place in the list is another
    if(!Scenario::followsScenes(*patternSelect))
      asked ? showPattern(n) : m_shown.follow(n);
  }

  // Keep the port on the pattern that is actually current, so that what is
  // saved, what the grid draws and what plays cannot drift apart. The port
  // writes back here, which stops as soon as the two agree.
  if(ossia::convert<int>(patternSelect->value()) != m_currentPattern)
    patternSelect->setValue(m_currentPattern);
}

int ProcessModel::currentPattern() const noexcept
{
  return m_currentPattern;
}

int ProcessModel::shownPattern() const noexcept
{
  return m_shown.index(int(m_patterns.size()));
}

bool ProcessModel::isPatternEmpty(int index) const noexcept
{
  return !ossia::valid_index(index, m_patterns)
         || ossia::all_of(m_patterns[index].lanes, [](const Lane& l) {
              return ossia::all_of(l.pattern, [](Note n) { return n == Note::Rest; });
            });
}

score::Command* ProcessModel::makeEdit(const Process::PatternsEdit& edit) const
{
  return new ReplacePatterns{*this, edit};
}

void ProcessModel::saveScene(JSONReader& r, const Id<Process::Scene>& scene) const
{
  r.stream.StartObject();
  if(const int n = Scenario::patternOfScene(*patternSelect, scene, false);
     ossia::valid_index(n, m_patterns))
    r.obj["Pattern"] = m_patterns[n];
  r.stream.EndObject();
}

score::Command* ProcessModel::loadScene(
    const rapidjson::Value& saved, const Id<Process::Scene>& to) const
{
  const int n = Scenario::patternOfScene(*patternSelect, to, true);
  if(!saved.IsObject() || !ossia::valid_index(n, m_patterns))
    return nullptr;
  const JSONWriter w{saved};
  const auto pattern = w.obj.tryGet("Pattern");
  if(!pattern || !pattern->obj.IsObject())
    return nullptr;
  Pattern p;
  p <<= *pattern;
  p.id = m_patterns[n].id;
  p.name = m_patterns[n].name;
  return new UpdatePattern{*this, n, p};
}

void ProcessModel::showPattern(int n)
{
  if(ossia::valid_index(n, m_patterns))
    m_shown.show(n);
}

void ProcessModel::showAddedPattern(int n)
{
  if(ossia::valid_index(n, m_patterns))
    m_shown.showAdded(n);
}

void ProcessModel::showPatternOnceGone(int n)
{
  m_shown.showOnceGone(n);
}

void ProcessModel::askPattern(int n)
{
  showPattern(n);
  patternAsked(n);
}

void ProcessModel::setExecPattern(int current, int pending)
{
  if(std::exchange(m_execPattern, current) != current)
    m_shown.follow(current >= 0 ? current : m_currentPattern);
  execPattern(current, pending);
}

void ProcessModel::setLaneLabels(LaneLabels l)
{
  if(l != m_laneLabels)
  {
    m_laneLabels = l;
    laneLabelsChanged(l);
  }
}

LaneLabels ProcessModel::laneLabels() const noexcept
{
  return m_laneLabels;
}

void ProcessModel::setPattern(int n, Pattern p)
{
  if(!ossia::valid_index(n, m_patterns))
    return;
  normalize(p);
  p.id = m_patterns[n].id;
  m_patterns[n] = std::move(p);
  if(n < std::ssize(m_grown))
    m_grown[n] = false;
  patternsChanged();
}

void ProcessModel::setPatterns(const std::vector<Pattern>& n)
{
  if(n != m_patterns && !n.empty())
  {
    m_patterns = n;
    for(auto& p : m_patterns)
      normalize(p);
    Process::setPatternIds(
        m_patterns, Process::loadedPatternIds(
                        Process::patternRefs(m_patterns),
                        patternSelect->savedSceneFollow()));
    m_shown.setPatterns(m_patterns, Scenario::followsScenes(*patternSelect));
    m_grown.clear();
    if(m_currentPattern >= std::ssize(m_patterns))
      setCurrentPattern(int(m_patterns.size()) - 1);
    patternsChanged();
  }
}

void ProcessModel::ancestorStartDateChanged()
{
  timeGridChanged();
}

void ProcessModel::ancestorTempoChanged()
{
  timeGridChanged();
}

const std::vector<Pattern>& ProcessModel::patterns() const noexcept
{
  return m_patterns;
}

void ProcessModel::setDurationAndScale(const TimeVal& newDuration) noexcept
{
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
}

template <>
SCORE_PLUGIN_MIDI_TEST_EXPORT void DataStreamReader::read(const Patternist::StepParams& s)
{
  m_stream << s.velocity << s.velocityRandom << s.chance << s.offset << s.offsetRandom
           << s.gate << s.gateRandom << s.ratchet << s.pace << s.pitch << s.pitchRandom << s.condition
           << s.cycleA << s.cycleB;
}

template <>
SCORE_PLUGIN_MIDI_TEST_EXPORT void DataStreamWriter::write(Patternist::StepParams& s)
{
  m_stream >> s.velocity >> s.velocityRandom >> s.chance >> s.offset >> s.offsetRandom
      >> s.gate >> s.gateRandom >> s.ratchet >> s.pace >> s.pitch >> s.pitchRandom >> s.condition
      >> s.cycleA >> s.cycleB;
}

template <>
SCORE_PLUGIN_MIDI_TEST_EXPORT void DataStreamReader::read(const Patternist::Lane& proc)
{
  m_stream << proc.note << proc.pattern << proc.mute << proc.solo << proc.length
           << proc.division << proc.velocity << proc.params << proc.randomPerHit;
}

template <>
SCORE_PLUGIN_MIDI_TEST_EXPORT void DataStreamWriter::write(Patternist::Lane& proc)
{
  m_stream >> proc.note >> proc.pattern >> proc.mute >> proc.solo >> proc.length
      >> proc.division >> proc.velocity >> proc.params >> proc.randomPerHit;
}

template <>
void JSONReader::read(const Patternist::Lane& proc)
{
  stream.StartObject();
  obj["Note"] = (int)proc.note;

  std::string str;
  str.reserve(proc.pattern.size());
  for(enum Patternist::Note n : proc.pattern)
  {
    switch(n)
    {
      case Patternist::Note::Rest:
        str.push_back('-');
        break;
      case Patternist::Note::Note:
        str.push_back('1');
        break;
      case Patternist::Note::Legato:
        str.push_back('2');
        break;
    }
  }

  obj["Pattern"] = str;
  if(proc.mute)
    obj["Mute"] = true;
  if(proc.solo)
    obj["Solo"] = true;
  if(proc.length > 0)
    obj["Length"] = proc.length;
  if(proc.division > 0)
    obj["Division"] = proc.division;
  if(proc.velocity != Patternist::Lane{}.velocity)
    obj["Velocity"] = proc.velocity;
  if(proc.randomPerHit != 0)
    obj["RandomPerHit"] = (int)proc.randomPerHit;

  // Only the steps that differ from the defaults.
  const bool anyParams = std::any_of(
      proc.params.begin(), proc.params.end(),
      [](const Patternist::StepParams& s) { return !s.isDefault(); });
  if(anyParams)
  {
    const Patternist::StepParams def;
    stream.Key("Steps");
    stream.StartArray();
    for(std::size_t i = 0; i < proc.params.size(); i++)
    {
      const auto& s = proc.params[i];
      if(s.isDefault())
        continue;
      stream.StartObject();
      obj["Step"] = (int)i;
      Process::writeStep(*this, s);
      if(s.pitch != def.pitch)
        obj["Pitch"] = (int)s.pitch;
      if(s.pitchRandom != def.pitchRandom)
        obj["PitchRandom"] = (int)s.pitchRandom;
      stream.EndObject();
    }
    stream.EndArray();
  }
  stream.EndObject();
}

template <>
void JSONWriter::write(Patternist::Lane& proc)
{
  proc.note = obj["Note"].toInt();
  for(char c : obj["Pattern"].toStdString())
  {
    switch(c)
    {
      default:
      case '0':
      case '-':
      case '.':
        proc.pattern.push_back(Patternist::Note::Rest);
        break;
      case '1':
      case 'x':
      case 'X':
      case 'f':
      case 'F':
        proc.pattern.push_back(Patternist::Note::Note);
        break;
      case '2':
        proc.pattern.push_back(Patternist::Note::Legato);
        break;
    }
  }
  if(auto v = obj.tryGet("Mute"))
    proc.mute = v->toBool();
  if(auto v = obj.tryGet("Solo"))
    proc.solo = v->toBool();
  if(auto v = obj.tryGet("Length"))
    proc.length = v->toInt();
  if(auto v = obj.tryGet("Division"))
    proc.division = v->toInt();
  if(auto v = obj.tryGet("Velocity"))
    proc.velocity = v->toDouble();
  if(auto v = obj.tryGet("RandomPerHit"))
    proc.randomPerHit = uint8_t(v->toInt());

  proc.params.resize(proc.pattern.size());
  if(auto steps = obj.tryGet("Steps"))
  {
    for(const auto& v : steps->toArray())
    {
      if(!v.IsObject() || !v.HasMember("Step") || !v["Step"].IsInt())
        continue;
      const int i = v["Step"].GetInt();
      if(i < 0 || i >= Patternist::Pattern::maxLength)
        continue;
      if(i >= std::ssize(proc.params))
        proc.params.resize(i + 1);
      auto& s = proc.params[i];
      Process::readStep(v, s);
      const auto num = [&](const char* key, int field) {
        auto it = v.FindMember(key);
        return it != v.MemberEnd() && it->value.IsNumber() ? int(it->value.GetDouble())
                                                           : field;
      };
      s.pitch = std::clamp(num("Pitch", s.pitch), -48, 48);
      s.pitchRandom = std::clamp(num("PitchRandom", s.pitchRandom), 0, 24);
    }
  }
}

template <>
SCORE_PLUGIN_MIDI_TEST_EXPORT void DataStreamReader::read(const Patternist::Pattern& proc)
{
  m_stream << proc.id << proc.length << proc.division << proc.lanes << proc.name;
}

template <>
SCORE_PLUGIN_MIDI_TEST_EXPORT void DataStreamWriter::write(Patternist::Pattern& proc)
{
  m_stream >> proc.id >> proc.length >> proc.division >> proc.lanes >> proc.name;
}

template <>
void JSONReader::read(const Patternist::Pattern& proc)
{
  stream.StartObject();
  if(proc.id != Id<Process::StepPattern>{})
    obj["Id"] = proc.id.val();
  obj["Length"] = proc.length;
  obj["Division"] = proc.division;
  obj["Lanes"] = proc.lanes;
  if(!proc.name.isEmpty())
    obj["Name"] = proc.name;
  stream.EndObject();
}

template <>
void JSONWriter::write(Patternist::Pattern& proc)
{
  if(auto v = obj.tryGet("Id"))
    proc.id = Id<Process::StepPattern>{v->toInt()};
  proc.length = obj["Length"].toInt();
  proc.division = obj["Division"].toInt();
  proc.lanes <<= obj["Lanes"];
  if(auto v = obj.tryGet("Name"))
    proc.name = v->toString();
  Patternist::normalize(proc);
}

template <>
void DataStreamReader::read(const Patternist::ProcessModel& proc)
{
  m_stream << *proc.patternSelect << *proc.switchQuantification << *proc.fill
           << *proc.density << *proc.velocity << *proc.swing << *proc.ratchet
           << *proc.pace << *proc.repeatTime << *proc.outlet
           << *proc.accent << *proc.slide << proc.m_channel << proc.m_currentPattern
           << proc.m_laneLabels << proc.m_patterns;

  insertDelimiter();
}

template <>
void DataStreamWriter::write(Patternist::ProcessModel& proc)
{
  proc.patternSelect = Process::load_control_inlet(*this, &proc);
  proc.switchQuantification = Process::load_control_inlet(*this, &proc);
  proc.fill = Process::load_control_inlet(*this, &proc);
  proc.density = Process::load_control_inlet(*this, &proc);
  proc.velocity = Process::load_control_inlet(*this, &proc);
  proc.swing = Process::load_control_inlet(*this, &proc);
  proc.ratchet = Process::load_control_inlet(*this, &proc);
  proc.pace = Process::load_control_inlet(*this, &proc);
  proc.repeatTime = Process::load_control_inlet(*this, &proc);
  proc.outlet = Process::load_midi_outlet(*this, &proc);
  proc.accent = Process::load_value_outlet(*this, &proc);
  proc.slide = Process::load_value_outlet(*this, &proc);
  m_stream >> proc.m_channel >> proc.m_currentPattern >> proc.m_laneLabels
      >> proc.m_patterns;

  checkDelimiter();
}

template <>
void JSONReader::read(const Patternist::ProcessModel& proc)
{
  obj["PatternSelect"] = *proc.patternSelect;
  obj["SwitchQuantification"] = *proc.switchQuantification;
  obj["Fill"] = *proc.fill;
  obj["Density"] = *proc.density;
  obj["Velocity"] = *proc.velocity;
  obj["Swing"] = *proc.swing;
  obj["Ratchet"] = *proc.ratchet;
  obj["Pace"] = *proc.pace;
  obj["RepeatTime"] = *proc.repeatTime;
  obj["Outlet"] = *proc.outlet;
  obj["Accent"] = *proc.accent;
  obj["Slide"] = *proc.slide;
  obj["Channel"] = proc.m_channel;
  obj["Pattern"] = proc.m_currentPattern;
  obj["LaneLabels"] = (int)proc.m_laneLabels;
  obj["Patterns"] = proc.m_patterns;
}

template <>
void JSONWriter::write(Patternist::ProcessModel& proc)
{
  if(auto port = obj.tryGet("PatternSelect"))
  {
    JSONWriter writer{*port};
    proc.patternSelect = Process::load_control_inlet(writer, &proc);
  }
  else
  {
    proc.patternSelect = Patternist::makePatternSelect(&proc);
  }

  if(auto port = obj.tryGet("SwitchQuantification"))
  {
    JSONWriter writer{*port};
    proc.switchQuantification = Process::load_control_inlet(writer, &proc);
  }
  else
  {
    proc.switchQuantification = Patternist::makeSwitchQuantification(&proc);
  }

  const auto loadControl = [&](const std::string& key, auto make) {
    if(auto port = obj.tryGet(key))
    {
      JSONWriter writer{*port};
      return Process::load_control_inlet(writer, &proc);
    }
    return make(&proc);
  };
  proc.fill = loadControl("Fill", Patternist::makeFill);
  proc.density = loadControl("Density", Patternist::makeDensity);
  proc.velocity = loadControl("Velocity", Patternist::makeVelocity);
  proc.swing = loadControl("Swing", Patternist::makeSwing);
  proc.ratchet = loadControl("Ratchet", Patternist::makeRatchet);
  proc.pace = loadControl("Pace", Patternist::makePace);
  proc.repeatTime = loadControl("RepeatTime", Patternist::makeRepeatTime);

  {
    JSONWriter writer{obj["Outlet"]};
    proc.outlet = Process::load_midi_outlet(writer, &proc);
  }

  if(auto port = obj.tryGet("Accent"))
  {
    JSONWriter writer{*port};
    proc.accent = Process::load_value_outlet(writer, &proc);
  }
  else
  {
    proc.accent
        = std::make_unique<Process::ValueOutlet>("Accent", Id<Process::Port>(1), &proc);
  }

  if(auto port = obj.tryGet("Slide"))
  {
    JSONWriter writer{*port};
    proc.slide = Process::load_value_outlet(writer, &proc);
  }
  else
  {
    proc.slide
        = std::make_unique<Process::ValueOutlet>("Slide", Id<Process::Port>(2), &proc);
  }
  proc.m_channel = obj["Channel"].toInt();
  proc.m_currentPattern = obj["Pattern"].toInt();
  if(auto v = obj.tryGet("LaneLabels"))
    proc.m_laneLabels = (Patternist::LaneLabels)std::clamp(
        v->toInt(), 0, (int)Patternist::LaneLabels::DrumName);
  proc.m_patterns <<= obj["Patterns"];
}

namespace Patternist
{
std::vector<std::pair<QString, ossia::value>>
ProcessModel::namedValues(const Process::ControlInlet& inlet) const
{
  if(&inlet != patternSelect.get())
    return {};
  return Process::StepGridInlets::patternNames(Process::patternRefs(m_patterns));
}

std::vector<Process::PatternRef>
ProcessModel::patternsOf(const Process::ControlInlet& inlet) const
{
  if(&inlet != patternSelect.get())
    return {};
  return Process::patternRefs(m_patterns);
}

void ProcessModel::loadPreset(const Process::Preset& preset)
{
  const rapidjson::Document doc = readJson(preset.data);
  // What the default implementation saved: the controls alone.
  if(doc.IsArray())
  {
    Process::loadFixedControls(doc.GetArray(), *this);
    return;
  }
  if(!doc.IsObject())
    return;

  JSONWriter w{doc};
  if(auto v = w.obj.tryGet("Patterns"))
  {
    std::vector<Pattern> pats;
    pats <<= *v;
    if(std::ssize(pats) > maxPatterns)
      pats.resize(maxPatterns);
    Process::setPatternIds(
        pats, Process::presetPatternIds(
                  Process::patternRefs(pats), Process::patternRefs(m_patterns),
                  patternSelect->savedSceneFollow()));
    setPatterns(pats);
  }
  if(auto v = w.obj.tryGet("Channel"))
    setChannel(v->toInt());
  if(auto v = w.obj.tryGet("LaneLabels"))
    setLaneLabels(
        (LaneLabels)std::clamp(v->toInt(), 0, (int)LaneLabels::DrumName));

  if(auto it = doc.FindMember("Controls"); it != doc.MemberEnd() && it->value.IsArray())
    Process::loadFixedControls(it->value.GetArray(), *this);
  else
    patternSelect->setValue(0);
}

Process::Preset ProcessModel::savePreset() const noexcept
{
  Process::Preset p;
  p.name = this->metadata().getName();
  p.key = {this->concreteKey(), {}};

  JSONReader r;
  r.stream.StartObject();
  r.stream.Key("Controls");
  Process::saveFixedControls(r, *this);
  r.obj["Channel"] = m_channel;
  r.obj["LaneLabels"] = (int)m_laneLabels;
  r.obj["Patterns"] = m_patterns;
  r.stream.EndObject();

  p.data = r.toByteArray();
  return p;
}
}
