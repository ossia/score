#pragma once
#include <Process/Dataflow/PictureStack.hpp>
#include <Process/Process.hpp>
#include <Process/TimeValue.hpp>

#include <Dataflow/UserPorts.hpp>

#include <Scenario/Document/CommentBlock/CommentBlockModel.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Instantiations.hpp>
#include <Scenario/Process/ScenarioInterface.hpp>
#include <Scenario/Process/ScenarioProcessMetadata.hpp>

#include <score/model/EntityMap.hpp>
#include <score/model/IdentifiedObjectMap.hpp>
#include <score/model/Identifier.hpp>
#include <score/selection/Selection.hpp>
#include <score/serialization/VisitorCommon.hpp>
#include <score/serialization/VisitorInterface.hpp>
#include <score/tools/std/Optional.hpp>

#include <QList>
#include <QObject>
#include <QVector>

#include <verdigris>
namespace Scenario
{
struct TimenodeGraph;

/**
 * @brief The core hierarchical and temporal process of score
 */
class SCORE_PLUGIN_SCENARIO_EXPORT ProcessModel final
    : public Process::ProcessModel
    , public ScenarioInterface
    , public Process::PictureStack
{
  W_OBJECT(ProcessModel)

  SCORE_SERIALIZE_FRIENDS
  PROCESS_METADATA_IMPL(Scenario::ProcessModel)
  friend class ScenarioTemporalLayerFactory;

public:
  std::unique_ptr<Process::AudioInlet> inlet;
  std::unique_ptr<Process::AudioOutlet> outlet;

  //! At most one outlet for each of MIDI, textures and geometries: what the
  //! intervals propagate, to cable it or give it an address here. It also
  //! goes to the parent if the outlet propagates, or if there is none.
  Process::UserPorts* userPorts() noexcept override { return &m_userPorts; }
  const Dataflow::UserPortList& forwardedPorts() const noexcept { return m_userPorts; }
  //! A preset with nothing but the ports of this one
  static QByteArray portsOfPreset(const rapidjson::Value& preset);
  bool presetChangesPorts(const Process::Preset& preset) const noexcept override;

  ProcessModel(
      const TimeVal& duration, const Id<Process::ProcessModel>& id,
      const score::DocumentContext& ctx, QObject* parent);
  template <typename Impl>
  ProcessModel(Impl& vis, const score::DocumentContext& ctx, QObject* parent)
      : Process::ProcessModel{vis, parent}
      , m_context{ctx}
  {
    vis.writeTo(*this);
    init();
  }

  const score::DocumentContext& context() const noexcept { return m_context; }

  //! The intervals higher on the screen are above.
  std::optional<int64_t> pictureRank(const QObject& object) const noexcept override;
  void init();
  bool hasCycles() const noexcept;

  ~ProcessModel() override;

  //! The closest start of a scene of its intervals. Not one that goes along with
  //! `moved`: its own, and those of what comes after a sync or an event.
  std::optional<TimeVal>
  closestScene(const QObject* moved, const TimeVal& t) const noexcept;

  //// ScenarioModel specifics ////

  // Accessors
  score::IndirectContainer<IntervalModel> getIntervals() const final override
  {
    return intervals.map().as_indirect_vec();
  }

  score::IndirectContainer<StateModel> getStates() const final override
  {
    return states.map().as_indirect_vec();
  }

  score::IndirectContainer<EventModel> getEvents() const final override
  {
    return events.map().as_indirect_vec();
  }

  score::IndirectContainer<TimeSyncModel> getTimeSyncs() const final override
  {
    return timeSyncs.map().as_indirect_vec();
  }

  IntervalModel* findInterval(const Id<IntervalModel>& id) const final override
  {
    if(auto it = intervals.map().m_map.find(id); it != intervals.map().m_map.end())
    {
      return it->second;
    }
    return nullptr;
  }
  EventModel* findEvent(const Id<EventModel>& id) const final override
  {
    if(auto it = events.map().m_map.find(id); it != events.map().m_map.end())
    {
      return it->second;
    }
    return nullptr;
  }
  TimeSyncModel* findTimeSync(const Id<TimeSyncModel>& id) const final override
  {
    if(auto it = timeSyncs.map().m_map.find(id); it != timeSyncs.map().m_map.end())
    {
      return it->second;
    }
    return nullptr;
  }
  StateModel* findState(const Id<StateModel>& id) const final override
  {
    if(auto it = states.map().m_map.find(id); it != states.map().m_map.end())
    {
      return it->second;
    }
    return nullptr;
  }

  IntervalModel& interval(const Id<IntervalModel>& intervalId) const final override
  {
    return intervals.at(intervalId);
  }
  EventModel& event(const Id<EventModel>& eventId) const final override
  {
    return events.at(eventId);
  }
  TimeSyncModel& timeSync(const Id<TimeSyncModel>& timeSyncId) const final override
  {
    return timeSyncs.at(timeSyncId);
  }
  StateModel& state(const Id<StateModel>& stId) const final override
  {
    return states.at(stId);
  }
  CommentBlockModel& comment(const Id<CommentBlockModel>& cmtId) const
  {
    return comments.at(cmtId);
  }

  TimeSyncModel& startTimeSync() const { return timeSyncs.at(m_startTimeSyncId); }

  EventModel& startEvent() const { return events.at(m_startEventId); }

  score::EntityMap<IntervalModel> intervals;
  score::EntityMap<EventModel> events;
  score::EntityMap<TimeSyncModel> timeSyncs;
  score::EntityMap<StateModel> states;
  score::EntityMap<CommentBlockModel> comments;

  void intervalMoved(const Scenario::IntervalModel* arg_1) const
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, intervalMoved, arg_1)

