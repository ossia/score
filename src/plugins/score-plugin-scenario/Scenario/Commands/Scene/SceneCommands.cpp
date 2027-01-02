#include "SceneCommands.hpp"

#include <Process/Scene/SceneHolder.hpp>
#include <Process/Scene/ScenePatterns.hpp>

#include <Scenario/Commands/Scene/SceneProcessCommands.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Scenario/PasteAnchors.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>
#include <Scenario/Document/State/ItemModel/MessageItemModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>

#include <LocalTree/ScriptableReference.hpp>

#include <score/application/ApplicationContext.hpp>
#include <score/command/CommandData.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <score/model/tree/TreeNodeSerialization.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>

#include <ossia/detail/algorithms.hpp>

#include <algorithm>

namespace Scenario::Command
{
static void setSentValues(
    const Path<Process::ProcessModel>& path,
    const LocalTree::AddressHolder::PlacedValues& values,
    const score::DocumentContext& ctx)
{
  if(auto* holder = dynamic_cast<LocalTree::AddressHolder*>(&path.find(ctx)))
    holder->setValues(values);
}

SceneCommand::SceneCommand(const IntervalModel& interval)
{
  auto& edit = m_intervals.emplace_back();
  edit.path = interval;
  if(auto s = interval.sceneSettings())
    edit.before = *s;
  edit.after = edit.before.value_or(Process::SceneSettings{});
  edit.ownBefore = interval.endsSceneSearch();
  edit.ownAfter = edit.ownBefore;
}

Process::SceneSettings& SceneCommand::ownSettings() noexcept
{
  m_intervals.front().ownAfter = true;
  return settings();
}

void SceneCommand::editPatterns(
    const IntervalModel& interval,
    ossia::flat_map<Id<Process::Scene>, Id<Process::Scene>> copies)
{
  const auto& edit = m_intervals.front();
  if(!edit.ownBefore)
    if(const auto from = closestParentWithScenes(interval))
      return changeLevel(interval, from);
  const Process::SceneChange change{
      score::IDocument::unsafe_path(interval),
      edit.ownBefore ? edit.before.value_or(Process::SceneSettings{})
                     : Process::SceneSettings{},
      *edit.after, std::move(copies)};
  for(const auto process : interval.findChildren<Process::ProcessModel*>())
    if(const auto holder = dynamic_cast<const Process::PatternHolder*>(process);
       holder && isInScenesOf(*process, interval))
      if(const auto patterns = Process::editPatterns(
             holder->patternInlet(), holder->currentPattern(), change))
        m_contents.emplace_back(holder->makeEdit(*patterns));
}

void SceneCommand::changeLevel(const IntervalModel& interval, const SceneSource& from)
{
  const auto& edit = m_intervals.front();
  SceneSource to;
  if(edit.ownAfter)
    to = {&interval, &*edit.after};
  else if(const auto parent = interval.parent())
    to = closestParentWithScenes(*parent);

  const auto settings = [](const SceneSource& s) {
    return s ? *s.settings : Process::SceneSettings{};
  };
  const Process::SceneLevelChange change{
      score::IDocument::unsafe_path(from ? *from.interval : interval), settings(from),
      score::IDocument::unsafe_path(to ? *to.interval : interval), settings(to)};
  for(const auto process : interval.findChildren<Process::ProcessModel*>())
  {
    if(!isInScenesOf(*process, interval))
      continue;
    if(const auto holder = dynamic_cast<const Process::PatternHolder*>(process))
      if(const auto patterns = Process::changeLevel(
             holder->patternInlet(), holder->currentPattern(), change))
        m_contents.emplace_back(holder->makeEdit(*patterns));
    if(const auto content = dynamic_cast<const Process::SceneContent*>(process))
      if(const auto cmd = content->changeLevel(change))
        m_contents.emplace_back(cmd);
  }
}

void SceneCommand::undo(const score::DocumentContext& ctx) const
{
  const auto undoContents = [&] {
    for(auto it = m_contents.rbegin(); it != m_contents.rend(); ++it)
      (*it)->undo(ctx);
  };
  // What refers to the scenes of another level is set once that level is there
  const bool level = ossia::any_of(
      m_intervals, [](const auto& i) { return i.ownBefore != i.ownAfter; });
  if(!level)
    undoContents();
  for(const auto& s : m_states)
    s.path.find(ctx).messages() = s.before;
  for(const auto& s : m_sent)
    setSentValues(s.path, s.before, ctx);
  for(const auto& i : m_intervals)
  {
    auto& interval = i.path.find(ctx);
    interval.setScenes(i.before, i.ownBefore);
    for(const auto& [scene, processes] : i.removed)
      LoadSceneProcesses{*interval.sceneModel(scene), processes}.redo(ctx);
  }
  if(level)
    undoContents();
  for(const auto& s : m_inlets)
    s.path.find(ctx).setSceneFollow(s.before);
}

void SceneCommand::redo(const score::DocumentContext& ctx) const
{
  for(const auto& i : m_intervals)
  {
    auto& interval = i.path.find(ctx);
    i.removed.clear();
    for(const auto& scene : interval.sceneModels())
      if(!scene->processes.empty() && !(i.after && i.after->find(scene->scene())))
      {
        JSONReader r;
        saveSceneProcesses(r, *scene);
        i.removed.emplace_back(scene->scene(), r.toByteArray());
      }
    interval.setScenes(i.after, i.ownAfter);
  }
  for(const auto& s : m_inlets)
    s.path.find(ctx).setSceneFollow(s.after);
  for(const auto& s : m_states)
    s.path.find(ctx).messages() = s.after;
  for(const auto& s : m_sent)
    setSentValues(s.path, s.after, ctx);
  for(const auto& p : m_contents)
    p->redo(ctx);
}

void SceneCommand::serializeImpl(DataStreamInput& s) const
{
  s << qint32(m_intervals.size());
  for(const auto& i : m_intervals)
  {
    s << i.path << i.before << i.after << i.ownBefore << i.ownAfter
      << qint32(i.removed.size());
    for(const auto& [scene, processes] : i.removed)
      s << scene << processes;
  }
  s << qint32(m_states.size());
  for(const auto& i : m_states)
    s << i.path << i.before << i.after;
  s << qint32(m_inlets.size());
  for(const auto& i : m_inlets)
    s << i.path << i.before << i.after;
  s << qint32(m_sent.size());
  for(const auto& i : m_sent)
    s << i.path << i.before << i.after;
  s << qint32(m_contents.size());
  for(const auto& p : m_contents)
    DataStreamReader{s.stream.device()}.readFrom(score::CommandData{*p});
}

void SceneCommand::deserializeImpl(DataStreamOutput& s)
{
  qint32 n{};
  s >> n;
  m_intervals.resize(n);
  for(auto& i : m_intervals)
  {
    qint32 removed{};
    s >> i.path >> i.before >> i.after >> i.ownBefore >> i.ownAfter >> removed;
    i.removed.resize(removed);
    for(auto& [scene, processes] : i.removed)
      s >> scene >> processes;
  }
  s >> n;
  m_states.resize(n);
  for(auto& i : m_states)
    s >> i.path >> i.before >> i.after;
  s >> n;
  m_inlets.resize(n);
  for(auto& i : m_inlets)
    s >> i.path >> i.before >> i.after;
  s >> n;
  m_sent.resize(n);
  for(auto& i : m_sent)
    s >> i.path >> i.before >> i.after;
  s >> n;
  for(; n > 0; n--)
  {
    score::CommandData data;
    DataStreamWriter{s.stream.device()}.writeTo(data);
    if(const auto cmd = score::AppContext().instantiateUndoCommand(data))
      m_contents.emplace_back(cmd);
  }
}

//! What chooses the pattern of a sequencer: SceneCommand::editPatterns sees to it.
static bool isInHolder(const Process::Inlet& inlet) noexcept
{
  const auto holder = dynamic_cast<const Process::PatternHolder*>(inlet.parent());
  return holder && &holder->patternInlet() == &inlet;
}

//! A date or a message would happen twice
static Process::SceneSettings copyOfScenes(const SceneSource& from)
{
  Process::SceneSettings res;
  res.quantization = from.settings->quantization;
  res.lateTolerance = from.settings->lateTolerance;
  res.lastId = from.settings->lastId;
  res.scenes.reserve(from.settings->scenes.size());
  for(const auto& s : from.settings->scenes)
  {
    auto& copy = res.scenes.emplace_back();
    copy.id = s.id;
    copy.name = s.name;
    copy.color = s.color;
    copy.quantization = s.quantization;
    copy.lateTolerance = s.lateTolerance;
  }
  // Without it nothing would play
  res.setMarker(TimeVal::zero(), res.scenes.front().id);
  return res;
}

SetSceneLevel::SetSceneLevel(const IntervalModel& interval, SceneLevel level)
    : SceneCommand{interval}
{
  auto& edit = m_intervals.front();
  const auto played = closestParentWithScenes(interval);
  edit.ownAfter = level != SceneLevel::Parent;
  switch(level)
  {
    case SceneLevel::Parent:
      break;
    case SceneLevel::None:
      settings().scenes.clear();
      settings().markers.clear();
      break;
    case SceneLevel::Own: {
      if(!settings().scenes.empty())
        break;
      const auto parent = interval.parent();
      const auto from = played    ? played
                        : parent ? closestParentWithScenes(*parent)
                                 : SceneSource{};
      if(from)
        settings() = copyOfScenes(from);
      else
        settings().setMarker(TimeVal::zero(), settings().add({}).id);
      break;
    }
  }
  if(edit.after == edit.before && edit.ownAfter == edit.ownBefore)
    return;
  changeLevel(interval, played);
}

AddScene::AddScene(const IntervalModel& interval, QString name, int index)
    : SceneCommand{interval}
{
  auto& s = ownSettings();
  m_scene = s.add(name).id;
  if(index >= 0 && index < std::ssize(s.scenes) - 1)
    std::rotate(s.scenes.begin() + index, s.scenes.end() - 1, s.scenes.end());
  editPatterns(interval);
}

std::unique_ptr<AddScene> AddScene::inTime(const IntervalModel& interval, QString name)
{
  auto cmd = std::make_unique<AddScene>(interval, std::move(name));
  if(auto& s = cmd->settings(); s.scenes.size() == 1)
    s.setMarker(TimeVal::zero(), cmd->m_scene);
  return cmd;
}

bool addFirstScene(
    const IntervalModel& interval, const std::function<void(score::Command*)>& submit)
{
  if(closestParentWithScenes(interval))
    return false;
  submit(AddScene::inTime(sceneLevel(interval), {}).release());
  return true;
}

void beginPatterns(
    const Process::ProcessModel& sequencer,
    const std::function<void(score::Command*)>& submit)
{
  const auto holder = dynamic_cast<const Process::PatternHolder*>(&sequencer);
  const auto itv = closestParentInterval(&sequencer);
  if(!holder || !itv || addFirstScene(*itv, submit))
    return;
  const auto src = closestParentWithScenes(*itv);
  submit(holder->makeEdit(Process::followScenes(
      holder->patternInlet(), holder->currentPattern(),
      score::IDocument::unsafe_path(*src.interval), *src.settings)));
}

DuplicateScene::DuplicateScene(
    const IntervalModel& interval, const Id<Process::Scene>& scene)
    : SceneCommand{interval}
{
  auto& s = settings();
  const auto before = s;
  const int from = s.indexOf(scene);
  if(from < 0)
    return;
  const auto source = s.scenes[from];
  const auto id = s.addCopy(source).id;
  m_copy = id;
  std::rotate(s.scenes.begin() + from + 1, s.scenes.end() - 1, s.scenes.end());

  const auto path = score::IDocument::unsafe_path(interval);
  for(auto inlet : interval.findChildren<Process::Inlet*>())
  {
    const auto follow = inlet->savedSceneFollow();
    if(!follow || !follow->hasTable() || isInHolder(*inlet)
       || !isInScenesOf(*inlet, interval))
      continue;
    auto values = Process::matchFollow(*follow, path, before);
    if(auto it = values.values.find(scene); it != values.values.end())
      values.values.insert_or_assign(id, ossia::value{it->second});
    if(auto it = values.patterns.find(scene); it != values.patterns.end())
      values.patterns.insert_or_assign(id, Id<Process::StepPattern>{it->second});
    values.setScenes(path, s);
    m_inlets.push_back({*inlet, *follow, std::move(values)});
  }
  editPatterns(interval, {{id, scene}});
}

std::optional<Id<Process::Scene>> duplicateScene(
    Macro& macro, const IntervalModel& interval, const Id<Process::Scene>& scene)
{
  auto cmd = new DuplicateScene{interval, scene};
  const auto copy = cmd->copy();
  if(!copy)
  {
    delete cmd;
    return std::nullopt;
  }
  macro.submit(cmd);
  if(const auto from = interval.sceneModel(scene); from && !from->processes.empty())
  {
    JSONReader r;
    saveSceneProcesses(r, *from);
    macro.submit(new LoadSceneProcesses{*interval.sceneModel(*copy), r.toByteArray()});
  }
  for(auto process : interval.findChildren<Process::ProcessModel*>())
    if(auto content = dynamic_cast<const Process::SceneContent*>(process);
       content && isInScenesOf(*process, interval))
      if(auto c = content->copyScene(scene, *copy))
        macro.submit(c);
  return copy;
}

PasteScene::PasteScene(
    const IntervalModel& interval, const Process::Scene& scene, int index, bool keepId)
    : SceneCommand{interval}
{
  auto& s = ownSettings();
  const bool free = keepId && !s.find(scene.id);
  const auto last = s.lastId;
  auto& added = s.addCopy(scene);
  if(free)
  {
    added.id = scene.id;
    s.lastId = std::max(last, scene.id.val());
  }
  m_scene = added.id;
  if(index >= 0 && index < std::ssize(s.scenes) - 1)
    std::rotate(s.scenes.begin() + index, s.scenes.end() - 1, s.scenes.end());
  editPatterns(interval);
}

//! In the order they were added
static std::vector<const Process::ProcessModel*>
withScenesOf(const IntervalModel& interval)
{
  std::vector<const Process::ProcessModel*> res;
  for(const auto process : interval.findChildren<Process::ProcessModel*>())
    if(dynamic_cast<const Process::SceneContent*>(process)
       && isInScenesOf(*process, interval))
      res.push_back(process);
  return res;
}

static std::string kindOf(const Process::ProcessModel& process)
{
  return score::uuids::toByteArray(process.concreteKey().impl()).data();
}

static const Process::SceneContent& sceneContentOf(const Process::ProcessModel& process)
{
  return dynamic_cast<const Process::SceneContent&>(process);
}

void copyScene(
    JSONReader& r, const IntervalModel& interval, const Id<Process::Scene>& id)
{
  const auto settings = interval.sceneSettings();
  const auto scene = settings ? settings->find(id) : nullptr;
  if(!scene)
    return;
  JSONReader saved;
  saved.read(*scene);
  const auto json = readJson(saved.toByteArray());
  r.stream.StartObject();
  for(const auto& member : json.GetObject())
  {
    r.stream.Key(member.name.GetString(), member.name.GetStringLength());
    member.value.Accept(r.stream);
  }
  r.obj["OriginDocument"] = score::IDocument::copyOrigin(
      score::IDocument::documentContext(interval).document);
  if(const auto model = interval.sceneModel(id); model && !model->processes.empty())
  {
    r.stream.Key("Processes");
    saveSceneProcesses(r, *model);
  }
  r.stream.Key("Contents");
  r.stream.StartArray();
  for(const auto process : withScenesOf(interval))
  {
    r.stream.StartObject();
    r.obj["Path"] = score::IDocument::unsafe_path(*process);
    r.obj["Process"] = kindOf(*process);
    r.stream.Key("Content");
    sceneContentOf(*process).saveScene(r, id);
    r.stream.EndObject();
  }
  r.stream.EndArray();
  r.stream.EndObject();
}

void cutScene(Macro& macro, const IntervalModel& interval, const Id<Process::Scene>& scene)
{
  for(const auto process : withScenesOf(interval))
    if(auto c = sceneContentOf(*process).clearScene(scene))
      macro.submit(c);
  macro.submit(new RemoveScene{interval, scene});
}

std::optional<Id<Process::Scene>> pasteScene(
    Macro& macro, const IntervalModel& interval, const rapidjson::Value& copy, int index)
{
  if(!copy.IsObject() || !copy.HasMember("id") || !copy.HasMember("Name")
     || !copy["Name"].IsString())
    return std::nullopt;
  Process::Scene scene;
  JSONWriter{copy}.write(scene);
  const bool here
      = copiedFromHere(copy, score::IDocument::documentContext(interval));
  const auto cmd = new PasteScene{interval, scene, index, here};
  const auto id = cmd->scene();
  macro.submit(cmd);
  if(const auto processes = copy.FindMember("Processes");
     processes != copy.MemberEnd() && processes->value.IsArray())
    macro.submit(
        new LoadSceneProcesses{*interval.sceneModel(id), jsonToByteArray(processes->value)});

  const auto contents = copy.FindMember("Contents");
  if(contents == copy.MemberEnd() || !contents->value.IsArray())
    return id;
  const auto processes = withScenesOf(interval);
  std::vector<std::string> before;
  for(const auto& saved : contents->value.GetArray())
  {
    if(!saved.IsObject() || !saved.HasMember("Path") || !saved.HasMember("Content")
       || !saved.HasMember("Process") || !saved["Process"].IsString())
      continue;
    const std::string kind = saved["Process"].GetString();
    auto rank = std::ranges::count(before, kind);
    before.push_back(kind);
    ObjectPath path;
    path <<= JsonValue{saved["Path"]};
    const Process::ProcessModel* to{};
    for(const auto process : processes)
    {
      if(kindOf(*process) != kind)
        continue;
      if(here && score::IDocument::unsafe_path(*process) == path)
      {
        to = process;
        break;
      }
      if(rank-- == 0)
        to = process;
    }
    if(to)
      if(auto c = sceneContentOf(*to).loadScene(saved["Content"], id))
        macro.submit(c);
  }
  return id;
}

RemoveScene::RemoveScene(const IntervalModel& interval, const Id<Process::Scene>& scene)
    : SceneCommand{interval}
{
  settings().remove(scene);
  editPatterns(interval);
}

AddSceneMarker::AddSceneMarker(
    const IntervalModel& interval, const TimeVal& date, const Id<Process::Scene>& scene)
    : SceneCommand{interval}
{
  if(settings().find(scene))
    settings().setMarker(date, scene);
}

AddSceneAndMarker::AddSceneAndMarker(
    const IntervalModel& interval, const TimeVal& date, const QString& name)
    : SceneCommand{interval}
{
  auto& s = ownSettings();
  m_scene = s.add(name).id;
  s.setMarker(date, m_scene);
  editPatterns(interval);
}

PasteSceneMarker::PasteSceneMarker(
    const IntervalModel& interval, const TimeVal& date, const Process::Scene& scene)
    : SceneCommand{interval}
{
  auto& s = ownSettings();
  const auto same = std::as_const(s).find(scene.name);
  const auto id = same ? same->id : s.addCopy(scene).id;
  s.setMarker(date, id);
  editPatterns(interval);
}

RemoveSceneMarker::RemoveSceneMarker(const IntervalModel& interval, const TimeVal& date)
    : SceneCommand{interval}
{
  settings().removeMarker(date);
}

MoveSceneMarker::MoveSceneMarker(
    const IntervalModel& interval, const TimeVal& from, const TimeVal& to)
    : SceneCommand{interval}
{
  place(from, to);
}

void MoveSceneMarker::update(
    const IntervalModel&, const TimeVal& from, const TimeVal& to)
{
  if(auto& before = m_intervals.front().before)
    settings() = *before;
  place(from, to);
}

void MoveSceneMarker::place(const TimeVal& from, const TimeVal& to)
{
  auto& s = settings();
  const auto marker = s.markerAt(from);
  if(!marker || s.markerAt(std::max(to, TimeVal::zero())))
    return;
  const auto scene = marker->scene;
  s.removeMarker(from);
  s.setMarker(to, scene);
}

RenameScene::RenameScene(
    const IntervalModel& interval, const Id<Process::Scene>& scene, QString name)
    : SceneCommand{interval}
{
  auto& after = settings();
  const auto before = after;
  after.rename(scene, name);
  const auto old = before.find(scene);
  const auto renamed = after.find(scene);
  if(!old || old->name == renamed->name)
    return;
  const auto from = old->name.toStdString();
  const auto to = renamed->name.toStdString();

  const auto& ctx = interval.context();
  const auto update = [&](const State::AddressAccessor& a, State::Value& v) {
    if(launchedInterval(a.address, ctx) != &interval)
      return false;
    const auto str = v.target<std::string>();
    if(!str || *str != from)
      return false;
    v = to;
    return true;
  };

  const auto update_messages = [&](Process::SceneSettings& s) {
    bool changed = false;
    for(auto& sc : s.scenes)
      for(auto& m : sc.messages)
        changed |= update(m.address, m.value);
    return changed;
  };
  update_messages(after);

  auto& root = ctx.document.model();
  for(auto itv : root.findChildren<IntervalModel*>())
  {
    if(itv == &interval || !itv->sceneSettings())
      continue;
    auto copy = *itv->sceneSettings();
    if(update_messages(copy))
      m_intervals.push_back(
          {*itv, *itv->sceneSettings(), std::move(copy), itv->endsSceneSearch(),
           itv->endsSceneSearch()});
  }

  const auto path = score::IDocument::unsafe_path(interval);
  for(auto inlet : interval.findChildren<Process::Inlet*>())
  {
    const auto follow = inlet->savedSceneFollow();
    if(!follow || !follow->hasTable() || isInHolder(*inlet)
       || !isInScenesOf(*inlet, interval))
      continue;
    auto copy = Process::matchFollow(*follow, path, before);
    copy.setScenes(path, settings());
    m_inlets.push_back({*inlet, *follow, std::move(copy)});
  }
  editPatterns(interval);

  for(auto state : root.findChildren<StateModel*>())
  {
    const auto& tree = state->messages().rootNode();
    auto copy = tree;
    bool changed = false;
    auto visit = [&](auto& self, Process::MessageNode& n) -> void {
      if(n.values.userValue)
        changed |= update(Process::address(n), *n.values.userValue);
      for(auto& child : n)
        self(self, child);
    };
    visit(visit, copy);
    if(changed)
      m_states.push_back({*state, tree, std::move(copy)});
  }

  const auto is_renamed = [&](const ossia::value& v) {
    const auto str = v.target<std::string>();
    return str && *str == from;
  };
  for(auto process : root.findChildren<Process::ProcessModel*>())
  {
    const auto holder = dynamic_cast<const LocalTree::AddressHolder*>(process);
    if(!holder)
      continue;
    SentEdit edit{*process, {}, {}};
    holder->forEachValue(
        [&](int64_t i, const State::AddressAccessor& a, const ossia::value& v) {
      if(!is_renamed(v))
        return;
      if(auto next = v; update(a, next))
      {
        edit.before.emplace_back(i, v);
        edit.after.emplace_back(i, std::move(next));
      }
    });
    if(!edit.after.empty())
      m_sent.push_back(std::move(edit));
  }
}

SetSceneColor::SetSceneColor(
    const IntervalModel& interval, const Id<Process::Scene>& scene, score::ColorRef color)
    : SceneCommand{interval}
{
  if(auto s = settings().find(scene))
    s->color = color;
}

MoveScene::MoveScene(
    const IntervalModel& interval, const Id<Process::Scene>& scene, int index)
    : SceneCommand{interval}
{
  auto& s = settings().scenes;
  const int from = settings().indexOf(scene);
  if(from < 0)
    return;
  const int to = std::clamp(index, 0, int(s.size()) - 1);
  if(from < to)
    std::rotate(s.begin() + from, s.begin() + from + 1, s.begin() + to + 1);
  else
    std::rotate(s.begin() + to, s.begin() + from, s.begin() + from + 1);
  editPatterns(interval);
}

SetSceneMessages::SetSceneMessages(
    const IntervalModel& interval, const Id<Process::Scene>& scene,
    State::MessageList messages)
    : SceneCommand{interval}
{
  for(auto& m : messages)
    LocalTree::settle(m.address, interval.context());
  if(auto s = settings().find(scene))
    s->messages = std::move(messages);
}

SetSceneTrigger::SetSceneTrigger(
    const IntervalModel& interval, const Id<Process::Scene>& scene,
    State::Expression trigger)
    : SceneCommand{interval}
{
  LocalTree::settle(trigger, interval.context());
  if(auto s = settings().find(scene))
  {
    s->trigger = std::move(trigger);
    s->triggerActive = true;
  }
}

SetSceneTriggerActive::SetSceneTriggerActive(
    const IntervalModel& interval, const Id<Process::Scene>& scene, bool active)
    : SceneCommand{interval}
{
  if(auto s = settings().find(scene))
    s->triggerActive = active;
}

SetSceneComment::SetSceneComment(
    const IntervalModel& interval, const Id<Process::Scene>& scene, QString comment)
    : SceneCommand{interval}
{
  if(auto s = settings().find(scene))
    s->comment = std::move(comment);
}

ChangeSceneAddresses::ChangeSceneAddresses(
    const IntervalModel& interval, Process::SceneSettings scenes)
    : SceneCommand{interval}
{
  settings() = std::move(scenes);
}

SetSceneSettings::SetSceneSettings(
    const IntervalModel& interval, std::optional<double> quantization,
    std::chrono::milliseconds lateTolerance)
    : SceneCommand{interval}
{
  settings().quantization = quantization;
  settings().lateTolerance = std::max(lateTolerance, std::chrono::milliseconds{0});
}

SetSceneLaunch::SetSceneLaunch(
    const IntervalModel& interval, const Id<Process::Scene>& scene,
    std::optional<double> quantization,
    std::optional<std::chrono::milliseconds> lateTolerance)
    : SceneCommand{interval}
{
  auto s = settings().find(scene);
  if(!s)
    return;
  s->quantization = quantization;
  s->lateTolerance = lateTolerance;
  if(s->lateTolerance)
    s->lateTolerance = std::max(*s->lateTolerance, std::chrono::milliseconds{0});
}

MergeScenes::MergeScenes(
    const IntervalModel& interval, const Process::SceneSettings& scenes)
    : SceneCommand{interval}
{
  m_mapping = Process::mergeScenes(scenes, ownSettings());
  editPatterns(interval);
}
}
