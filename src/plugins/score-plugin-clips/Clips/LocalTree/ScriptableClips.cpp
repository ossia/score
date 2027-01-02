#include "ScriptableClips.hpp"

#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <LocalTree/ScriptableScenarioComponent.hpp>

#include <Clips/Launcher/LauncherCopy.hpp>
#include <Clips/Launcher/Operations.hpp>

#include <score/tools/Bind.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <ossia-qt/invoke.hpp>

#include <QApplication>
#include <QPointer>

#include <type_traits>

namespace Clips
{
template <typename Clip>
ScriptableContents<Clip>::ScriptableContents(
    const ScriptableRoots& roots, score::EntityMap<Clip>& clips,
    const score::DocumentContext& ctx, QObject* parent)
    : m_roots{roots}
    , m_context{ctx}
    , m_parent{parent}
{
  m_contents.reserve(clips.size());
  for(auto& clip : clips)
    add(clip);
  clips.mutable_added.template connect<&ScriptableContents::add>(this);
  clips.removing.template connect<&ScriptableContents::remove>(this);
}

template <typename Clip>
ScriptableContents<Clip>::~ScriptableContents()
{
  for(const auto& c : m_contents)
    forget(c);
}

template <typename Clip>
void ScriptableContents<Clip>::forget(const Content& c)
{
  auto& clip = c.clip->clip();
  clip.content().components().remove(c.interval);
  clip.startEvent().components().remove(c.start);
  clip.endEvent().components().remove(c.end);
  clip.startTimeSync().components().remove(c.startSync);
  clip.endTimeSync().components().remove(c.endSync);
  clip.startState().components().remove(c.startState);
  clip.endState().components().remove(c.endState);
}

template <typename Clip>
void ScriptableContents<Clip>::add(Clip& clip)
{
  const auto make = [&]<typename T>(std::type_identity<T>, auto& element) {
    auto comp = new T{m_roots, element, m_context, m_parent};
    element.components().add(comp);
    return comp;
  };
  constexpr std::type_identity<LocalTree::ScriptableEvent> event;
  constexpr std::type_identity<LocalTree::ScriptableTimeSync> sync;
  constexpr std::type_identity<LocalTree::ScriptableState> state;
  auto& model = clip.clip();
  const Content content{
      &clip,
      make(std::type_identity<LocalTree::ScriptableInterval>{}, model.content()),
      make(event, model.startEvent()), make(event, model.endEvent()),
      make(sync, model.startTimeSync()), make(sync, model.endTimeSync()),
      make(state, model.startState()), make(state, model.endState())};
  if constexpr(std::is_base_of_v<LocalTree::AddressHolder, Clip>)
    LocalTree::announceReferrer(m_roots, clip);
  m_contents.push_back(content);
}

template <typename Clip>
void ScriptableContents<Clip>::remove(const Clip& clip)
{
  const auto it = ossia::find_if(m_contents, [&](auto& c) { return c.clip == &clip; });
  if(it == m_contents.end())
    return;
  forget(*it);
  m_contents.erase(it);
}

ScriptableTrack::ScriptableTrack(
    ScriptableRoots roots, Track::Model& track, const score::DocumentContext& ctx,
    QObject* parent)
    : ScriptableProcessBase{std::move(roots), track, ctx, parent}
    , m_contents{m_roots, track.clips, ctx, this}
{
}

ScriptableTrack::~ScriptableTrack() = default;

ScriptableLauncher::ScriptableLauncher(
    ScriptableRoots roots, Launcher::Model& launcher, const score::DocumentContext& ctx,
    QObject* parent)
    : ScriptableProcessBase{std::move(roots), launcher, ctx, parent}
    , m_launcher{launcher}
    , m_contents{m_roots, launcher.clips, ctx, this}
{
  con(launcher, &Launcher::Model::clipsChanged, this, [this] { update(); });
  con(launcher, &Launcher::Model::statusChanged, this, [this] { pushStatus(); });
  con(launcher, &Process::ProcessModel::scriptableChanged, this, [this] { follow(); });
  follow();
}

ScriptableLauncher::~ScriptableLauncher()
{
  if(node())
    unpublishing();
}

ossia::net::node_base&
ScriptableLauncher::child(ossia::net::node_base& parent, const std::string& name)
{
  if(m_roots.revive)
    if(auto n = m_roots.revive(parent, name))
      return *n;
  return *parent.create_child(name);
}

void ScriptableLauncher::request(
    Published& p, const char* name, ossia::val_type t, const Launcher::Request& r)
{
  auto& node = child(*p.node, name);
  p.children.push_back(&node);
  LocalTree::tagNode(m_roots, node, *p.object, p.member + QString::fromUtf8(name));
  auto param = node.create_parameter(t);
  param->set_access(ossia::access_mode::SET);
  auto b = std::make_unique<LocalTree::ParameterBinding>(*param);
  b->callback = param->add_callback(
      [l = QPointer{&m_launcher}, alive = b->alive, r,
       playing = std::make_shared<const std::function<bool()>>(m_roots.playing)](
          const ossia::value& v) {
    const bool executing = LocalTree::ScriptableTreeBase::onExecutionThread();
    auto asked = r;
    if(r.kind == Launcher::Request::Press && !v.target<ossia::impulse>()
       && !ossia::convert<bool>(v))
      asked.kind = Launcher::Request::Release;
    ossia::qt::run_async(qApp, [l, alive, asked, playing, executing] {
      // Asked by an execution that has ended since: it starts no other
      if(executing && !(*playing && (*playing)()))
        return;
      if(*alive && l)
        Launcher::launch(*l, asked);
    });
  });
  p.bindings.push_back(std::move(b));
}

void ScriptableLauncher::readOnly(Published& p, ossia::val_type t)
{
  auto& node = child(*p.node, "playing");
  p.children.push_back(&node);
  LocalTree::tagNode(
      m_roots, node, *p.object, p.member + QStringLiteral("playing"));
  p.playing = node.create_parameter(t);
  p.playing->set_access(ossia::access_mode::GET);
}

void ScriptableLauncher::retire(Published& p)
{
  p.bindings.clear();
  // A node comes back in the same run with its own children only.
  for(auto n : p.children)
    LocalTree::retireNode(m_roots, *n);
  p.children.clear();
  if(p.node && p.node != node())
    LocalTree::retireNode(m_roots, *p.node);
}

void ScriptableLauncher::published()
{
  follow();
}

void ScriptableLauncher::follow()
{
  const bool wanted = node() && m_launcher.scriptable();
  if(wanted == bool(m_clipsNode))
    return;
  if(!wanted)
    return unpublishing();
  m_clipsNode = &child(*node(), "clips");
  m_lanesNode = &child(*node(), "lanes");
  m_all.node = node();
  m_all.object = &m_launcher;
  request(m_all, "stop", ossia::val_type::IMPULSE, {.kind = Launcher::Request::StopAll});
  update();
}

void ScriptableLauncher::unpublishing()
{
  if(!m_clipsNode)
    return;
  retire(m_all);
  m_all = {};
  for(auto& [id, p] : m_clips)
    retire(p);
  m_clips.clear();
  for(auto& [id, p] : m_lanes)
    retire(p);
  m_lanes.clear();
  for(auto n : {m_clipsNode, m_lanesNode})
    if(n)
      LocalTree::retireNode(m_roots, *n);
  m_clipsNode = m_lanesNode = nullptr;
}

void ScriptableLauncher::update()
{
  if(!m_clipsNode)
    return;

  const auto sync = [this](auto& list, auto& parent, const auto& objects, auto&& name,
                           auto&& id, auto&& make) {
    ossia::remove_erase_if(list, [&](auto& e) {
      if(ossia::any_of(objects, [&](const auto& o) { return id(o) == e.first; }))
        return false;
      retire(e.second);
      return true;
    });
    for(const auto& o : objects)
    {
      const std::string wanted = name(o).toStdString();
      auto it = ossia::find_if(list, [&](const auto& e) { return e.first == id(o); });
      if(it != list.end())
      {
        if(std::exchange(it->second.wanted, wanted) != wanted)
          it->second.node->set_name(wanted);
        continue;
      }
      auto& p = list.emplace_back(id(o), Published{}).second;
      p.wanted = wanted;
      p.node = &child(parent, wanted);
      make(p, id(o));
    }
  };

  using Launcher::Request;
  sync(
      m_clips, *m_clipsNode, byId(m_launcher),
      [](const LauncherClip* c) { return c->metadata().getName(); },
      [](const LauncherClip* c) { return c->id(); },
      [&](Published& p, const Id<LauncherClip>& id) {
    p.object = &m_launcher.clips.at(id);
    request(p, "launch", ossia::val_type::BOOL, {.clip = id, .kind = Request::Press});
    request(p, "stop", ossia::val_type::IMPULSE, {.clip = id, .kind = Request::Stop});
    readOnly(p, ossia::val_type::BOOL);
  });
  sync(
      m_lanes, *m_lanesNode, m_launcher.lanes(),
      [&](const Lane& l) {
    return l.name.isEmpty()
               ? QStringLiteral("Lane %1").arg(&l - m_launcher.lanes().data() + 1)
               : l.name;
  },
      [](const Lane& l) { return l.id; }, [&](Published& p, const Id<Lane>& id) {
    p.object = &m_launcher;
    p.member = QStringLiteral("lane/%1/").arg(id.val());
    request(p, "stop", ossia::val_type::IMPULSE, {.lane = id, .kind = Request::StopLane});
    readOnly(p, ossia::val_type::STRING);
  });
  pushStatus();
}

void ScriptableLauncher::pushStatus()
{
  if(!m_clipsNode)
    return;
  const auto push = [](ossia::net::parameter_base* p, const ossia::value& v) {
    if(p && p->value() != v)
      p->push_value(v);
  };
  for(auto& [id, p] : m_lanes)
  {
    const auto playing = m_launcher.status(id).playing;
    const auto it = playing ? m_launcher.clips.find(*playing) : m_launcher.clips.end();
    push(
        p.playing, it != m_launcher.clips.end() ? it->metadata().getName().toStdString()
                                                : std::string{});
  }
  for(auto& [id, p] : m_clips)
    push(p.playing, ossia::any_of(m_launcher.lanes(), [&, id = id](const Lane& l) {
      return m_launcher.status(l.id).playing == id;
    }));
}

bool ScriptableClipsFactory::matches(const Process::ProcessModel& proc) const noexcept
{
  return qobject_cast<const Launcher::Model*>(&proc)
         || qobject_cast<const Track::Model*>(&proc);
}

ScriptableProcessBase* ScriptableClipsFactory::make(
    ScriptableRoots roots, Process::ProcessModel& proc, const score::DocumentContext& ctx,
    QObject* parent) const
{
  if(auto launcher = qobject_cast<Launcher::Model*>(&proc))
    return new ScriptableLauncher{std::move(roots), *launcher, ctx, parent};
  return new ScriptableTrack{
      std::move(roots), *safe_cast<Track::Model*>(&proc), ctx, parent};
}
}
