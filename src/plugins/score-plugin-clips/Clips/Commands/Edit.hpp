#pragma once
#include <Process/Dataflow/CableData.hpp>
#include <Process/Dataflow/PortType.hpp>
#include <Process/Scene/SceneFollow.hpp>

#include <Clips/Launcher/LauncherClip.hpp>
#include <Clips/Track/TrackClip.hpp>

#include <score/model/Identifier.hpp>
#include <score/model/path/Path.hpp>

#include <ossia/detail/hash_map.hpp>

#include <QByteArray>

#include <score_plugin_clips_export.h>

#include <functional>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

namespace Process
{
class Cable;
class Outlet;
class Port;
class ProcessModel;
}
namespace score
{
struct DocumentContext;
}
class DataStreamInput;
class DataStreamOutput;

namespace Clips
{
namespace Track
{
class Model;
}
namespace Launcher
{
class Model;
}

//! What the processes which have clips have, and where.
template <typename Owner>
struct ClipsOf;
template <>
struct ClipsOf<Track::Model>
{
  using Clip = TrackClip;
  using Place = Placement;
};
template <>
struct ClipsOf<Launcher::Model>
{
  using Clip = LauncherClip;
  using Place = CellPlacement;
};
template <typename Owner>
using ClipOf = typename ClipsOf<Owner>::Clip;
template <typename Owner>
using PlaceOf = typename ClipsOf<Owner>::Place;

//! What an edit does to the clips of one process.
template <typename Owner>
struct ClipsEdit
{
  struct Change
  {
    Id<ClipOf<Owner>> id;
    PlaceOf<Owner> before;
    PlaceOf<Owner> after;
  };
  using Saved = std::pair<Id<ClipOf<Owner>>, QByteArray>;

  Path<Owner> owner;
  std::vector<Change> changed;
  std::vector<Saved> removed;
  std::vector<Saved> added;
};

struct TrackEdit : ClipsEdit<Track::Model>
{
  //! For what the added clips forward, when the track had none of the type
  std::vector<std::pair<Id<Process::Port>, Process::PortType>> outlets;

  //! For what the added clips heard, and the values they gave, where they were
  struct Port
  {
    Id<Process::Port> id;
    QByteArray saved;
    bool input{};
  };
  std::vector<Port> ports;
};
struct LauncherEdit : ClipsEdit<Launcher::Model>
{
  struct Lanes
  {
    std::vector<Lane> before;
    std::vector<Lane> after;
  };
  std::optional<Lanes> lanes;

  //! The scenes the clips are for, when they all come from somewhere else
  struct SceneNames
  {
    Process::SceneFollow before;
    Process::SceneFollow after;
  };
  std::optional<SceneNames> scenes;

  struct FirstNote
  {
    int32_t before;
    int32_t after;
  };
  std::optional<FirstNote> firstNote;

  struct Port
  {
    Id<Process::Port> id;
    Id<Lane> lane;
    QByteArray saved;
    bool input{};
  };
  std::vector<Port> removedPorts;
  std::vector<Port> addedPorts;

  //! Those which are called like their lane
  struct PortName
  {
    Id<Process::Port> id;
    QString before;
    QString after;
  };
  std::vector<PortName> portNames;

  //! It loads a preset: see Launcher::Model::Recall
  bool recalls{};
};

/**
 * @brief The difference between two states of some tracks and launchers.
 *
 * All the commands on clips are one of these: whatever they do, going back
 * restores what was there.
 */
struct SCORE_PLUGIN_CLIPS_EXPORT Edit
{
  using Cables = std::vector<std::pair<Id<Process::Cable>, Process::CableData>>;

  std::vector<TrackEdit> tracks;
  std::vector<LauncherEdit> launchers;
  Cables removedCables;
  Cables addedCables;

  [[nodiscard]] bool empty() const noexcept;
  //! Everything it touches is after as it was before.
  [[nodiscard]] bool changesNothing() const noexcept;
  void redo(const score::DocumentContext& ctx) const;
  void undo(const score::DocumentContext& ctx) const;