  void locked() E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, locked)
  void unlocked() E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, unlocked)

  //! Around a change of the content as a whole: what is made in it while the
  //! score plays goes on from the current date.
  void replacingContent(bool b)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, replacingContent, b)

  void lock() { locked(); };
  W_SLOT(lock)
  void unlock() { unlocked(); };
  W_SLOT(unlock)

  //// ProcessModel specifics ////
  void setDurationAndScale(const TimeVal& newDuration) noexcept override;
  void setDurationAndGrow(const TimeVal& newDuration) noexcept override;
  void setDurationAndShrink(const TimeVal& newDuration) noexcept override;

  void ancestorStartDateChanged() override;
  void ancestorTempoChanged() override;

  Selection selectableChildren() const noexcept override;
  Selection selectedChildren() const noexcept override;

  //! Starting an interval stops the others.
  bool exclusive() const noexcept { return m_exclusive; }
  void setExclusive(bool b);
  void exclusiveChanged(bool b) E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, exclusiveChanged, b)
  //! The third mode, after parallel and exclusive: starting an interval stops
  //! the running ones of its exclusive group (IntervalModel::exclusiveGroup).
  bool exclusiveGroups() const noexcept { return m_exclusiveGroups; }
  void setExclusiveGroups(bool b);
  void exclusiveGroupsChanged(bool b)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, exclusiveGroupsChanged, b)

  PROPERTY(bool, exclusive READ exclusive WRITE setExclusive NOTIFY exclusiveChanged)
  PROPERTY(
      bool, exclusiveGroups READ exclusiveGroups WRITE setExclusiveGroups NOTIFY
                exclusiveGroupsChanged)

