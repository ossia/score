#include "Model.hpp"

#include <Process/Dataflow/CableCopy.hpp>
#include <Process/Dataflow/PortFactory.hpp>
#include <Process/Dataflow/PortSerialization.hpp>
#include <Process/Scene/SceneFollow.hpp>
#include <Process/Dataflow/UserPorts.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/PresetHelpers.hpp>
#include <Process/ProcessList.hpp>
#include <Process/Style/Volume.hpp>

#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Commands/Scenario/PasteAnchors.hpp>
#include <Scenario/Commands/Scene/SceneCommands.hpp>
#include <Scenario/Document/Interval/PatternRow.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>

#include <score/document/DocumentContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/EntityMapSerialization.hpp>
#include <score/model/EntitySerialization.hpp>
#include <score/tools/Bind.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/math.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <QScopedValueRollback>

#include <wobjectimpl.h>
W_OBJECT_IMPL(EffectSequencer::Model)
#include <EffectSequencer/Commands/EffectSequencerCommands.hpp>
#include <Nodal/GraphName.hpp>
#include <Nodal/Process.hpp>
#include <Nodal/SavedEnum.hpp>

namespace EffectSequencer
{
static float sane(float v, float def, float lo, float hi) noexcept
{
  return ossia::safe_isfinite(v) ? std::clamp(v, lo, hi) : def;
}

void normalize(Lane& l) noexcept
{
  const Lane def;
  l.mix = sane(l.mix, def.mix, 0.f, 1.f);
  l.pan = sane(l.pan, def.pan, -1.f, 1.f);
  l.volume = Process::boundedVolume(l.volume);
  l.cut = std::min(l.cut, CutMode::Output);
  l.plays = std::min(l.plays, Plays::DuringSteps);
}

QString restartsName()
{
  return QObject::tr("Restart at each step");
}

const std::array<QString, 3>& playsNames()
{
  static const std::array<QString, 3> names{
      QObject::tr("With the score"), QObject::tr("Always"),
      QObject::tr("Only during its steps")};
  return names;
}

bool isEnabled(const std::vector<Lane>& lanes, const Lane& l) noexcept
{
  return !l.bypassed && (l.solo || !ossia::any_of(lanes, [](auto& o) { return o.solo; }));
}

static std::unique_ptr<Process::ControlInlet>
makeIntensity(const Id<Process::Port>& id, QObject* parent)
{
  auto port = Process::StepGridInlets::makeVelocity(id, parent);
  port->setName(Model::tr("Intensity"));
  port->setDescription(Model::tr("Multiplies the intensity of the steps, from 0 to 1."));
  return port;
}

static std::unique_ptr<Process::ControlInlet>
makeInputLevel(const Id<Process::Port>& id, QObject* parent)
{
  auto port = std::make_unique<Process::FloatSlider>(
      0.f, 1.f, 1.f, Model::tr("Dry"), id, parent);
  port->setDescription(Model::tr(
      "What is heard of the input while no lane is on, from 0 to 1. Notes and values "
      "pass as they are, or not at 0."));
  return port;
}

Model::Model(
    const TimeVal& duration, const Id<Process::ProcessModel>& id,
    const score::DocumentContext& ctx, QObject* parent)
    : Process::ProcessModel{duration, id, Metadata<ObjectKey_k, Model>::get(), parent}
    , patternSelect{Process::StepGridInlets::makeFollowingPattern(Id<Process::Port>(1), this)}
    , quantization{Process::StepGridInlets::makeQuantization(Id<Process::Port>(2), this)}
    , fill{Process::StepGridInlets::makeFill(Id<Process::Port>(3), this)}
    , density{Process::StepGridInlets::makeDensity(Id<Process::Port>(4), this)}
    , velocity{makeIntensity(Id<Process::Port>(6), this)}
    , swing{Process::StepGridInlets::makeSwing(Id<Process::Port>(5), this)}
    , ratchet{Process::StepGridInlets::makeRatchet(Id<Process::Port>(7), this)}
    , pace{Process::StepGridInlets::makePace(Id<Process::Port>(8), this)}
    , repeatTime{Process::StepGridInlets::makeRepeatTime(Id<Process::Port>(9), this)}
    , inputLevel{makeInputLevel(Id<Process::Port>(15), this)}
    , m_context{ctx}
{
  // For 16 steps and a few lanes to be read in a node.
  setSize({500., 190.});
  metadata().setInstanceName(*this);
  init();
}

Model::~Model()
{
  m_propagation.clear();
  for(Process::ProcessModel& child : nodes)
    QObject::disconnect(&child, nullptr, this, nullptr);
  for(auto& port : signalIn)
    if(port)
      QObject::disconnect(port.get(), nullptr, this, nullptr);
  for(auto& port : signalOut)
    if(port)
      QObject::disconnect(port.get(), nullptr, this, nullptr);
}

std::optional<int64_t> Model::pictureRank(const QObject& object) const noexcept
{
  const auto it
      = ossia::find_if(m_lanes, [&](const auto& l) { return graph(l) == &object; });
  if(it == m_lanes.end())
    return std::nullopt;
  return it - m_lanes.begin();
}

std::vector<Process::ControlInlet*> Model::controls() const
{
  return {patternSelect.get(), quantization.get(), fill.get(),
          density.get(),       velocity.get(),     swing.get(),
          ratchet.get(),       pace.get(),         repeatTime.get(),
          inputLevel.get()};
}

void Model::init()
{
  sanitize();
  makeSignalPorts();
  // The grid is the whole body: no widget shows them there.
  for(auto port : controls())
    port->displayHandledExplicitly = false;
  patternSelect->visibleWhenFolded = true;
  listPorts();

  for(auto& port : signalIn)
    if(port)
      watch(*port);
  for(auto& port : signalOut)
    if(port)
      watch(*port);
  nodes.mutable_added.connect<&Model::childAdded>(this);
  nodes.removed.connect<&Model::childRemoved>(this);
  for(auto& l : m_lanes)
    if(const auto g = graph(l))
    {
      l.name = Nodal::GraphNames::loaded(*g, l.name);
      m_names.keep(*g, l.name);
    }
  for(Process::ProcessModel& child : nodes)
    watch(child);
  // The cables of a document come after its processes: until then, the ports are
  // those that were saved.
  m_signals = allSignals();
  // But for what propagates, whose port may never have been saved
  if(ossia::any_of(nodes, [](auto& child) { return Nodal::propagatesAudio(child); }))
  {
    m_listedOut |= 1 << NoteRack::outputIndex(Process::PortType::Audio);
    listPorts();
  }

  patternSelect->setValue(m_currentPattern);
  // The port is the only selector: what is saved, drawn and played follows it.
  connect(
      patternSelect.get(), &Process::ControlInlet::valueChanged, this,
      [this](const ossia::value& v) { selectPattern(ossia::convert<int>(v), false); });
}

static constexpr int32_t firstSignalId = 10;

Id<Process::Port> Model::signalId(Process::PortType type) noexcept
{
  return Id<Process::Port>{firstSignalId + int32_t(NoteRack::outputIndex(type))};
}

void Model::makeSignalPorts()
{
  for(std::size_t k = 0; k < signalCount; k++)
  {
    const auto type = NoteRack::outputTypes[k];
    const auto name = Process::portTypeKey(type);
    if(!signalIn[k])
      signalIn[k].reset(qobject_cast<Process::Inlet*>(Process::makePort(
          true, type, name + QStringLiteral(" In"), signalId(type), this)));
    if(signalOut[k])
      continue;
    signalOut[k].reset(qobject_cast<Process::Outlet*>(Process::makePort(
        false, type, name + QStringLiteral(" Out"), signalId(type), this)));
    if(type == Process::PortType::Audio)
      signalOut[k]->setPropagate(true);
  }
}

Process::Inlet* Model::inlet(Process::PortType type) const noexcept
{
  return signalIn[NoteRack::outputIndex(type)].get();
}

Process::Outlet* Model::outlet(Process::PortType type) const noexcept
{
  return signalOut[NoteRack::outputIndex(type)].get();
}

const Process::Port*
Model::portOnDemand(Process::PortType type, bool input) const noexcept
{
  if(!ossia::contains(NoteRack::outputTypes, type))
    return nullptr;
  if(input)
    return inlet(type);
  return outlet(type);
}

bool Model::hasInlet(Process::PortType type) const noexcept
{
  return m_listedIn >> NoteRack::outputIndex(type) & 1;
}

bool Model::hasOutlet(Process::PortType type) const noexcept
{
  return m_listedOut >> NoteRack::outputIndex(type) & 1;
}

Process::Inlets Model::listedInlets() const
{
  Process::Inlets res;
  for(std::size_t k = 0; k < signalCount; k++)
    if((m_listedIn >> k & 1) && signalIn[k])
      res.push_back(signalIn[k].get());
  return res;
}

Process::Outlets Model::listedOutlets() const
{
  Process::Outlets res;
  for(std::size_t k = 0; k < signalCount; k++)
    if((m_listedOut >> k & 1) && signalOut[k])
      res.push_back(signalOut[k].get());
  return res;
}

void Model::listPorts()
{
  m_inlets = listedInlets();
  for(auto port : controls())
    m_inlets.push_back(port);
  m_outlets = listedOutlets();
}

void Model::watch(Process::Port& port)
{
  connect(&port, &Process::Port::cablesChanged, this, &Model::updateSignals);
  connect(&port, &Process::Port::addressChanged, this, [this] { updateSignals(); });
}

void Model::watch(Process::ProcessModel& child)
{
  if(child.asHost())
    m_propagation.push_back(
        std::make_unique<Nodal::PropagationWatch>(child, [this, &child] {
          updateSignals();
          child.prettyNameChanged();
        }, [&child] { child.prettyNameChanged(); }));
  con(child.metadata(), &score::ModelMetadata::NameChanged, this,
      [this, &child] { graphRenamed(child); });
  if(auto nodal = qobject_cast<Nodal::Model*>(&child))
  {
    connect(nodal, &Nodal::Model::innerCablesChanged, this, &Model::updateSignals);
  }
  else
  {
    connect(&child, &Process::ProcessModel::inletsChanged, this, &Model::updateSignals);
    connect(&child, &Process::ProcessModel::outletsChanged, this, &Model::updateSignals);
  }
}

void Model::lanesRenamed(const std::vector<Lane>& before)
{
  for(const auto& l : m_lanes)
  {
    const auto g = graph(l);
    if(!g)
      continue;
    // One that comes back has its graph as it was
    const auto old = ossia::find_if(before, [&](auto& o) { return o.id == l.id; });
    if(old != before.end() && old->name != l.name)
    {
      {
        const QScopedValueRollback naming{m_naming, true};
        m_names.give(*g, l.name);
      }
      g->prettyNameChanged();
    }
    m_names.keep(*g, l.name);
  }
}

void Model::graphRenamed(const Process::ProcessModel& graph)
{
  if(m_naming)
    return;
  const auto it = ossia::find_if(m_lanes, [&](auto& l) { return l.graph == graph.id(); });
  if(it == m_lanes.end())
    return;
  auto name = m_names.own(graph);
  m_names.keep(graph, name);
  if(name == it->name)
    return;
  it->name = std::move(name);
  // What listened to it asked before the lane had it
  if(const auto g = this->graph(*it))
    g->prettyNameChanged();
  lanesChanged();
}

void Model::childAdded(Process::ProcessModel& child)
{
  watch(child);
  updateSignals();
}

void Model::childRemoved(const Process::ProcessModel& child)
{
  QObject::disconnect(&child, nullptr, this, nullptr);
  ossia::remove_erase_if(
      m_propagation, [&](const auto& w) { return &w->graph() == &child; });
  updateSignals();
}

LaneSignals Model::signalsOf(const Lane& l) const noexcept
{
  const auto process = graph(l);
  return process ? laneSignals(*process) : LaneSignals{};
}

LaneSignals Model::signals(int lane) const noexcept
{
  return ossia::valid_index(lane, m_signals) ? m_signals[lane] : LaneSignals{};
}

std::vector<LaneSignals> Model::allSignals() const
{
  std::vector<LaneSignals> res;
  res.reserve(m_lanes.size());
  for(const auto& l : m_lanes)
    res.push_back(signalsOf(l));
  return res;
}

LaneSignals Model::signalsUsed() const noexcept
{
  LaneSignals res;
  for(const auto& l : m_lanes)
  {
    const auto s = signalsOf(l);
    res.hears |= s.hears;
    res.gives |= s.gives;
  }
  return res;
}

const Model* sequencerOf(const Nodal::Model& graph) noexcept
{
  return qobject_cast<const Model*>(graph.parent());
}

bool Model::usedOutside(const Process::Port& port) noexcept
{
  return !port.cables().empty() || port.address().isSet();
}

void Model::updateSignals()
{
  if(holdsPorts())
    return;
  auto signals = allSignals();
  LaneSignals used;
  for(const auto& s : signals)
  {
    used.hears |= s.hears;
    used.gives |= s.gives;
  }
  for(std::size_t k = 0; k < signalCount; k++)
  {
    if(signalIn[k] && usedOutside(*signalIn[k]))
    {
      // The sound that no lane takes goes through
      if(NoteRack::outputTypes[k] == Process::PortType::Audio && !(used.hears >> k & 1))
        used.gives |= 1 << k;
      used.hears |= 1 << k;
    }
    if(signalOut[k] && usedOutside(*signalOut[k]))
      used.gives |= 1 << k;
  }

  const bool lanes = std::exchange(m_signals, std::move(signals)) != m_signals;
  const bool in = std::exchange(m_listedIn, used.hears) != used.hears;
  const bool out = std::exchange(m_listedOut, used.gives) != used.gives;
  if(in || out)
    listPorts();
  if(in)
    inletsChanged();
  if(out)
    outletsChanged();
  if(lanes)
    signalsChanged();
}

std::vector<Process::BypassPorts> Model::otherBypassPorts() const
{
  std::vector<Process::BypassPorts> res;
  bool first = true;
  for(std::size_t k = 0; k < signalCount; k++)
    if((m_listedIn & m_listedOut) >> k & 1)
      if(!std::exchange(first, false))
        res.push_back({signalIn[k].get(), signalOut[k].get()});
  return res;
}

std::optional<Process::BypassPorts> Model::bypassPorts() const noexcept
{
  for(std::size_t k = 0; k < signalCount; k++)
    if((m_listedIn & m_listedOut) >> k & 1)
      return Process::BypassPorts{signalIn[k].get(), signalOut[k].get()};
  return {};
}

void Model::sanitize()
{
  if(std::ssize(m_lanes) > maxLanes)
    m_lanes.resize(maxLanes);
  for(auto& l : m_lanes)
    normalize(l);
  if(m_patterns.empty())
    m_patterns.emplace_back();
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
  m_currentPattern = std::clamp(m_currentPattern, 0, int(m_patterns.size()) - 1);
  m_shown.reset(m_currentPattern);
  m_shown.setPatterns(m_patterns, false);
}

const Lane* Model::lane(int32_t id) const noexcept
{
  auto it = ossia::find_if(m_lanes, [&](auto& l) { return l.id == id; });
  return it != m_lanes.end() ? &*it : nullptr;
}

Process::ProcessModel* Model::graph(const Lane& l) const noexcept
{
  auto it = nodes.find(l.graph);
  return it != nodes.end() ? &*it : nullptr;
}

QString Model::childName(const Process::ProcessModel& graph) const
{
  const auto it = ossia::find_if(
      m_lanes, [&](auto& l) { return this->graph(l) == &graph; });
  return it != m_lanes.end() ? laneName(*it) : QString{};
}

bool Model::showChild(const Process::ProcessModel& graph) const
{
  const auto it = ossia::find_if(
      m_lanes, [&](const auto& l) { return this->graph(l) == &graph; });
  if(it == m_lanes.end())
    return false;
  setShownLane(it->id);
  return true;
}

const Process::ProcessModel* Model::shownChild() const noexcept
{
  const auto l = lane(m_shownLane);
  return l ? graph(*l) : nullptr;
}

Scenario::CellGrid Model::cellGrid() const
{
  using Cells = Scenario::CellGrid;
  Cells res{.group = 4, .smallest = {2, 3}, .largest = {8, 12}};
  const auto& p = pattern();
  const auto length = [&](const Lane& l) {
    const auto steps = p.find(l.id);
    return steps ? laneLength(p, *steps) : p.length;
  };
  for(const auto& l : m_lanes)
    res.columns = std::max(res.columns, length(l));
  res.cells.resize(res.columns * m_lanes.size());
  auto row = res.cells.begin();
  for(const auto& l : m_lanes)
  {
    const auto steps = p.find(l.id);
    const bool enabled = isEnabled(m_lanes, l);
    for(int i = 0, n = length(l); i < n; i++)
    {
      const auto state = steps ? stepState(p, *steps, i) : Process::StepState::Off;
      row[i] = {
          state == Process::StepState::On    ? Cells::On
          : state == Process::StepState::Tie ? Cells::Tied
                                             : Cells::Off,
          enabled};
    }
    row += res.columns;
  }
  return res;
}

void Model::onCellGridChanged(QObject& context, std::function<void()> f) const
{
  connect(this, &Model::lanesChanged, &context, f);
  connect(this, &Model::patternsChanged, &context, f);
  connect(this, &Model::shownPatternChanged, &context, f);
}

QString Model::laneName(const Lane& l) const
{
  if(!l.name.isEmpty())
    return l.name;
  const Process::ProcessModel* process = graph(l);
  if(!process)
    return tr("(missing)");
  if(auto nodal = qobject_cast<const Nodal::Model*>(process))
  {
    auto it = ossia::find_if(
        nodal->nodes, [&](auto& child) { return !nodal->ownsChild(child); });
    if(it == nodal->nodes.end())
      return tr("(empty)");
    process = &*it;
  }
  return Process::titleOf(*process);
}

int32_t Model::newLaneId() const noexcept
{
  int32_t id = 0;
  for(auto& l : m_lanes)
    id = std::max(id, l.id);
  for(auto& p : m_patterns)
    for(auto& l : p.lanes)
      id = std::max(id, l.lane);
  return id + 1;
}

void Model::setLanes(std::vector<Lane> l)
{
  if(std::ssize(l) > maxLanes)
    l.resize(maxLanes);
  for(auto& lane : l)
    normalize(lane);
  if(l == m_lanes)
    return;
  const auto before = std::exchange(m_lanes, std::move(l));
  lanesRenamed(before);
  updateSignals();
  lanesChanged();
}

void Model::setPatterns(std::vector<Pattern> p, int grown)
{
  if(p.empty() || p == m_patterns)
    return;
  if(std::ssize(p) > maxPatterns)
    p.resize(maxPatterns);
  for(auto& pat : p)
    normalize(pat);
  Process::setPatternIds(
      p, Process::loadedPatternIds(
             Process::patternRefs(p), patternSelect->savedSceneFollow()));
  m_patterns = std::move(p);
  m_shown.setPatterns(m_patterns, Scenario::followsScenes(*patternSelect));
  m_grown = grown;
  if(m_currentPattern >= std::ssize(m_patterns))
    setCurrentPattern(int(m_patterns.size()) - 1);
  patternsChanged();
}

void Model::setCurrentPattern(int n)
{
  selectPattern(n, true);
}

void Model::selectPattern(int n, bool asked)
{
  n = std::clamp(n, 0, maxPatterns - 1);

  // As in the pattern sequencer: selecting past the end makes empty patterns,
  // which go away when the selection comes back while they are untouched.
  bool changed = false;
  while(n >= std::ssize(m_patterns))
  {
    Pattern p;
    p.length = m_patterns[m_currentPattern].length;
    p.division = m_patterns[m_currentPattern].division;
    m_patterns.push_back(std::move(p));
    m_grown++;
    changed = true;
  }
  const auto follow = patternSelect->savedSceneFollow();
  if(changed)
    Process::setPatternIds(
        m_patterns,
        Process::loadedPatternIds(Process::patternRefs(m_patterns), follow));
  while(std::ssize(m_patterns) - 1 > n && m_grown > 0
        && !(follow && follow->plays(m_patterns.back().id)))
  {
    m_patterns.pop_back();
    m_grown--;
    changed = true;
  }

  const bool moved = std::exchange(m_currentPattern, n) != n;
  if(changed)
  {
    m_shown.setPatterns(m_patterns, Scenario::followsScenes(*patternSelect));
    patternsChanged();
  }
  if(moved)
  {
    currentPatternChanged(n);
    // With the scenes nobody chose it: only its place in the list is another
    if(!Scenario::followsScenes(*patternSelect))
      asked ? showPattern(n) : m_shown.follow(n);
  }
  if(ossia::convert<int>(patternSelect->value()) != m_currentPattern)
    patternSelect->setValue(m_currentPattern);
}

void Model::setRouting(Routing r)
{
  if(r != m_routing)
  {
    m_routing = r;
    routingChanged(r);
  }
}

void Model::setPlaying(Playing p)
{
  if(p == m_playing)
    return;
  const int before = std::exchange(m_playing, std::move(p)).pattern;
  if(m_playing.pattern != before)
    m_shown.follow(m_playing.pattern >= 0 ? m_playing.pattern : m_currentPattern);
  playingChanged();
}

void ProcessFactory::begin(
    const Process::ProcessModel& proc,
    const std::function<void(score::Command*)>& submit) const
{
  Scenario::Command::beginPatterns(proc, submit);
}

bool Model::isPatternEmpty(int index) const noexcept
{
  return !ossia::valid_index(index, m_patterns)
         || ossia::all_of(m_patterns[index].lanes, [](const Process::StepLane& l) {
              return ossia::all_of(l.steps, [](Process::StepState s) {
                return s == Process::StepState::Off;
              });
            });
}

score::Command* Model::makeEdit(const Process::PatternsEdit& edit) const
{
  return new EditPatterns{*this, edit};
}

void Model::saveScene(JSONReader& r, const Id<Process::Scene>& scene) const
{
  if(const int n = Scenario::patternOfScene(*patternSelect, scene, false);
     ossia::valid_index(n, m_patterns))
    savePattern(r, *this, m_patterns[n]);
  else
    SceneContent::saveScene(r, scene);
}

score::Command*
Model::loadScene(const rapidjson::Value& saved, const Id<Process::Scene>& to) const
{
  const int n = Scenario::patternOfScene(*patternSelect, to, true);
  auto pattern = loadPattern(saved, *this);
  if(!pattern || !ossia::valid_index(n, m_patterns))
    return nullptr;
  auto patterns = m_patterns;
  pattern->id = patterns[n].id;
  pattern->name = patterns[n].name;
  patterns[n] = std::move(*pattern);
  return new EditPatterns{*this, std::move(patterns)};
}

void savePattern(JSONReader& r, const Model& from, const Pattern& pattern)
{
  r.stream.StartObject();
  r.obj["Pattern"] = pattern;
  r.obj["OriginDocument"]
      = score::IDocument::copyOrigin(score::IDocument::documentContext(from).document);
  r.obj["Path"] = score::IDocument::unsafe_path(from).toString();
  r.stream.Key("Lanes");
  r.stream.StartArray();
  for(const auto& lane : from.lanes())
    r.stream.Int(lane.id);
  r.stream.EndArray();
  r.stream.EndObject();
}

static bool isCopyFrom(const rapidjson::Value& saved, const Model& model)
{
  const auto path = saved.FindMember("Path");
  return path != saved.MemberEnd() && path->value.IsString()
         && QString::fromUtf8(path->value.GetString())
                == score::IDocument::unsafe_path(model).toString()
         && Scenario::copiedFromHere(saved, score::IDocument::documentContext(model));
}

std::optional<Pattern> loadPattern(const rapidjson::Value& saved, const Model& to)
{
  if(!saved.IsObject())
    return {};
  const JSONWriter w{saved};
  const auto pattern = w.obj.tryGet("Pattern");
  const auto lanes = saved.FindMember("Lanes");
  if(!pattern || !pattern->obj.IsObject() || lanes == saved.MemberEnd()
     || !lanes->value.IsArray())
    return {};
  Pattern p;
  p <<= *pattern;
  std::vector<int32_t> from;
  for(const auto& id : lanes->value.GetArray())
    from.push_back(id.IsInt() ? id.GetInt() : 0);
  if(!isCopyFrom(saved, to)
     || !ossia::all_of(from, [&](int32_t id) { return to.lane(id); }))
  {
    const auto& here = to.lanes();
    for(auto& steps : p.lanes)
    {
      const auto at = ossia::find(from, steps.lane) - from.begin();
      steps.lane
          = at < std::ssize(here) && at < std::ssize(from) ? here[at].id : 0;
    }
    ossia::remove_erase_if(p.lanes, [](const auto& steps) { return steps.lane == 0; });
  }
  return p;
}

void Model::showPattern(int n)
{
  if(ossia::valid_index(n, m_patterns))
    m_shown.show(n);
}

void Model::showAddedPattern(int n)
{
  if(ossia::valid_index(n, m_patterns))
    m_shown.showAdded(n);
}

void Model::showPatternOnceGone(int n)
{
  m_shown.showOnceGone(n);
}

void Model::askPattern(int n)
{
  showPattern(n);
  patternAsked(n);
}

void Model::setDurationAndScale(const TimeVal& newDuration) noexcept
{
  setDuration(newDuration);
  for(Process::ProcessModel& n : nodes)
    n.setParentDuration(ExpandMode::Scale, newDuration);
}

void Model::setDurationAndGrow(const TimeVal& newDuration) noexcept
{
  setDuration(newDuration);
  for(Process::ProcessModel& n : nodes)
    n.setParentDuration(ExpandMode::GrowShrink, newDuration);
}

void Model::setDurationAndShrink(const TimeVal& newDuration) noexcept
{
  setDurationAndGrow(newDuration);
}

void Model::ancestorStartDateChanged()
{
  for(Process::ProcessModel& n : nodes)
    n.ancestorStartDateChanged();
  timeGridChanged();
}

void Model::ancestorTempoChanged()
{
  for(Process::ProcessModel& n : nodes)
    n.ancestorTempoChanged();
  timeGridChanged();
}

void Model::writeContent(JSONReader& s) const
{
  s.obj["Lanes"] = m_lanes;
  s.obj["Patterns"] = m_patterns;
  if(m_routing != Routing::Series)
    s.obj["Routing"] = magic_enum::enum_name(m_routing);
}

void Model::readContent(const rapidjson::Value& v)
{
  JSONWriter w{v};
  if(auto lanes = w.obj.tryGet("Lanes"))
    m_lanes <<= *lanes;
  if(auto patterns = w.obj.tryGet("Patterns"))
    m_patterns <<= *patterns;
  if(auto r = w.obj.tryGet("Routing"))
    m_routing = Nodal::savedEnum(*r, Routing::Series);
}

//! By their ids: whatever else is saved there is left.
void Model::takePorts(Process::Inlets in, Process::Outlets out)
{
  const auto take = [this](auto& ports, auto& to) {
    uint8_t listed = 0;
    for(auto port : ports)
    {
      const auto k = NoteRack::outputIndex(port->type());
      if(port->id() == signalId(port->type()) && !to[k])
      {
        to[k].reset(port);
        listed |= 1 << k;
      }
      else
      {
        delete port;
      }
    }
    return listed;
  };
  m_listedIn = take(in, signalIn);
  m_listedOut = take(out, signalOut);
}

void Model::write(DataStreamReader& s) const
{
  auto& st = s.stream();
  Process::readPorts(s, listedInlets(), listedOutlets());
  st << *patternSelect << *quantization << *fill << *density << *velocity << *swing
     << *ratchet << *pace << *repeatTime << *inputLevel;
  st << m_lanes << m_patterns << m_currentPattern << m_routing;
  st << (int32_t)nodes.size();
  for(const auto& node : nodes)
    s.readFrom(node);
  s.insertDelimiter();
}

void Model::read(DataStreamWriter& s)
{
  auto& st = s.stream();
  Process::Inlets in;
  Process::Outlets out;
  Process::writePorts(
      s, s.components.interfaces<Process::PortFactoryList>(), in, out, this);
  takePorts(std::move(in), std::move(out));
  for(auto port : {&patternSelect, &quantization, &fill, &density, &velocity,
                   &swing, &ratchet, &pace, &repeatTime, &inputLevel})
    *port = Process::load_control_inlet(s, this);
  st >> m_lanes >> m_patterns >> m_currentPattern >> m_routing;

  auto& pl = s.components.interfaces<Process::ProcessFactoryList>();
  int32_t count = 0;
  st >> count;
  for(; count-- > 0;)
  {
    if(auto proc = deserialize_interface(pl, s, m_context, this))
      nodes.add(proc);
    else
      SCORE_TODO;
  }
  s.checkDelimiter();
}

void Model::write(JSONReader& s) const
{
  s.stream.Key("Ports");
  s.stream.StartObject();
  Process::readPorts(s, listedInlets(), listedOutlets());
  s.stream.EndObject();
  s.obj["PatternSelect"] = *patternSelect;
  s.obj["Quantization"] = *quantization;
  s.obj["Fill"] = *fill;
  s.obj["Density"] = *density;
  s.obj["Velocity"] = *velocity;
  s.obj["Swing"] = *swing;
  s.obj["Ratchet"] = *ratchet;
  s.obj["Pace"] = *pace;
  s.obj["RepeatTime"] = *repeatTime;
  s.obj["Input"] = *inputLevel;
  s.obj["CurrentPattern"] = m_currentPattern;
  writeContent(s);
  s.obj["Nodes"] = nodes;
}

void Model::read(JSONWriter& s)
{
  if(auto ports = s.obj.tryGet("Ports"); ports && ports->obj.IsObject())
  {
    JSONWriter w{*ports};
    Process::Inlets in;
    Process::Outlets out;
    Process::writePorts(
        w, s.components.interfaces<Process::PortFactoryList>(), in, out, this);
    takePorts(std::move(in), std::move(out));
  }
  const auto control = [&](const QString& key) {
    JSONWriter w{s.obj[key]};
    return Process::load_control_inlet(w, this);
  };
  patternSelect = control("PatternSelect");
  quantization = control("Quantization");
  fill = control("Fill");
  density = control("Density");
  swing = control("Swing");
  using Inlets = Process::StepGridInlets;
  const auto optional = [&](const QString& key, auto make, int id) {
    return s.obj.tryGet(key) ? control(key) : make(Id<Process::Port>(id), this);
  };
  velocity = optional("Velocity", &makeIntensity, 6);
  // Files from before it was called so
  if(velocity->name() == QLatin1String("Velocity"))
    velocity->setName(tr("Intensity"));
  ratchet = optional("Ratchet", &Inlets::makeRatchet, 7);
  pace = optional("Pace", &Inlets::makePace, 8);
  repeatTime = optional("RepeatTime", &Inlets::makeRepeatTime, 9);
  inputLevel = optional("Input", &makeInputLevel, 15);
  if(auto v = s.obj.tryGet("CurrentPattern"))
    m_currentPattern = v->toInt();
  readContent(s.base);

  auto& pl = s.components.interfaces<Process::ProcessFactoryList>();
  for(const auto& json : s.obj["Nodes"].toArray())
  {
    JSONObject::Deserializer des{json};
    if(auto p = deserialize_interface(pl, des, m_context, this))
      nodes.add(p);
    else
      SCORE_TODO;
  }
}

std::vector<std::pair<QString, ossia::value>>
Model::namedValues(const Process::ControlInlet& inlet) const
{
  if(&inlet != patternSelect.get())
    return {};
  return Process::StepGridInlets::patternNames(Process::patternRefs(m_patterns));
}

std::vector<Process::PatternRef>
Model::patternsOf(const Process::ControlInlet& inlet) const
{
  if(&inlet != patternSelect.get())
    return {};
  return Process::patternRefs(m_patterns);
}

void Model::loadPreset(const Process::Preset& preset)
{
  const rapidjson::Document doc = readJson(preset.data);
  if(!doc.IsObject())
    return;

  const HoldPorts hold{*this};
  JSONWriter w{doc};
  if(auto v = w.obj.tryGet("Patterns"))
  {
    std::vector<Pattern> patterns;
    patterns <<= *v;
    Process::setPatternIds(
        patterns, Process::presetPatternIds(
                      Process::patternRefs(patterns), Process::patternRefs(m_patterns),
                      patternSelect->savedSceneFollow()));
    setPatterns(std::move(patterns));
  }
  if(auto v = w.obj.tryGet("Routing"))
    setRouting(Nodal::savedEnum(*v, Routing::Series));
  if(auto it = doc.FindMember("Controls"); it != doc.MemberEnd() && it->value.IsArray())
    Process::loadFixedControls(it->value.GetArray(), *this);

  Scenario::Command::loadHostPresetChildren(*this, preset.data);
  if(auto v = w.obj.tryGet("Lanes"))
  {
    std::vector<Lane> lanes;
    lanes <<= *v;
    setLanes(std::move(lanes));
  }
}

bool Model::presetChangesPorts(const Process::Preset& preset) const noexcept
{
  return !Scenario::Command::hostPresetKeepsChildren(*this, preset);
}

Process::Preset Model::savePreset() const noexcept
{
  Process::Preset p;
  p.name = this->metadata().getName();
  p.key = {this->concreteKey(), {}};

  std::vector<const Process::ProcessModel*> vp{this};
  std::vector<Path<Process::ProcessModel>> vpath{*this};
  const auto& ctx = score::IDocument::documentContext(*this);

  JSONReader r;
  r.stream.StartObject();
  r.stream.Key("Controls");
  Process::saveFixedControls(r, *this);
  r.obj["Lanes"] = m_lanes;
  r.obj["Patterns"] = m_patterns;
  r.obj["Routing"] = magic_enum::enum_name(m_routing);
  r.obj["Nodes"] = this->nodes;
  r.obj["Cables"] = Process::cablesToCopy(vp, vpath, ctx);
  r.stream.EndObject();

  p.data = r.toByteArray();
  return p;
}
}