  //! They are left to the command this is a part of.
  void forgetCables() noexcept
  {
    removedCables.clear();
    addedCables.clear();
  }

  void write(DataStreamInput& s) const;
  void read(DataStreamOutput& s);
};

//! Which cables a copied clip gets.
enum class CopiedCables
{
  Inside, //!< those between the clips copied together
  All     //!< those too to what is outside of them
};

/**
 * @brief Prepares an edit, without changing the document.
 *
 * Operations add up: they see the clips as the previous ones leave them.
 */
class SCORE_PLUGIN_CLIPS_EXPORT EditBuilder
{
public:
  explicit EditBuilder(const score::DocumentContext& ctx);
  ~EditBuilder();
  EditBuilder(const EditBuilder&) = delete;
  EditBuilder& operator=(const EditBuilder&) = delete;

  //! A clip as the edit leaves it. `source` is the document's, null for one
  //! the edit adds.
  template <typename Owner>
  struct PlacedClip
  {
    Id<ClipOf<Owner>> id;
    const ClipOf<Owner>* source{};
    PlaceOf<Owner> placement;
  };
  template <typename Owner>
  [[nodiscard]] std::vector<PlacedClip<Owner>> clips(const Owner& owner) const;
  template <typename T>
  [[nodiscard]] auto placement(const T& clip) const
  {
    return placementOf(owner(clip), clip.id());
  }
  template <typename Owner>
  [[nodiscard]] PlaceOf<Owner>
  placementOf(const Owner& owner, const Id<ClipOf<Owner>>& id) const;

  template <typename T>
  void place(const T& clip, const std::type_identity_t<decltype(clip.placement())>& p)
  {
    place(owner(clip), clip.id(), p);
  }
  template <typename Owner>
  void place(const Owner& owner, const Id<ClipOf<Owner>>& id, const PlaceOf<Owner>& p);
  template <typename T>
  void remove(const T& clip)
  {
    remove(owner(clip), clip.id());
  }
  template <typename Owner>
  void remove(const Owner& owner, const Id<ClipOf<Owner>>& id);

  template <typename Owner>
  using Fill = std::function<void(ClipOf<Owner>&)>;

  //! A clip with an empty content, which `fill` completes.
  Id<TrackClip> create(
      const Track::Model& track, TimeVal start, TimeVal contentDuration,
      const Fill<Track::Model>& fill = {});
  Id<LauncherClip> create(
      const Launcher::Model& launcher, const Id<Lane>& lane,
      const Id<Process::Scene>& scene, TimeVal contentDuration,
      const Fill<Launcher::Model>& fill = {});
  //! A clip from its JSON. `from` is the path it had. It gets a new identifier,
  //! unless `keepId` and nothing in the owner has the one it had.
  template <typename Owner>
  Id<ClipOf<Owner>> load(
      const Owner& owner, const rapidjson::Value& clip, const ObjectPath& from,
      const Fill<Owner>& fill = {}, bool keepId = false);
  //! The same content again, elsewhere: from and to tracks and launchers.
  template <typename T, typename Owner>
  Id<ClipOf<Owner>> copy(
      const T& source, const Owner& to, const PlaceOf<Owner>& p,
      CopiedCables cables = CopiedCables::Inside, const Fill<Owner>& fill = {});
  //! A clip does not move into what it holds.
  [[nodiscard]] static bool
  canMove(const TrackClip& clip, const Track::Model& to) noexcept;
  //! To another owner, with its cables.
  template <typename T, typename Owner>
  Id<ClipOf<Owner>> move(const T& source, const Owner& to, const PlaceOf<Owner>& p);
  //! The content of the clip is changed by `fill`.
  template <typename T>
  void modify(const T& source, const std::type_identity_t<std::function<void(T&)>>& fill);
  //! The cables between what was loaded from this copy, and whether what it
  //! refers to is in this document.
  void addCopied(const rapidjson::Value& copy);

  [[nodiscard]] const std::vector<Lane>& lanes(const Launcher::Model& launcher) const;
  void setLanes(const Launcher::Model& launcher, std::vector<Lane> lanes);
  //! When all the clips are loaded: their scenes are matched by name.
  void setSceneNames(const Launcher::Model& launcher, Process::SceneFollow names);
  void setFirstNote(const Launcher::Model& launcher, int note);

