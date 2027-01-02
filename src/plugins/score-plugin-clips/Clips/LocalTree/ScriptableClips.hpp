#pragma once
#include <LocalTree/ScriptableProcessComponent.hpp>

#include <Clips/Launcher/LauncherModel.hpp>
#include <Clips/Track/TrackModel.hpp>

namespace LocalTree
{
class ScriptableEvent;
class ScriptableInterval;
class ScriptableState;
class ScriptableTimeSync;
}

namespace Clips
{
using LocalTree::ScriptableProcessBase;
using LocalTree::ScriptableRoots;

//! What is in the clips, and the conditions and triggers at their ends, are in
//! score:/ as those of any interval.
template <typename Clip>
class ScriptableContents final : public Nano::Observer
{
public:
  ScriptableContents(
      const ScriptableRoots& roots, score::EntityMap<Clip>& clips,
      const score::DocumentContext& ctx, QObject* parent);
  ~ScriptableContents();

private:
  void add(Clip& clip);
  void remove(const Clip& clip);

  const ScriptableRoots& m_roots;
  const score::DocumentContext& m_context;
  QObject* m_parent{};
  struct Content
  {
    Clip* clip{};
    LocalTree::ScriptableInterval* interval{};
    LocalTree::ScriptableEvent* start{};
    LocalTree::ScriptableEvent* end{};
    LocalTree::ScriptableTimeSync* startSync{};
    LocalTree::ScriptableTimeSync* endSync{};
    LocalTree::ScriptableState* startState{};
    LocalTree::ScriptableState* endState{};
  };
  static void forget(const Content& c);
  std::vector<Content> m_contents;
};

class ScriptableTrack final : public ScriptableProcessBase
{
  COMPONENT_METADATA("5c1c7e0f-2f0e-4f38-8f3b-62c2a6f0c8a1")
public:
  ScriptableTrack(
      ScriptableRoots roots, Track::Model& track, const score::DocumentContext& ctx,
      QObject* parent);
  ~ScriptableTrack();

private:
  ScriptableContents<TrackClip> m_contents;
};

//! Below score:/controls/<launcher>, once it can be scripted:
//!   clips/<name>/launch   true as pressing it, false as releasing it
//!   clips/<name>/stop     impulse
//!   clips/<name>/playing  read only
//!   lanes/<name>/stop     impulse
//!   lanes/<name>/playing  the name of a clip, read only
//!   stop                  impulse, all the lanes
class ScriptableLauncher final : public ScriptableProcessBase
{
  COMPONENT_METADATA("d2d2e4ce-04a4-4f07-8d9a-1b2f3f8e4d57")
public:
  ScriptableLauncher(
      ScriptableRoots roots, Launcher::Model& launcher,
      const score::DocumentContext& ctx, QObject* parent);
  ~ScriptableLauncher();

private:
  void published() override;
  void unpublishing() override;

  struct Published
  {
    ossia::net::node_base* node{};
    ossia::net::parameter_base* playing{};
    std::vector<std::unique_ptr<LocalTree::ParameterBinding>> bindings;
    std::vector<ossia::net::node_base*> children;
    //! What the addresses stand for, and the beginning of the names of its members
    const QObject* object{};
    QString member;
    //! The name it was given, before it was made different from the others
    std::string wanted;
  };
  using Requests = std::vector<Launcher::Request>;
  void follow();
  void update();
  void pushStatus();
  ossia::net::node_base& child(ossia::net::node_base& parent, const std::string& name);
  void request(
      Published& p, const char* name, ossia::val_type t, const Launcher::Request& r);
  void readOnly(Published& p, ossia::val_type t);
  void retire(Published& p);

  Launcher::Model& m_launcher;
  ossia::net::node_base* m_clipsNode{};
  ossia::net::node_base* m_lanesNode{};
  Published m_all;
  std::vector<std::pair<Id<LauncherClip>, Published>> m_clips;
  std::vector<std::pair<Id<Lane>, Published>> m_lanes;
  ScriptableContents<LauncherClip> m_contents;
};

class ScriptableClipsFactory final : public LocalTree::ScriptableProcessFactory
{
  SCORE_CONCRETE("fd1c5a52-9a3e-43a9-8b2f-1b5f3b0a7f0e")
public:
  bool matches(const Process::ProcessModel& proc) const noexcept override;
  ScriptableProcessBase* make(
      ScriptableRoots roots, Process::ProcessModel& proc,
      const score::DocumentContext& ctx, QObject* parent) const override;
};
}
