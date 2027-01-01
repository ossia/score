#include "ClipCommands.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/UserPorts.hpp>
#include <Process/TimeValueSerialization.hpp>

#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>

#include <score/document/DocumentInterface.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <score/serialization/DataStreamVisitor.hpp>

#include <ossia/detail/algorithms.hpp>

#include <Clips/ClipPorts.hpp>

namespace Clips::Command
{
ClipsCommand::ClipsCommand() = default;
ClipsCommand::~ClipsCommand() = default;

ClipsCommand::ClipsCommand(Edit edit)
    : m_edit{std::move(edit)}
{
}

static void leaveClips(const score::AggregateCommand& all, const score::DocumentContext& ctx)
{
  for(const auto cmd : all.commands())
    if(const auto clips = dynamic_cast<const ClipsCommand*>(cmd))
      for(const auto& l : clips->edit().launchers)
        if(const auto launcher = l.owner.try_find(ctx))
        {
          for(const auto& [id, saved] : l.added)
            if(const auto it = launcher->clips.find(id); it != launcher->clips.end())
              launcher->leaving(*it);
          if(l.removed.empty())
            continue;
          for(const auto& c : l.changed)
            if(c.before.lane != c.after.lane || c.before.scene != c.after.scene)
              if(const auto it = launcher->clips.find(c.id); it != launcher->clips.end())
                launcher->returning(*it);
        }
}

namespace
{
struct LaunchersReplay
{
  LaunchersReplay(const score::AggregateCommand& all, const score::DocumentContext& ctx)
      : all{all}
      , ctx{ctx}
  {
    tell(true);
  }
  ~LaunchersReplay() { tell(false); }
  LaunchersReplay(const LaunchersReplay&) = delete;
  LaunchersReplay& operator=(const LaunchersReplay&) = delete;

  void tell(bool b) const
  {
    for(const auto cmd : all.commands())
      if(const auto clips = dynamic_cast<const ClipsCommand*>(cmd))
        for(const auto& l : clips->edit().launchers)
          if(const auto launcher = l.owner.try_find(ctx))
            launcher->replaying(b);
  }