  //! The outlets that clips need are made when they come in a lane, and leave
  //! with the lane. This is for the others.
  //! @{
  //! For what was put in a clip which is there already
  void forward(const LauncherClip& clip);
  //! Without a name, it is called like the lane.
  void addOutlet(
      const Launcher::Model& launcher, const Id<Lane>& lane, Process::PortType type,
      QString name = {});
  void addInlet(
      const Launcher::Model& launcher, const Id<Lane>& lane, Process::PortType type,
      QString name = {});
  //! Lane \p to gets the same ports as \p from, which are cabled to the same
  //! places.
  void copyPorts(
      const Launcher::Model& launcher, const Id<Lane>& from, const Id<Lane>& to);
  //! Those of the copy of a lane called `name`. In the same launcher, with the cables
  //! they had to what is still there. What has none left plays as in a new lane.
  void addPorts(
      const Launcher::Model& launcher, const Id<Lane>& lane,
      const rapidjson::Value& copy, const QString& name);
  //! @}

  //! Nothing more can be done with the builder.
  [[nodiscard]] Edit finish();

private:
  template <typename Owner>
  struct Planned;
  template <typename Owner>
  struct PlannedOwner;
  template <typename Owner>
  using Plans = std::vector<std::unique_ptr<PlannedOwner<Owner>>>;

  //! What the content of a clip comes from
  struct Origin
  {
    //! In the document, null for one that was loaded
    const QObject* clip{};
    ObjectPath path;
  };
  template <typename T>
  [[nodiscard]] Origin originOf(const T& clip) const;
  static const Track::Model& owner(const TrackClip& clip);
  static const Launcher::Model& owner(const LauncherClip& clip);
  template <typename Owner>
  Plans<Owner>& plans() const;
  template <typename Owner>
  PlannedOwner<Owner>& plan(const Owner& owner) const;
  template <typename Owner>
  Id<ClipOf<Owner>> insert(
      const Owner& owner, std::unique_ptr<ClipOf<Owner>> clip, Origin origin,
      const Fill<Owner>& fill, bool keepId = false);
  template <typename Owner>
  void finish(const PlannedOwner<Owner>& plan, ClipsEdit<Owner>& edit);
  //! Whether something of this type leaves the clip by itself, or by a cable to its
  //! outputs that comes with it.
  template <typename Owner>
  [[nodiscard]] bool gives(const Planned<Owner>& clip, Process::PortType type) const;
  //! What a clip hears comes from the inlets of the same types where it is
  //! now, which gets those it lacks: they hear what the previous ones did. The
  //! same for the values which leave it, when not \p input.
  template <typename Owner, typename E>
  void matchPorts(
      const PlannedOwner<Owner>& plan, E& edit, Edit::Cables& cables,
      std::vector<Process::CableData>& created, bool input) const;
  //! The clips which change lanes are made again if one of these has ports that
  //! come in its clips.
  void changePortsWithLanes();
  //! Copies follow each other, and nothing follows what is removed.
  void linkFollowers();
  //! `cables` are those of the ports which are copies.
  void planPorts(
      const PlannedOwner<Launcher::Model>& plan, LauncherEdit& edit,
      std::vector<Process::CableData>& cables) const;

  const score::DocumentContext& m_ctx;
  mutable Plans<Track::Model> m_tracks;
  mutable Plans<Launcher::Model> m_launchers;
  //! Where what was copied was, and where the copy is
  struct Copied
  {
    ObjectPath from, to;
    //! Its cables come with addCopied(), not from the document.
    bool loaded{};
  };
  std::vector<Copied> m_copies;
  //! Of m_copies, those which take the cables they had
  std::vector<std::pair<ObjectPath, ObjectPath>> m_moves;
  std::vector<std::pair<const QObject*, CopiedCables>> m_copied;
  std::vector<Process::CableData> m_loadedCables;
  bool m_loadedFromHere{};
};
}