template <>
SCORE_PLUGIN_NODAL_EXPORT void DataStreamReader::read(const EffectSequencer::Lane& l)
{
  m_stream << l.id << l.mix << l.pan << l.volume << l.graph << l.name << l.cut << l.bypassed
           << l.solo << l.heldNotes << l.plays << l.restarts;
}

template <>
SCORE_PLUGIN_NODAL_EXPORT void DataStreamWriter::write(EffectSequencer::Lane& l)
{
  m_stream >> l.id >> l.mix >> l.pan >> l.volume >> l.graph >> l.name >> l.cut >> l.bypassed
      >> l.solo >> l.heldNotes >> l.plays >> l.restarts;
}

template <>
SCORE_PLUGIN_NODAL_EXPORT void JSONReader::read(const EffectSequencer::Lane& l)
{
  stream.StartObject();
  obj["Id"] = l.id;
  obj["Graph"] = l.graph;
  if(!l.name.isEmpty())
    obj["Name"] = l.name;
  obj["Mix"] = l.mix;
  obj["Pan"] = l.pan;
  obj["Volume"] = l.volume;
  obj["Cut"] = magic_enum::enum_name(l.cut);
  obj["Bypassed"] = l.bypassed;
  obj["Solo"] = l.solo;
  if(!l.heldNotes)
    obj["HeldNotes"] = false;
  if(l.plays != EffectSequencer::Plays::WithScore)
    obj["Plays"] = magic_enum::enum_name(l.plays);
  if(l.restarts)
    obj["Restarts"] = true;
  stream.EndObject();
}