  const score::AggregateCommand& all;
  const score::DocumentContext& ctx;
};
}

void EditLauncher::undo(const score::DocumentContext& ctx) const
{
  const LaunchersReplay replay{*this, ctx};
  leaveClips(*this, ctx);
  AggregateCommand::undo(ctx);
}

void EditLauncher::redo(const score::DocumentContext& ctx) const
{
  const LaunchersReplay replay{*this, ctx};
  AggregateCommand::redo(ctx);
}

void DropInLauncher::undo(const score::DocumentContext& ctx) const
{
  const LaunchersReplay replay{*this, ctx};
  leaveClips(*this, ctx);
  AggregateCommand::undo(ctx);
}

void DropInLauncher::redo(const score::DocumentContext& ctx) const
{
  const LaunchersReplay replay{*this, ctx};
  AggregateCommand::redo(ctx);
}

void ClipsCommand::undo(const score::DocumentContext& ctx) const
{
  m_edit.undo(ctx);
}

void ClipsCommand::redo(const score::DocumentContext& ctx) const
{
  m_edit.redo(ctx);
}

template <typename E>
static void updateEdits(std::vector<E>& edits, const std::vector<E>& next)
{
  for(const auto& t : next)
  {
    SCORE_ASSERT(t.added.empty() && t.removed.empty());
    auto it = ossia::find_if(edits, [&](const E& e) { return e.owner == t.owner; });
    if(it == edits.end())
    {
      edits.push_back(t);
      continue;
    }
    for(const auto& c : t.changed)
    {
      auto same = ossia::find_if(it->changed, [&](const auto& o) { return o.id == c.id; });
      if(same != it->changed.end())
        same->after = c.after;
      else
        it->changed.push_back(c);
    }
    if constexpr(requires { t.lanes; })
    {
      if(t.lanes && it->lanes)
        it->lanes->after = t.lanes->after;
      else if(t.lanes)
        it->lanes = t.lanes;

      for(const auto& o : t.addedPorts)
        it->addedPorts.push_back(o);
      for(const auto& n : t.portNames)
      {
        auto same
            = ossia::find_if(it->portNames, [&](const auto& o) { return o.id == n.id; });
        if(same != it->portNames.end())
          same->after = n.after;
        else
          it->portNames.push_back(n);
      }
    }
  }
}

void ClipsCommand::update(const Edit& next)
{
  updateEdits(m_edit.tracks, next.tracks);
  updateEdits(m_edit.launchers, next.launchers);
}

template <typename E>
static bool sameTargets(const std::vector<E>& edits, const std::vector<E>& next)
{
  return edits.size() == next.size() && ossia::all_of(edits, [&](const E& e) {
    const auto it = ossia::find_if(next, [&](const E& n) { return n.owner == e.owner; });
    if(it == next.end() || it->changed.size() != e.changed.size())
      return false;
    if constexpr(requires { e.lanes; })
    {
      if(e.lanes.has_value() != it->lanes.has_value())
        return false;
      for(const auto* l : {&e, &*it})
        if(!l->addedPorts.empty() || !l->portNames.empty())
          return false;
    }
    return ossia::all_of(e.changed, [&](const auto& c) {
      return ossia::any_of(it->changed, [&](const auto& n) { return n.id == c.id; });
    });
  });
}

bool ClipsCommand::changesTheSameAs(const Edit& next) const noexcept
{
  return sameTargets(m_edit.tracks, next.tracks)
         && sameTargets(m_edit.launchers, next.launchers);
}

void ClipsCommand::serializeImpl(DataStreamInput& s) const
{
  m_edit.write(s);
}

void ClipsCommand::deserializeImpl(DataStreamOutput& s)
{
  m_edit.read(s);
}

AddFadePort::AddFadePort(const ClipModel& clip)
    : m_clip{clip}
{
}

void AddFadePort::undo(const score::DocumentContext& ctx) const
{
  const auto& clip = m_clip.find(ctx);
  if(const auto port = fadePort(clip))
    portsOf(clip, true, ctx).remove(*port);
}

void AddFadePort::redo(const score::DocumentContext& ctx) const
{
  const auto& clip = m_clip.find(ctx);
  auto block = portsOf(clip, true, ctx);
  QObject parent;
  const auto port = Process::makePort(
      true, Process::PortType::Message, QStringLiteral("Fade"), fadePortId, &parent);
  if(!port || fadePort(clip))
    return;
  port->setDescription(QObject::tr("The level of the fades of the clip, from 0 to 1."));
  block.insert(*port, port->name(), -1, clip.contentDuration());
}

void AddFadePort::serializeImpl(DataStreamInput& s) const
{
  s << m_clip;
}

void AddFadePort::deserializeImpl(DataStreamOutput& s)
{
  s >> m_clip;
}

RemoveFadePort::RemoveFadePort(const ClipModel& clip, const Process::Outlet& port)
    : m_clip{clip}
{
  const auto& ctx = score::IDocument::documentContext(clip);
  m_port = portsOf(clip, true, ctx).save(port);
  m_cables = Dataflow::saveCables({const_cast<Process::Outlet*>(&port)}, ctx);
}

void RemoveFadePort::undo(const score::DocumentContext& ctx) const
{
  portsOf(m_clip.find(ctx), true, ctx).load(m_port);
  (void)Dataflow::restoreCables(m_cables, ctx);
}

void RemoveFadePort::redo(const score::DocumentContext& ctx) const
{
  Dataflow::removeCables(m_cables, ctx);
  const auto& clip = m_clip.find(ctx);
  if(const auto port = fadePort(clip))
    portsOf(clip, true, ctx).remove(*port);
}

void RemoveFadePort::serializeImpl(DataStreamInput& s) const
{
  s << m_clip << m_port << m_cables;
}

void RemoveFadePort::deserializeImpl(DataStreamOutput& s)
{
  s >> m_clip >> m_port >> m_cables;
}

ChangeScenes::ChangeScenes(
    const Launcher::Model& launcher, Launcher::Model::Placement after)
    : m_launcher{launcher}
    , m_before{launcher.placement()}
    , m_after{std::move(after)}
{
}

void ChangeScenes::undo(const score::DocumentContext& ctx) const
{
  m_launcher.find(ctx).setPlacement(m_before);
}

void ChangeScenes::redo(const score::DocumentContext& ctx) const
{
  m_launcher.find(ctx).setPlacement(m_after);
}

static void save(DataStreamInput& s, const Launcher::Model::Placement& p)
{
  s << p.names << int32_t(p.kept.size()) << int32_t(p.clips.size()) << p.matched;
  for(const auto& [id, kept] : p.kept)
    s << id << kept;
  for(const auto& [id, scene] : p.clips)
    s << id << scene;
}

static void load(DataStreamOutput& s, Launcher::Model::Placement& p)
{
  int32_t lanes{}, clips{};
  s >> p.names >> lanes >> clips >> p.matched;
  p.kept.resize(lanes);
  p.clips.resize(clips);
  for(auto& [id, kept] : p.kept)
    s >> id >> kept;
  for(auto& [id, scene] : p.clips)
    s >> id >> scene;
}

void ChangeScenes::serializeImpl(DataStreamInput& s) const
{
  s << m_launcher;
  save(s, m_before);
  save(s, m_after);
}

void ChangeScenes::deserializeImpl(DataStreamOutput& s)
{
  s >> m_launcher;
  load(s, m_before);
  load(s, m_after);
}

ResizeClipContent::ResizeClipContent(
    const ClipModel& clip, TimeVal duration, double height, ExpandMode mode, LockMode lock)
    : m_cmd{clip, clip.endEvent().id(), duration, height, mode, lock}
{
}

void ResizeClipContent::undo(const score::DocumentContext& ctx) const
{
  m_cmd.undo(ctx);
}

void ResizeClipContent::redo(const score::DocumentContext& ctx) const
{
  m_cmd.redo(ctx);
}

void ResizeClipContent::update(
    const ClipModel& clip, TimeVal duration, double height, ExpandMode mode,
    LockMode lock)
{
  m_cmd.update(clip, clip.endEvent().id(), duration, height, mode, lock);
}

void ResizeClipContent::serializeImpl(DataStreamInput& s) const
{
  s << m_cmd.serialize();
}

void ResizeClipContent::deserializeImpl(DataStreamOutput& s)
{
  QByteArray data;
  s >> data;
  m_cmd.deserialize(data);
}
}
