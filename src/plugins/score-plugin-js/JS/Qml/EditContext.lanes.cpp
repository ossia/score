// The lanes of the effect sequencers, the pads of the note racks.
#include <Process/Dataflow/UserPorts.hpp>
#include <Process/ProcessList.hpp>
#include <Process/Style/Volume.hpp>

#include <Scenario/Commands/CommandAPI.hpp>

#include <JS/Qml/EditContext.hpp>
#include <JS/Qml/ParseOptions.hpp>

#include <ossia/detail/algorithms.hpp>

namespace JS
{
QVariantList EditJsContext::lanes(QObject* obj)
{
  obj = unwrap(obj);
  return isLauncher(obj) ? launcherLanes(obj) : sequencerLanes(obj);
}

int EditJsContext::addLane(QObject* obj, QJSValue lane, double index)
{
  if(!readArguments("addLane", {&obj}, {}, {&lane}))
    return -1;
  obj = unwrap(obj);
  return isLauncher(obj) ? addLauncherLane(obj, lane, index)
                         : addSequencerLane(obj, lane, index);
}

void EditJsContext::setLane(QObject* obj, QJSValue lane, QJSValue settings)
{
  if(!readArguments("setLane", {&obj}, {&lane}, {&settings}))
    return;
  obj = unwrap(obj);
  if(isLauncher(obj))
    setLauncherLane(obj, lane, settings, "setLane");
  else
    setSequencerLane(obj, lane, settings, "setLane");
}

void EditJsContext::removeLane(QObject* obj, QJSValue lane)
{
  if(!readArguments("removeLane", {&obj}, {&lane}))
    return;
  obj = unwrap(obj);
  if(isLauncher(obj))
    removeLauncherLane(obj, lane);
  else
    removeSequencerLane(obj, lane);
}

void EditJsContext::moveLane(QObject* obj, QJSValue lane, QJSValue index)
{
  if(!readArguments("moveLane", {&obj}, {&lane, &index}))
    return;
  obj = unwrap(obj);
  if(isLauncher(obj))
    moveLauncherLane(obj, lane, index);
  else
    moveSequencerLane(obj, lane, index);
}
}

#if __has_include(<EffectSequencer/Commands/EffectSequencerCommands.hpp>)
#include <EffectSequencer/Commands/EffectSequencerCommands.hpp>
#include <EffectSequencer/LaneSeam.hpp>

#include <NoteRack/Commands/NoteRackCommands.hpp>
#include <NoteRack/Process.hpp>

#include <algorithm>
#include <string_view>

namespace JS
{
namespace
{
using Sequencer = EffectSequencer::Model;

//! The settings of a lane or a pad, read one after the other: false once one of
//! them, which has been raised, is wrong.
struct SettingsReader
{
  const EditJsContext& self;
  const QJSValue& settings;
  const char* function{};
  bool ok{true};

  bool wrong(const QString& what)
  {
    self.raise(QStringLiteral("Editor.%1: %2").arg(QLatin1String(function), what));
    return ok = false;
  }
  bool has(const char* key) const
  {
    return ok && settings.hasProperty(QLatin1String(key));
  }
  QJSValue at(const char* key) const { return settings.property(QLatin1String(key)); }

