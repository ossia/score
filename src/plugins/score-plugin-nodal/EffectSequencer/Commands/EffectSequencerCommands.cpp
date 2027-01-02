#include "EffectSequencerCommands.hpp"

#include <Process/Dataflow/Port.hpp>

#include <Scenario/Document/Interval/Scenes.hpp>

#include <Process/Dataflow/Cable.hpp>
#include <Process/Dataflow/CableCopy.hpp>
#include <Process/ProcessHost.hpp>
#include <Process/ProcessList.hpp>
#include <Process/StepGrid/StepEdits.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/model/EntitySerialization.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>
#include <score/tools/ProjectFiles.hpp>

#include <ossia/detail/algorithms.hpp>

#include <Dataflow/Commands/EditConnection.hpp>
#include <EffectSequencer/LaneChain.hpp>
#include <EffectSequencer/LaneDrop.hpp>
#include <EffectSequencer/LaneSeam.hpp>

namespace EffectSequencer
{
const CommandGroupKey& CommandFactoryName()
{
  static const CommandGroupKey key{"EffectSequencer"};
  return key;
}

EditLanes::EditLanes(const Model& model, std::vector<Lane> lanes)
    : EditLanes{model, std::move(lanes), model.patterns()}
{
}

EditLanes::EditLanes(
    const Model& model, std::vector<Lane> lanes, std::vector<Pattern> patterns)
    : m_model{model}
    , m_oldLanes{model.lanes()}
    , m_newLanes{std::move(lanes)}
    , m_oldPatterns{model.patterns()}
    , m_newPatterns{std::move(patterns)}
    , m_oldGrown{model.grownPatterns()}
{
}

QString EditLanes::description() const
{
  const auto& a = m_oldLanes;
  const auto& b = m_newLanes;
  if(a.size() != b.size())
    return a.size() < b.size() ? QObject::tr("Add an effect lane")
                               : QObject::tr("Remove an effect lane");
  const auto differs = [&](auto... members) {
    for(std::size_t i = 0; i < a.size(); i++)
      if(((a[i].*members != b[i].*members) || ...))
        return true;
    return false;
  };
  if(differs(&Lane::id))
    return QObject::tr("Move an effect lane");
  if(differs(&Lane::name))
    return QObject::tr("Rename an effect lane");
  if(differs(&Lane::bypassed))
    return QObject::tr("Bypass an effect lane");
  if(differs(&Lane::solo))
    return QObject::tr("Solo an effect lane");
  if(differs(&Lane::cut))
    return QObject::tr("Change how an effect lane is cut");
  if(differs(&Lane::plays))
    return QObject::tr("Change when an effect lane plays");
  if(differs(&Lane::mix))
    return QObject::tr("Change the mix of an effect lane");
  if(differs(&Lane::pan))
    return QObject::tr("Change the pan of an effect lane");
  if(differs(&Lane::volume))
    return QObject::tr("Change the volume of an effect lane");
  return QObject::tr("Edit the lanes");
}

void EditLanes::undo(const score::DocumentContext& ctx) const
{
  auto& m = m_model.find(ctx);
  m.setPatterns(m_oldPatterns, m_oldGrown);
  m.setLanes(m_oldLanes);
}

void EditLanes::redo(const score::DocumentContext& ctx) const
{
  auto& m = m_model.find(ctx);
  m.setPatterns(m_newPatterns);
  m.setLanes(m_newLanes);
}

void EditLanes::serializeImpl(DataStreamInput& s) const
{
  s << m_model << m_oldLanes << m_newLanes << m_oldPatterns << m_newPatterns
    << m_oldGrown;
}

void EditLanes::deserializeImpl(DataStreamOutput& s)
{
  s >> m_model >> m_oldLanes >> m_newLanes >> m_oldPatterns >> m_newPatterns
      >> m_oldGrown;
}

EditPatterns::EditPatterns(const Model& model, std::vector<Pattern> patterns)
    : EditPatterns{model, std::move(patterns), model.currentPattern()}
{
}

EditPatterns::EditPatterns(
    const Model& model, std::vector<Pattern> patterns, int current)
    : m_model{model}
    , m_old{model.patterns()}
    , m_oldCurrent{model.currentPattern()}
    , m_newCurrent{current}
    , m_oldGrown{model.grownPatterns()}
{
  setNew(model, std::move(patterns));
  m_newFollow = Scenario::followEditedPatterns(
      *model.patternSelect, Process::patternRefs(m_new));
  if(m_newFollow)
    m_oldFollow = *model.patternSelect->savedSceneFollow();
}

EditPatterns::EditPatterns(const Model& model, const Process::PatternsEdit& edit)
    : m_model{model}
    , m_old{model.patterns()}
    , m_new{edit.apply(m_old)}
    , m_oldCurrent{model.currentPattern()}
    , m_newCurrent{edit.current}
    , m_oldGrown{model.grownPatterns()}
{
  if(edit.follow)
  {
    m_newFollow = edit.follow;
    if(const auto saved = model.patternSelect->savedSceneFollow())
      m_oldFollow = *saved;
  }
}

void EditPatterns::update(const Model& model, std::vector<Pattern> patterns)
{
  m_newCurrent = model.currentPattern();
  setNew(model, std::move(patterns));
}

void EditPatterns::setNew(const Model& model, std::vector<Pattern> patterns)
{
  m_new = std::move(patterns);
  Process::setPatternIds(
      m_new, Process::editedPatternIds(
                 Process::patternRefs(m_new), Process::patternRefs(m_old),
                 model.patternSelect->savedSceneFollow()));
}

QString EditPatterns::description() const
{
  return Process::stepEditsText(m_old, m_new, Process::StepsOf::Effects);
}

void EditPatterns::undo(const score::DocumentContext& ctx) const
{
  auto& m = m_model.find(ctx);
  m.setPatterns(m_old, m_oldGrown);
  m.setCurrentPattern(m_oldCurrent);
  if(m_newFollow)
    m.patternSelect->setSceneFollow(m_oldFollow);
}

void EditPatterns::redo(const score::DocumentContext& ctx) const
{
  auto& m = m_model.find(ctx);
  // First: while the patterns are the same, so is what the scenes play
  if(m_newFollow)
    m.patternSelect->setSceneFollow(m_newFollow);
  m.setPatterns(m_new);
  // What follows the patterns may have chosen another one
  if(m_newCurrent != m_oldCurrent)
    m.setCurrentPattern(m_newCurrent);
}

void EditPatterns::serializeImpl(DataStreamInput& s) const
{
  s << m_model << m_old << m_new << m_oldFollow << m_newFollow << m_oldCurrent
    << m_newCurrent << m_oldGrown;
}

void EditPatterns::deserializeImpl(DataStreamOutput& s)
{
  s >> m_model >> m_old >> m_new >> m_oldFollow >> m_newFollow >> m_oldCurrent
      >> m_newCurrent >> m_oldGrown;
}

SetCurrentPattern::SetCurrentPattern(const Model& model, int pattern)
    : m_model{model}
    , m_patterns{model.patterns()}
    , m_old{model.currentPattern()}
    , m_new{pattern}
    , m_grown{model.grownPatterns()}
{
}

void SetCurrentPattern::undo(const score::DocumentContext& ctx) const
{
  auto& m = m_model.find(ctx);
  m.setPatterns(m_patterns, m_grown);
  m.setCurrentPattern(m_old);
}

void SetCurrentPattern::redo(const score::DocumentContext& ctx) const
{
  m_model.find(ctx).setCurrentPattern(m_new);
}

void SetCurrentPattern::serializeImpl(DataStreamInput& s) const
{
  s << m_model << m_patterns << m_old << m_new << m_grown;
}

void SetCurrentPattern::deserializeImpl(DataStreamOutput& s)
{
  s >> m_model >> m_patterns >> m_old >> m_new >> m_grown;
}

static std::vector<Lane> withLane(const Model& model, int index, Lane l)
{
  auto lanes = model.lanes();
  if(index < 0 || index > std::ssize(lanes))
    index = int(lanes.size());
  lanes.insert(lanes.begin() + index, std::move(l));
  return lanes;
}

//! The process of a lane, that is or has this effect.
static Process::ProcessModel* makeLaneGraph(
    Scenario::Command::Macro& m, const Model& model, const NewEffect& made,
    const score::DocumentContext& ctx)
{
  const auto factory = ctx.app.interfaces<Process::ProcessFactoryList>().get(made.key);
  if(!factory)
    return nullptr;

  const bool host = factory->makesHosts();
  auto graph = createEffect(m, model, host ? made : NewEffect{laneGraphKey(), {}}, {});
  if(!graph)
    return nullptr;
  addStepPorts(m, *graph, ctx);
  if(!host && !chainEffect(m, *graph, made, ctx))
    return nullptr;
  return graph;
}

static int32_t addNewLane(
    Scenario::Command::Macro& m, const Model& model, int index, const NewEffect& made,
    const score::DocumentContext& ctx)
{
  if(std::ssize(model.lanes()) >= Model::maxLanes)
    return 0;
  const auto graph = makeLaneGraph(m, model, made, ctx);
  if(!graph)
    return 0;

  Lane l;
  const int32_t id = model.newLaneId();
  l.id = id;
  l.graph = graph->id();
  if(laneSignals(*graph).isPlayed())
    l.cut = CutMode::Input;
  m.submit(new EditLanes{model, withLane(model, index, std::move(l))});
  addUsedPorts(m, model);
  return id;
}

static bool replaceLane(
    Scenario::Command::Macro& m, const Model& model, Lane with)
{
  auto lanes = model.lanes();
  const auto it = ossia::find_if(lanes, [&](auto& l) { return l.id == with.id; });
  if(it == lanes.end())
    return false;
  const auto before = model.graph(*it);
  *it = std::move(with);
  m.submit(new EditLanes{model, std::move(lanes)});
  if(before)
    m.submit(new Scenario::Command::RemoveChildProcess{model, *before});
  addUsedPorts(m, model);
  return true;
}

int32_t dropEffect(
    Scenario::Command::Macro& m, const Model& model, LanePlace at, const NewEffect& made,
    const score::DocumentContext& ctx)
{
  if(!at.replace || !ossia::valid_index(at.index, model.lanes()))
    return addNewLane(m, model, at.index, made, ctx);
  const auto graph = makeLaneGraph(m, model, made, ctx);
  if(!graph)
    return 0;
  auto l = model.lanes()[at.index];
  l.graph = graph->id();
  l.name.clear();
  return replaceLane(m, model, l) ? l.id : 0;
}

bool addToLane(
    Scenario::Command::Macro& m, const Model& model, int32_t id, const NewEffect& made,
    const score::DocumentContext& ctx)
{
  const auto lane = model.lane(id);
  const auto graph = lane ? model.graph(*lane) : nullptr;
  if(!graph || !chainEffect(m, *graph, made, ctx))
    return false;
  addUsedPorts(m, model);
  return true;
}

static int32_t addNewLane(
    const Model& model, int index, const NewEffect& made,
    const score::DocumentContext& ctx)
{
  Scenario::Command::Macro m{new AddLaneMacro, ctx};
  const int32_t id = addNewLane(m, model, index, made, ctx);
  if(id != 0)
    m.commit();
  return id;
}

int32_t addLane(
    const Model& model, int index, const UuidKey<Process::ProcessModel>& key,
    const QString& data, const score::DocumentContext& ctx)
{
  return addNewLane(model, index, {key, data}, ctx);
}

int32_t addLane(
    const Model& model, int index, const Process::Preset& preset,
    const score::DocumentContext& ctx)
{
  return addNewLane(model, index, fromPreset(preset), ctx);
}

int32_t addLane(
    const Model& model, int index, const Library::PickedProcess& picked,
    const score::DocumentContext& ctx)
{
  return addNewLane(model, index, fromPicker(picked), ctx);
}

int32_t addLane(
    Scenario::Command::Macro& m, const Model& model, int index,
    const UuidKey<Process::ProcessModel>& key, const QString& data,
    const score::DocumentContext& ctx)
{
  return addNewLane(m, model, index, {key, data}, ctx);
}

void removeLane(const Model& model, int32_t id, const score::DocumentContext& ctx)
{
  if(!model.lane(id))
    return;
  Scenario::Command::Macro m{new RemoveLaneMacro, ctx};
  removeLane(m, model, id);
  m.commit();
}

static EditLanes* withoutLane(const Model& model, int32_t id)
{
  auto lanes = model.lanes();
  ossia::remove_erase_if(lanes, [&](auto& l) { return l.id == id; });
  auto patterns = model.patterns();
  for(auto& p : patterns)
    ossia::remove_erase_if(p.lanes, [&](auto& l) { return l.lane == id; });
  return new EditLanes{model, std::move(lanes), std::move(patterns)};
}

score::Command* Model::forgetChild(const Process::ProcessModel& child) const
{
  const auto it
      = ossia::find_if(m_lanes, [&](const Lane& l) { return graph(l) == &child; });
  return it != m_lanes.end() ? withoutLane(*this, it->id) : nullptr;
}

void removeLane(Scenario::Command::Macro& m, const Model& model, int32_t id)
{
  auto lane = model.lane(id);
  if(!lane)
    return;
  const auto graph = model.graph(*lane);

  m.submit(withoutLane(model, id));
  if(graph)
    m.submit(new Scenario::Command::RemoveChildProcess{model, *graph});
}

std::vector<Lane> movedLane(const Model& model, int32_t id, int index)
{
  auto lanes = model.lanes();
  auto it = ossia::find_if(lanes, [&](auto& l) { return l.id == id; });
  if(it == lanes.end())
    return lanes;
  auto l = *it;
  lanes.erase(it);
  index = std::clamp(index, 0, int(lanes.size()));
  lanes.insert(lanes.begin() + index, std::move(l));
  return lanes;
}

void moveLane(
    const Model& model, int32_t id, int index, const score::DocumentContext& ctx)
{
  auto lanes = movedLane(model, id, index);
  if(lanes != model.lanes())
    CommandDispatcher<>{ctx.commandStack}.submit(new EditLanes{model, std::move(lanes)});
}

void addLanePorts(
    const Model& model, Process::PortType type, const score::DocumentContext& ctx)
{
  Scenario::Command::Macro m{new AddLanePortsMacro, ctx};
  bool any = false;
  while(auto cmd = nextLanePort(model, type))
  {
    m.submit(cmd);
    any = true;
  }
  if(any)
    m.commit();
}

void cableToLane(
    const Process::ProcessModel& graph, const Process::Port& port,
    std::span<Process::Cable* const> moved, const score::DocumentContext& ctx)
{
  const auto host = graph.asHost();
  if(!host)
    return;
  const auto type = port.type();
  const bool input = bool(qobject_cast<const Process::Inlet*>(&port));

  Scenario::Command::Macro m{new AddLanePortsMacro, ctx};
  bool any = false;
  while(auto cmd = host->makeChainPort(type))
  {
    m.submit(cmd);
    any = true;
  }
  if(const auto end = host->chainEnd(type, input))
  {
    if(!moved.empty())
    {
      any |= Dataflow::moveCableEndpoints(m, ctx, moved, *end);
    }
    else if(const auto [source, sink] = Dataflow::getPortsForConnection(port, *end);
            source && sink)
    {
      m.createCable(
          ctx.model<Scenario::ScenarioDocumentModel>(), *source, *sink,
          Process::CableType::ImmediateGlutton);
      if(auto cmd = host->chainStarted())
        m.submit(cmd);
      any = true;
    }
  }
  if(any)
    m.commit();
}

Process::Preset
saveLane(const Model& model, int32_t id, const score::DocumentContext& ctx)
{
  Process::Preset p;
  const auto lane = model.lane(id);
  const Process::ProcessModel* graph = lane ? model.graph(*lane) : nullptr;
  if(!graph)
    return p;

  p.name = model.laneName(*lane);
  p.key = {model.concreteKey(), {}};

  JSONReader r;
  r.stream.StartObject();
  r.obj["Lanes"] = std::vector<Lane>{*lane};
  r.stream.Key("Nodes");
  r.stream.StartArray();
  r.readFrom(*graph);
  r.stream.EndArray();
  // From the sequencer, as for all of it.
  r.obj["Cables"] = Process::cablesToCopy(
      std::vector<const Process::ProcessModel*>{graph},
      std::vector<Path<Process::ProcessModel>>{model}, ctx);
  r.stream.EndObject();
  p.data = r.toByteArray();
  return p;
}

bool isLanePreset(const Process::Preset& preset)
{
  const auto doc = readJson(preset.data);
  return doc.IsObject() && doc.HasMember("Lanes") && !doc.HasMember("Patterns");
}

//! In each pattern, the steps of the only lane of the saved one.
static void
loadSteps(Scenario::Command::Macro& m, const Model& model, int32_t lane, std::vector<Pattern> saved)
{
  auto patterns = model.patterns();
  for(std::size_t i = 0; i < std::min(patterns.size(), saved.size()); i++)
    if(!saved[i].lanes.empty())
    {
      auto& steps = saved[i].lanes.front();
      steps.lane = lane;
      patterns[i].lane(lane) = std::move(steps);
    }
  if(patterns != model.patterns())
    m.submit(new EditPatterns{model, std::move(patterns)});
}

static std::vector<Pattern> stepsOf(const Model& model, int32_t id)
{
  auto patterns = model.patterns();
  for(auto& p : patterns)
    ossia::remove_erase_if(p.lanes, [&](const auto& l) { return l.lane != id; });
  return patterns;
}

QByteArray saveLaneSteps(const Model& model, int32_t id)
{
  JSONReader r;
  r.stream.StartObject();
  r.obj["Patterns"] = stepsOf(model, id);
  r.stream.EndObject();
  return r.toByteArray();
}

int32_t loadLane(
    const Model& model, int index, const Process::Preset& preset,
    const score::DocumentContext& ctx, const QByteArray& steps)
{
  Scenario::Command::Macro m{new LoadLaneMacro, ctx};
  const auto id = dropLane(m, model, {index}, preset);
  if(id == 0)
    return 0;
  if(const auto doc = readJson(steps); doc.IsObject())
  {
    const JSONWriter w{doc};
    std::vector<Pattern> saved;
    if(const auto v = w.obj.tryGet("Patterns"); v && v->obj.IsArray())
      saved <<= *v;
    loadSteps(m, model, id, std::move(saved));
  }
  m.commit();
  return id;
}

int32_t duplicateLane(const Model& model, int32_t id, const score::DocumentContext& ctx)
{
  const auto lane = ossia::find_if(model.lanes(), [&](auto& l) { return l.id == id; });
  if(lane == model.lanes().end())
    return 0;
  const int below = int(lane - model.lanes().begin()) + 1;
  Scenario::Command::Macro m{new DuplicateLaneMacro, ctx};
  const auto copy = dropLane(m, model, {below}, saveLane(model, id, ctx));
  if(copy == 0)
    return 0;
  loadSteps(m, model, copy, stepsOf(model, id));
  m.commit();
  return copy;
}

std::unique_ptr<Scenario::Command::PasteChildProcesses> pasteGraph(
    const Process::ProcessModel& model, const rapidjson::Value& preset,
    const Id<Process::ProcessModel>& graph)
{
  const auto nodes = preset.FindMember("Nodes");
  if(nodes == preset.MemberEnd() || !nodes->value.IsArray())
    return {};

  JSONReader content;
  content.stream.StartObject();
  content.stream.Key("Processes");
  content.stream.StartArray();
  for(const auto& node : nodes->value.GetArray())
    if(node.IsObject() && node.HasMember("id") && node["id"].IsInt()
       && node["id"].GetInt() == graph.val())
      node.Accept(content.stream);
  content.stream.EndArray();
  if(const auto c = preset.FindMember("Cables"); c != preset.MemberEnd())
  {
    Dataflow::SerializedCables cables;
    cables <<= JsonValue{c->value};
    for(auto& [id, cable] : cables)
      for(auto* path : {&cable.source.unsafePath(), &cable.sink.unsafePath()})
        if(!path->vec().empty())
          path->vec().erase(path->vec().begin());
    content.obj["Cables"] = cables;
  }
  content.stream.EndObject();

  auto copy = readJson(content.toByteArray());
  if(copy["Processes"].Empty())
    return {};
  auto paste = std::make_unique<Scenario::Command::PasteChildProcesses>(
      copy, model, QPointF{});
  if(paste->processIds().size() != 1)
    return {};
  return paste;
}

int32_t dropLane(
    Scenario::Command::Macro& m, const Model& model, LanePlace at,
    const Process::Preset& preset)
{
  const bool replace = at.replace && ossia::valid_index(at.index, model.lanes());
  if(preset.key.key != model.concreteKey()
     || (!replace && std::ssize(model.lanes()) >= Model::maxLanes))
    return 0;
  auto entered = preset;
  entered.enterProject(
      score::pathRoots(score::IDocument::documentContext(model)));
  auto doc = readJson(entered.data);
  if(!doc.IsObject())
    return 0;
  const JSONWriter w{doc};
  const auto saved = w.obj.tryGet("Lanes");
  if(!saved || !saved->obj.IsArray())
    return 0;
  std::vector<Lane> lanes;
  lanes <<= *saved;
  if(lanes.empty())
    return 0;
  auto l = std::move(lanes.front());

  auto paste = pasteGraph(model, doc, l.graph);
  if(!paste)
    return 0;
  l.id = replace ? model.lanes()[at.index].id : model.newLaneId();
  l.graph = paste->processIds().front();
  const int32_t id = l.id;
  m.submit(paste.release());
  if(replace)
    replaceLane(m, model, std::move(l));
  else
    m.submit(new EditLanes{model, withLane(model, at.index, std::move(l))});
  addUsedPorts(m, model);
  return id;
}
}