template <>
SCORE_PLUGIN_NODAL_EXPORT void JSONWriter::write(EffectSequencer::Lane& l)
{
  l.id = obj["Id"].toInt();
  l.graph <<= obj["Graph"];
  if(auto v = obj.tryGet("Name"))
    l.name = v->toString();
  l.mix = obj["Mix"].toDouble();
  l.pan = obj["Pan"].toDouble();
  l.volume = obj["Volume"].toDouble();
  if(auto v = obj.tryGet("Cut"))
    l.cut = Nodal::savedEnum(*v, EffectSequencer::CutMode::Both);
  if(auto v = obj.tryGet("Bypassed"))
    l.bypassed = v->toBool();
  l.solo = obj["Solo"].toBool();
  if(auto v = obj.tryGet("HeldNotes"))
    l.heldNotes = v->toBool();
  if(auto v = obj.tryGet("Plays"))
    l.plays = Nodal::savedEnum(*v, EffectSequencer::Plays::WithScore);
  if(auto v = obj.tryGet("Restarts"))
    l.restarts = v->toBool();
}

template <>
void DataStreamReader::read(const EffectSequencer::Model& p)
{
  p.write(*this);
}

template <>
void DataStreamWriter::write(EffectSequencer::Model& p)
{
  p.read(*this);
}

template <>
void JSONReader::read(const EffectSequencer::Model& p)
{
  p.write(*this);
}

template <>
void JSONWriter::write(EffectSequencer::Model& p)
{
  p.read(*this);
}