  void read(const char* key, bool& to)
  {
    if(!has(key))
      return;
    const auto v = at(key);
    if(v.isBool())
      to = v.toBool();
    else
      wrong(QStringLiteral("%1 must be true or false").arg(QLatin1String(key)));
  }
  void read(const char* key, float& to, double min, double max)
  {
    if(!has(key))
      return;
    const auto v = finiteNumber(at(key));
    if(v && *v >= min && *v <= max)
      to = float(*v);
    else
      wrong(QStringLiteral("%1 must be from %2 to %3")
                .arg(QLatin1String(key))
                .arg(min)
                .arg(max));
  }
  //! More than 0 dB is 0 dB
  void readVolume(float& to)
  {
    if(!has("volume"))
      return;
    const auto v = finiteNumber(at("volume"));
    if(v && *v >= 0.)
      to = Process::boundedVolume(float(*v));
    else
      wrong(QStringLiteral("the volume must be a positive number"));
  }
  void read(const char* key, uint8_t& note)
  {
    if(!has(key))
      return;
    const auto v = wholeNumber(at(key));
    if(v && *v >= 0 && *v <= 127)
      note = uint8_t(*v);
    else
      wrong(QStringLiteral("%1 must be a note from 0 to 127").arg(QLatin1String(key)));
  }
  void read(const char* key, QString& to)
  {
    if(has(key))
      to = at(key).toString();
  }
};

//! What a new lane or a new pad has in it, among its settings.
struct NewProcess
{
  std::optional<UuidKey<Process::ProcessModel>> key;
  QString data;
  //! The settings without them, or a name
  QJSValue settings;
};

Sequencer* sequencer(const EditJsContext& self, QObject* obj, const char* function)
{
  obj = self.unwrap(obj);
  auto res = qobject_cast<Sequencer*>(obj);
  if(!res)
    self.raise(QStringLiteral("Editor.%1: expected an effect sequencer, got %2")
                   .arg(QLatin1String(function), describeObject(obj)));
  return res;
}

struct LaneOf
{
  Sequencer* sequencer{};
  int index{-1};
  explicit operator bool() const noexcept { return index >= 0; }
  const EffectSequencer::Lane& lane() const { return sequencer->lanes()[index]; }
};

LaneOf findLane(
    const EditJsContext& self, QObject* obj, const QJSValue& lane, const char* function)
{
  const auto seq = sequencer(self, obj, function);
  if(!seq)
    return {};
  const auto& lanes = seq->lanes();
  int index = -1;
  if(lane.isNumber())
  {
    index = placeIn(lane, lanes);
  }
  else if(lane.isString())
  {
    const auto name = lane.toString();
    const auto it = ossia::find_if(
        lanes, [&](const auto& l) { return seq->laneName(l) == name; });
    if(it != lanes.end())
      index = int(it - lanes.begin());
  }
  if(!ossia::valid_index(index, lanes))
  {
    self.raise(QStringLiteral("Editor.%1: no lane \"%2\" in %3")
                   .arg(QLatin1String(function), lane.toString(), describeObject(seq)));
    return {};
  }
  return {seq, index};
}

//! Nothing, after raising it, when there is no such process.
std::optional<NewProcess> newProcess(
    EditJsContext& self, const score::DocumentContext& ctx, const QJSValue& settings,
    const char* function)
{
  NewProcess res;
  if(!settings.isObject())
  {
    res.settings = settings;
    return res;
  }
  if(hasOption(settings, "process"))
  {
    const auto name = settings.property("process").toString();
    const auto factory = findProcess(ctx, name);
    if(!factory)
    {
      self.raise(QStringLiteral("Editor.%1: there is no process named \"%2\"")
                     .arg(QLatin1String(function), name));
      return std::nullopt;
    }
    res.key = factory->concreteKey();
  }
  if(hasOption(settings, "data"))
    res.data = settings.property("data").toString();
  if(res.data.startsWith('<'))
    res.data = self.locateFilePath(res.data);
  res.settings = settings;
  return res;
}

NoteRack::Model* rackOf(const EditJsContext& self, QObject* obj, const char* function)
{
  obj = self.unwrap(obj);
  const auto res = qobject_cast<NoteRack::Model*>(obj);
  if(!res)
    self.raise(QStringLiteral("Editor.%1: expected a note rack, got %2")
                   .arg(QLatin1String(function), describeObject(obj)));
  return res;
}

int padIndex(const NoteRack::Model& rack, const QJSValue& pad)
{
  const auto& pads = rack.pads();
  if(pad.isNumber())
    return placeIn(pad, pads);
  const auto name = pad.toString();
  const auto it
      = ossia::find_if(pads, [&](const auto& p) { return rack.padName(p) == name; });
  return it != pads.end() ? int(it - pads.begin()) : -1;
}

struct PadOf
{
  NoteRack::Model* rack{};
  int index{-1};
  explicit operator bool() const noexcept { return index >= 0; }
  const NoteRack::Pad& pad() const { return rack->pads()[index]; }
};

PadOf findPad(
    const EditJsContext& self, QObject* obj, const QJSValue& pad, const char* function)
{
  const auto rack = rackOf(self, obj, function);
  if(!rack)
    return {};
  const int index = padIndex(*rack, pad);
  if(index < 0)
    self.raise(QStringLiteral("Editor.%1: no pad \"%2\" in %3")
                   .arg(QLatin1String(function), pad.toString(), describeObject(rack)));
  return {rack, index};
}

//! -1 for the current one, and when there is none such.
int findPattern(
    const EditJsContext& self, const Sequencer& seq, int pattern, const char* function)
{
  if(pattern < 0)
    return seq.currentPattern();
  if(ossia::valid_index(pattern, seq.patterns()))
    return pattern;
  self.raise(QStringLiteral("Editor.%1: no pattern %2 in %3")
                 .arg(QLatin1String(function))
                 .arg(pattern)
                 .arg(describeObject(&seq)));
  return -1;
}
}

bool holdsLanesOrPads(const QObject* obj)
{
  return qobject_cast<const Sequencer*>(obj)
         || qobject_cast<const NoteRack::Model*>(obj);
}

Process::ProcessModel* createInLaneOrPad(
    Scenario::Command::Macro& m, const QObject& host,
    const Process::ProcessModelFactory& factory, const QString& data,
    const score::DocumentContext& ctx)
{
  const auto key = factory.concreteKey();
  Process::ProcessModel* graph{};
  if(auto seq = qobject_cast<const Sequencer*>(&host))
  {
    const auto lane = seq->lane(EffectSequencer::addLane(m, *seq, -1, key, data, ctx));
    graph = lane ? seq->graph(*lane) : nullptr;
    // What holds processes is the graph of the lane itself.
    if(graph && graph->concreteKey() == key)
      return graph;
  }
  else if(auto rack = qobject_cast<const NoteRack::Model*>(&host))
  {
    const auto pad
        = rack->pad(NoteRack::addPad(m, *rack, -1, rack->freeNote(), key, data, ctx));
    graph = pad ? rack->graph(*pad) : nullptr;
  }
  const auto in = graph ? Process::asHost(graph) : nullptr;
  if(!in)
    return nullptr;
  // Next to the ports of the graph
  auto& children = in->childProcesses();
  const auto it = ossia::find_if(
      children, [&](const Process::ProcessModel& p) { return !in->ownsChild(p); });
  return it != children.end() ? &*it : nullptr;
}

static std::optional<int> stepArgument(const QVariant& v)
{
  if(!v.isValid())
    return 0;
  if(const auto type = v.typeId();
     type != QMetaType::Bool && type != QMetaType::Int && type != QMetaType::Double)
    return std::nullopt;
  const double d = v.toDouble();
  return d == 0. || d == 1. || d == 2. ? std::optional{int(d)} : std::nullopt;
}

static QString cutName(EffectSequencer::CutMode c)
{
  switch(c)
  {
    case EffectSequencer::CutMode::Input:
      return QStringLiteral("input");
    case EffectSequencer::CutMode::Output:
      return QStringLiteral("output");
    case EffectSequencer::CutMode::Both:
      break;
  }
  return QStringLiteral("both");
}

static QString playsName(EffectSequencer::Plays p)
{
  switch(p)
  {
    case EffectSequencer::Plays::Always:
      return QStringLiteral("always");
    case EffectSequencer::Plays::DuringSteps:
      return QStringLiteral("steps");
    case EffectSequencer::Plays::WithScore:
      break;
  }
  return QStringLiteral("score");
}

QVariantList EditJsContext::sequencerLanes(QObject* obj)
{
  QVariantList res;
  const auto seq = sequencer(*this, obj, "lanes");
  if(!seq)
    return res;
  res.reserve(seq->lanes().size());
  const auto types = [](auto has) {
    QStringList res;
    for(auto type : NoteRack::outputTypes)
      if(has(type))
        res.push_back(Process::portTypeKey(type));
    return res;
  };
  for(const auto& l : seq->lanes())
  {
    const auto signals_of = seq->signalsOf(l);
    res.push_back(
        QVariantMap{
            {"name", seq->laneName(l)},
            {"bypassed", l.bypassed},
            {"solo", l.solo},
            {"cut", cutName(l.cut)},
            {"plays", playsName(l.plays)},
            {"restarts", l.restarts},
            {"mix", l.mix},
            {"pan", l.pan},
            {"volume", l.volume},
            {"hears", types([&](auto t) { return signals_of.hasIn(t); })},
            {"gives", types([&](auto t) { return signals_of.hasOut(t); })}});
  }
  return res;
}

int EditJsContext::addSequencerLane(QObject* obj, const QJSValue& lane, double index)
{
  const auto seq = sequencer(*this, obj, "addLane");
  const auto doc = ctx();
  const auto place
      = seq && doc ? newPlace(index, seq->lanes().size(), "addLane") : std::nullopt;
  const auto made = place ? newProcess(*this, *doc, lane, "addLane") : std::nullopt;
  if(!made)
    return -1;

  auto [m, call] = macro(*doc);
  const auto id = EffectSequencer::addLane(
      *m, *seq, *place, made->key.value_or(EffectSequencer::laneGraphKey()), made->data,
      *doc);
  const auto& lanes = seq->lanes();
  const auto it = ossia::find_if(lanes, [&](const auto& l) { return l.id == id; });
  if(id == 0 || it == lanes.end())
  {
    call.rollback();
    raise(QStringLiteral("Editor.addLane: %1 cannot have this lane")
              .arg(describeObject(seq)));
    return -1;
  }
  const int at = int(it - lanes.begin());
  if(!setSequencerLane(seq, at, made->settings, "addLane"))
  {
    call.rollback();
    return -1;
  }
  return at;
}

bool EditJsContext::setSequencerLane(
    QObject* obj, const QJSValue& lane, const QJSValue& settings, const char* function)
{
  const auto l = findLane(*this, obj, lane, function);
  const auto doc = ctx();
  if(!l || !doc)
    return false;
  auto res = l.lane();
  if(settings.isString())
  {
    res.name = settings.toString();
  }
  else
  {
    const bool adding = std::string_view{function} == "addLane";
    if(!(adding ? checkOptions(
                      settings, function,
                      {"name", "bypassed", "solo", "cut", "plays", "restarts", "mix", "pan",
                       "volume", "hears", "gives", "process", "data"})
                : checkOptions(
                      settings, function,
                      {"name", "bypassed", "solo", "cut", "plays", "restarts", "mix", "pan",
                       "volume", "hears", "gives"})))
      return false;
    SettingsReader r{*this, settings, function};
    // What it shows is given back: it still has none of its own
    QString name = l.sequencer->laneName(res);
    r.read("name", name);
    if(name != l.sequencer->laneName(res))
      res.name = std::move(name);
    r.read("bypassed", res.bypassed);
    r.read("solo", res.solo);
    r.read("restarts", res.restarts);
    r.read("mix", res.mix, 0., 1.);
    r.read("pan", res.pan, -1., 1.);
    r.readVolume(res.volume);
    if(r.has("cut"))
    {
      using enum EffectSequencer::CutMode;
      const auto name = r.at("cut").toString();
      const auto modes = {Both, Input, Output};
      const auto it = ossia::find_if(modes, [&](auto c) { return cutName(c) == name; });
      if(it != modes.end())
        res.cut = *it;
      else
        r.wrong(
            QStringLiteral("the cut must be \"both\", \"input\" or \"output\""));
    }
    if(r.has("plays"))
    {
      using enum EffectSequencer::Plays;
      const auto name = r.at("plays").toString();
      const auto modes = {WithScore, Always, DuringSteps};
      const auto it = ossia::find_if(modes, [&](auto p) { return playsName(p) == name; });
      if(it != modes.end())
        res.plays = *it;
      else
        r.wrong(
            QStringLiteral("plays must be \"score\", \"always\" or \"steps\""));
    }
    if(!r.ok)
      return false;
  }
  if(res == l.lane())
    return true;
  auto lanes = l.sequencer->lanes();
  lanes[l.index] = std::move(res);
  auto [m, _] = macro(*doc);
  submit(*m, new EffectSequencer::EditLanes{*l.sequencer, std::move(lanes)});
  return true;
}

void EditJsContext::removeSequencerLane(QObject* obj, const QJSValue& lane)
{
  const auto l = findLane(*this, obj, lane, "removeLane");
  const auto doc = ctx();
  if(!l || !doc)
    return;
  auto [m, _] = macro(*doc);
  EffectSequencer::removeLane(*m, *l.sequencer, l.lane().id);
}

void EditJsContext::moveSequencerLane(
    QObject* obj, const QJSValue& lane, const QJSValue& index)
{
  const auto l = findLane(*this, obj, lane, "moveLane");
  const auto doc = ctx();
  if(!l || !doc)
    return;
  const int to = placeIn(index, l.sequencer->lanes());
  if(to < 0)
    return raise(QStringLiteral("Editor.moveLane: no lane has the index %1")
                     .arg(index.toString()));
  auto lanes = EffectSequencer::movedLane(*l.sequencer, l.lane().id, to);
  if(lanes == l.sequencer->lanes())
    return;
  auto [m, _] = macro(*doc);
  submit(*m, new EffectSequencer::EditLanes{*l.sequencer, std::move(lanes)});
}

QObject* EditJsContext::laneContent(QObject* obj, QJSValue lane)
{
  if(!readArguments("laneContent", {&obj}, {&lane}))
    return ret(nullptr);
  const auto l = findLane(*this, obj, lane, "laneContent");
  return ret(l ? l.sequencer->graph(l.lane()) : nullptr);
}

QVariantList EditJsContext::laneSteps(QObject* obj, QJSValue lane, int pattern)
{
  if(!readArguments("laneSteps", {&obj}, {&lane}))
    return {};
  QVariantList res;
  const auto l = findLane(*this, obj, lane, "laneSteps");
  const int n = l ? findPattern(*this, *l.sequencer, pattern, "laneSteps") : -1;
  if(n < 0)
    return res;
  const auto& p = l.sequencer->patterns()[n];
  const auto steps = p.find(l.lane().id);
  const int length = steps ? laneLength(p, *steps) : p.length;
  res.reserve(length);
  for(int i = 0; i < length; i++)
    res.push_back(steps ? int(stepState(p, *steps, i)) : 0);
  return res;
}

void EditJsContext::setLaneSteps(
    QObject* obj, QJSValue lane, QVariantList steps, int pattern)
{
  if(!readArguments("setLaneSteps", {&obj}, {&lane}))
    return;
  const auto l = findLane(*this, obj, lane, "setLaneSteps");
  const auto doc = ctx();
  const int n = l && doc ? findPattern(*this, *l.sequencer, pattern, "setLaneSteps") : -1;
  if(n < 0)
    return;
  if(steps.size() > EffectSequencer::Pattern::maxLength)
  {
    raise(QStringLiteral("Editor.setLaneSteps: a pattern has at most %1 steps")
              .arg(EffectSequencer::Pattern::maxLength));
    return;
  }

  std::vector<int> values;
  values.reserve(steps.size());
  for(const auto& step : steps)
  {
    const auto value = stepArgument(step);
    if(!value)
    {
      raise(QStringLiteral("Editor.setLaneSteps: step %1 is not 0, 1, 2 or a boolean")
                .arg(values.size()));
      return;
    }
    values.push_back(*value);
  }

  auto patterns = l.sequencer->patterns();
  auto& p = patterns[n];
  p.length = std::max(p.length, int(steps.size()));
  auto& to = p.lane(l.lane().id);
  if(to.length > 0)
    to.length = std::max(to.length, int(steps.size()));
  normalize(p);
  using Process::StepState;
  for(int i = 0; i < std::ssize(to.steps); i++)
  {
    const int v = ossia::valid_index(i, values) ? values[i] : 0;
    // Only what is on goes on.
    const bool on = i > 0 && to.steps[i - 1] != StepState::Off;
    to.steps[i] = v == 2 && on ? StepState::Tie : v != 0 ? StepState::On : StepState::Off;
  }
  auto [m, _] = macro(*doc);
  submit(*m, new EffectSequencer::EditPatterns{*l.sequencer, std::move(patterns)});
}

static QString gateText(NoteRack::Gate gate)
{
  return gate == NoteRack::Gate::Toggle ? QStringLiteral("toggle")
                                        : QStringLiteral("hold");
}

static std::optional<NoteRack::Gate> gateFromText(const QString& text)
{
  for(const auto gate : {NoteRack::Gate::Hold, NoteRack::Gate::Toggle})
    if(text == gateText(gate))
      return gate;
  return std::nullopt;
}

QVariantList EditJsContext::pads(QObject* obj)
{
  QVariantList res;
  const auto rack = rackOf(*this, obj, "pads");
  if(!rack)
    return res;
  const auto& pads = rack->pads();
  res.reserve(pads.size());
  for(const auto& p : pads)
  {
    QVariantList cuts;
    for(int i = 0; i < std::ssize(pads); i++)
      if(ossia::contains(p.cuts, pads[i].id))
        cuts.push_back(i);
    res.push_back(
        QVariantMap{
            {"name", rack->padName(p)},
            {"note", p.note},
            {"upTo",
             p.notesAbove > 0 ? QVariant{p.lastNote()} : QVariant::fromValue(nullptr)},
            {"sends", p.sends ? QVariant{*p.sends} : QVariant::fromValue(nullptr)},
            {"color", p.color.name()},
            {"volume", p.volume},
            {"pan", p.pan},
            {"muted", p.mute},
            {"solo", p.solo},
            {"gate",
             p.gate ? QVariant{gateText(*p.gate)} : QVariant::fromValue(nullptr)},
            {"cuts", cuts},
            {"cutsItself", p.cutsItself},
            {"runsFreely", p.runsFreely}});
  }
  return res;
}

bool EditJsContext::readRackSettings(QObject* obj, QVariantMap& res)
{
  const auto rack = qobject_cast<NoteRack::Model*>(obj);
  if(rack)
    res = {{"gate", gateText(rack->gate())}};
  return rack;
}

bool EditJsContext::changeRackSettings(QObject* obj, const QJSValue& settings)
{
  const auto rack = qobject_cast<NoteRack::Model*>(obj);
  if(!rack)
    return false;
  const auto doc = ctx();
  if(!doc || !checkOptions(settings, "set", {"gate"}) || !settings.hasProperty("gate"))
    return true;
  const auto gate = gateFromText(settings.property("gate").toString());
  if(!gate)
  {
    raise(QStringLiteral("Editor.set: the gate must be \"hold\" or \"toggle\""));
  }
  else if(*gate != rack->gate())
  {
    auto [m, _] = macro(*doc);
    submit(*m, new NoteRack::SetGate{*rack, *gate});
  }
  return true;
}

int EditJsContext::addPad(QObject* obj, QJSValue pad, double index)
{
  if(!readArguments("addPad", {&obj}, {}, {&pad}))
    return -1;
  const auto rack = rackOf(*this, obj, "addPad");
  const auto doc = ctx();
  const auto place
      = rack && doc ? newPlace(index, rack->pads().size(), "addPad") : std::nullopt;
  const auto made = place ? newProcess(*this, *doc, pad, "addPad") : std::nullopt;
  if(!made)
    return -1;

  auto [m, call] = macro(*doc);
  const auto note = rack->freeNote();
  const auto id
      = made->key
            ? NoteRack::addPad(*m, *rack, *place, note, *made->key, made->data, *doc)
            : NoteRack::addPad(*m, *rack, *place, note);
  const auto& pads = rack->pads();
  const auto it = ossia::find_if(pads, [&](const auto& p) { return p.id == id; });
  if(id == 0 || it == pads.end())
  {
    call.rollback();
    raise(QStringLiteral("Editor.addPad: %1 cannot have this pad")
              .arg(describeObject(rack)));
    return -1;
  }
  const int at = int(it - pads.begin());
  if(!editPad(rack, at, made->settings, "addPad"))
  {
    call.rollback();
    return -1;
  }
  return at;
}

bool EditJsContext::editPad(
    QObject* obj, const QJSValue& pad, const QJSValue& settings, const char* function)
{
  const auto p = findPad(*this, obj, pad, function);
  const auto doc = ctx();
  if(!p || !doc)
    return false;
  auto res = p.pad();
  if(settings.isString())
  {
    res.name = settings.toString();
  }
  else
  {
    const bool adding = std::string_view{function} == "addPad";
    if(!(adding ? checkOptions(
                      settings, function,
                      {"name", "note", "upTo", "sends", "color", "volume", "pan", "muted", "solo",
                       "gate", "cuts", "cutsItself", "runsFreely", "process", "data"})
                : checkOptions(
                      settings, function,
                      {"name", "note", "upTo", "sends", "color", "volume", "pan", "muted", "solo",
                       "gate", "cuts", "cutsItself", "runsFreely"})))
      return false;
    SettingsReader r{*this, settings, function};
    // What it shows is given back: it still has none of its own
    QString name = p.rack->padName(res);
    r.read("name", name);
    if(name != p.rack->padName(res))
      res.name = std::move(name);
    r.read("note", res.note);
    if(r.has("upTo") && r.at("upTo").isNull())
    {
      res.notesAbove = 0;
    }
    else if(r.has("upTo"))
    {
      uint8_t last = res.note;
      r.read("upTo", last);
      if(last < res.note)
        r.wrong(QStringLiteral("\"upTo\" is below the note"));
      else
        res.notesAbove = last - res.note;
    }
    if(r.has("sends") && r.at("sends").isNull())
    {
      res.sends.reset();
    }
    else if(r.has("sends"))
    {
      uint8_t note{};
      r.read("sends", note);
      res.sends = note;
    }
    r.readVolume(res.volume);
    r.read("pan", res.pan, -1., 1.);
    r.read("muted", res.mute);
    r.read("solo", res.solo);
    r.read("cutsItself", res.cutsItself);
    r.read("runsFreely", res.runsFreely);
    if(r.has("gate"))
    {
      const auto gate = r.at("gate");
      if(gate.isNull())
        res.gate.reset();
      else if(const auto own = gateFromText(gate.toString()))
        res.gate = own;
      else
        r.wrong(QStringLiteral("the gate must be \"hold\", \"toggle\" or null"));
    }
    if(r.has("cuts"))
    {
      // What pads() gives is a list, not an array
      const auto list = r.at("cuts");
      if(!list.isObject() || !list.hasProperty("length"))
        r.wrong(QStringLiteral("the cuts are a list of pads"));
      res.cuts.clear();
      const auto n = list.property("length").toUInt();
      for(quint32 i = 0; r.ok && i < n; i++)
      {
        const auto v = list.property(i);
        const int other = padIndex(*p.rack, v);
        if(other < 0)
          r.wrong(QStringLiteral("no pad \"%1\"").arg(v.toString()));
        else if(const auto id = p.rack->pads()[other].id;
                id != res.id && !ossia::contains(res.cuts, id))
          res.cuts.push_back(id);
      }
    }
    if(r.has("color"))
    {
      // "" is what a pad without a color has
      if(const auto name = r.at("color").toString(); name.isEmpty())
        res.color = {};
      else if(const auto color = colorArgument(name, function))
        res.color = *color;
      else
        r.ok = false;
    }
    if(!r.ok)
      return false;
  }
  if(res == p.pad())
    return true;
  auto pads = p.rack->pads();
  pads[p.index] = std::move(res);
  auto [m, _] = macro(*doc);
  submit(*m, new NoteRack::EditPads{*p.rack, std::move(pads)});
  return true;
}

void EditJsContext::setPad(QObject* rack, QJSValue pad, QJSValue settings)
{
  if(!readArguments("setPad", {&rack}, {&pad}, {&settings}))
    return;
  editPad(rack, pad, settings, "setPad");
}

void EditJsContext::removePad(QObject* obj, QJSValue pad)
{
  if(!readArguments("removePad", {&obj}, {&pad}))
    return;
  const auto p = findPad(*this, obj, pad, "removePad");
  const auto doc = ctx();
  if(!p || !doc)
    return;
  auto [m, _] = macro(*doc);
  NoteRack::removePad(*m, *p.rack, p.pad().id);
}

void EditJsContext::movePad(QObject* obj, QJSValue pad, QJSValue index)
{
  if(!readArguments("movePad", {&obj}, {&pad, &index}))
    return;
  const auto p = findPad(*this, obj, pad, "movePad");
  const auto doc = ctx();
  if(!p || !doc)
    return;
  auto pads = p.rack->pads();
  const int at = placeIn(index, pads);
  if(at < 0)
    return raise(QStringLiteral("Editor.movePad: no pad has the index %1")
                     .arg(index.toString()));
  if(at == p.index)
    return;
  const auto from = pads.begin() + p.index, to = pads.begin() + at;
  if(from < to)
    std::rotate(from, from + 1, to + 1);
  else
    std::rotate(to, from, from + 1);
  auto [m, _] = macro(*doc);
  submit(*m, new NoteRack::EditPads{*p.rack, std::move(pads)});
}

QObject* EditJsContext::padContent(QObject* obj, QJSValue pad)
{
  if(!readArguments("padContent", {&obj}, {&pad}))
    return ret(nullptr);
  const auto p = findPad(*this, obj, pad, "padContent");
  return ret(p ? p.rack->graph(p.pad()) : nullptr);
}
}
#else
namespace JS
{
bool EditJsContext::readRackSettings(QObject*, QVariantMap&)
{
  return false;
}
bool EditJsContext::changeRackSettings(QObject*, const QJSValue&)
{
  return false;
}
bool holdsLanesOrPads(const QObject*)
{
  return false;
}
Process::ProcessModel* createInLaneOrPad(
    Scenario::Command::Macro&, const QObject&, const Process::ProcessModelFactory&,
    const QString&, const score::DocumentContext&)
{
  return nullptr;
}
QVariantList EditJsContext::sequencerLanes(QObject*)
{
  unavailable("lanes", "effect sequencers");
  return {};
}
int EditJsContext::addSequencerLane(QObject*, const QJSValue&, double)
{
  unavailable("addLane", "effect sequencers");
  return -1;
}
bool EditJsContext::setSequencerLane(
    QObject*, const QJSValue&, const QJSValue&, const char* function)
{
  unavailable(function, "effect sequencers");
  return false;
}
void EditJsContext::removeSequencerLane(QObject*, const QJSValue&)
{
  unavailable("removeLane", "effect sequencers");
}
void EditJsContext::moveSequencerLane(
    QObject*, const QJSValue&, const QJSValue&)
{
  unavailable("moveLane", "effect sequencers");
}
QObject* EditJsContext::laneContent(QObject*, QJSValue)
{
  unavailable("laneContent", "effect sequencers");
  return nullptr;
}
QVariantList EditJsContext::pads(QObject*)
{
  unavailable("pads", "note racks");
  return {};
}
int EditJsContext::addPad(QObject*, QJSValue, double)
{
  unavailable("addPad", "note racks");
  return -1;
}
void EditJsContext::setPad(QObject*, QJSValue, QJSValue)
{
  unavailable("setPad", "note racks");
}
void EditJsContext::removePad(QObject*, QJSValue)
{
  unavailable("removePad", "note racks");
}
void EditJsContext::movePad(QObject*, QJSValue, QJSValue)
{
  unavailable("movePad", "note racks");
}
QObject* EditJsContext::padContent(QObject*, QJSValue)
{
  unavailable("padContent", "note racks");
  return nullptr;
}
QVariantList EditJsContext::laneSteps(QObject*, QJSValue, int)
{
  unavailable("laneSteps", "effect sequencers");
  return {};
}
void EditJsContext::setLaneSteps(QObject*, QJSValue, QVariantList, int)
{
  unavailable("setLaneSteps", "effect sequencers");
}
}
#endif