private:
  bool m_exclusive{};
  bool m_exclusiveGroups{};

  //! Beside what is there; without content in the preset, its ports only.
  void loadPreset(const Process::Preset& preset) override;
  Process::Preset savePreset() const noexcept override;

  void setSelection(const Selection& s) const noexcept override;
  bool event(QEvent* e) override { return QObject::event(e); }

  TimeVal contentDuration() const noexcept override;
  //! contentDuration() follows the dates of the syncs
  void watchTimeSync(TimeSyncModel& ts);
  void on_timeSyncAdded(TimeSyncModel& ts);
  void on_timeSyncRemoved(const TimeSyncModel& ts);
  void on_timeSyncsReplaced();

  //! Snaps what is dragged in a sibling process to the closest time sync.
  std::optional<Process::MagneticInfo>
  magneticPosition(const QObject* o, const TimeVal t) const noexcept override;

  template <typename Fun>
  void apply(Fun fun) const
  {
    fun(&ProcessModel::intervals);
    fun(&ProcessModel::states);
    fun(&ProcessModel::events);
    fun(&ProcessModel::timeSyncs);
    fun(&ProcessModel::comments);
  }
  Dataflow::ForwardedOutlets m_userPorts{*this, m_inlets, m_outlets};

  const score::DocumentContext& m_context;

  Id<TimeSyncModel> m_startTimeSyncId{};
  Id<EventModel> m_startEventId{};
  Id<StateModel> m_startStateId{};
  // By default, creation in the void will make a interval
  // that goes to the startEvent and add a new state

  std::unique_ptr<TimenodeGraph> m_graph;
};

Scenario::ProcessModel* closestParentScenario(const QObject* parentObj) noexcept;
}
// TODO this ought to go in Selection.hpp ?
template <typename Vector>
std::vector<const typename Vector::value_type*> selectedElements(const Vector& in)
{
  std::vector<const typename Vector::value_type*> out;
  for(const auto& elt : in)
  {
    if(elt.selection.get())
      out.push_back(&elt);
  }

  return out;
}

template <typename T, typename Container>
std::vector<const T*> filterSelectionByType(const Container& sel)
{
  std::vector<const T*> selected_elements;
  for(auto obj : sel)
  {
    // TODO replace with a virtual Element::type() which will be faster.
    if(auto casted_obj = qobject_cast<const T*>(obj.data()))
    {
      if(casted_obj->selection.get())
      {
        selected_elements.push_back(casted_obj);
      }
    }
  }

  return selected_elements;
}

namespace Scenario
{
SCORE_PLUGIN_SCENARIO_EXPORT const QVector<Id<IntervalModel>> intervalsBeforeTimeSync(
    const Scenario::ProcessModel&, const Id<TimeSyncModel>& timeSyncId);

inline auto& intervals(const Scenario::ProcessModel& scenar)
{
  return scenar.intervals;
}
inline auto& events(const Scenario::ProcessModel& scenar)
{
  return scenar.events;
}
inline auto& timeSyncs(const Scenario::ProcessModel& scenar)
{
  return scenar.timeSyncs;
}
inline auto& states(const Scenario::ProcessModel& scenar)
{
  return scenar.states;
}

template <>
struct ElementTraits<Scenario::ProcessModel, IntervalModel>
{
  static const constexpr auto accessor = static_cast<
      const score::EntityMap<IntervalModel>& (*)(const Scenario::ProcessModel&)>(
      &intervals);
};
template <>
struct ElementTraits<Scenario::ProcessModel, EventModel>
{
  static const constexpr auto accessor = static_cast<
      const score::EntityMap<EventModel>& (*)(const Scenario::ProcessModel&)>(&events);
};
template <>
struct ElementTraits<Scenario::ProcessModel, TimeSyncModel>
{
  static const constexpr auto accessor = static_cast<
      const score::EntityMap<TimeSyncModel>& (*)(const Scenario::ProcessModel&)>(
      &timeSyncs);
};
template <>
struct ElementTraits<Scenario::ProcessModel, StateModel>
{
  static const constexpr auto accessor = static_cast<
      const score::EntityMap<StateModel>& (*)(const Scenario::ProcessModel&)>(&states);
};
}
DESCRIPTION_METADATA(SCORE_PLUGIN_SCENARIO_EXPORT, Scenario::ProcessModel, "Scenario")

Q_DECLARE_METATYPE(const Scenario::ProcessModel*)
Q_DECLARE_METATYPE(Scenario::ProcessModel*)
W_REGISTER_ARGTYPE(const Scenario::ProcessModel*)
W_REGISTER_ARGTYPE(Scenario::ProcessModel*)
W_REGISTER_ARGTYPE(const Scenario::ProcessModel&)
W_REGISTER_ARGTYPE(Scenario::ProcessModel&)
W_REGISTER_ARGTYPE(Scenario::ProcessModel)
