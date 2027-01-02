#pragma once
#include <Process/ProcessMimeSerialization.hpp>

#include <Scenario/Palette/ScenarioPoint.hpp>
#include <Scenario/Process/ScenarioModel.hpp>

#include <Dataflow/Commands/CableHelpers.hpp>

#include <score/command/AggregateCommand.hpp>
#include <score/command/Dispatchers/MacroCommandDispatcher.hpp>
#include <score/command/PropertyCommand.hpp>
#include <score/document/DocumentContext.hpp>

#include <QPointer>

#include <memory>
#include <span>
#include <vector>

namespace Curve
{
struct CurveDomain;
}
namespace Scenario
{
class ScenarioDocumentModel;
namespace Command
{
class SCORE_PLUGIN_SCENARIO_EXPORT Macro
{
  RedoMacroCommandDispatcher<score::AggregateCommand> m;

  struct Added
  {
    QPointer<const IntervalModel> interval;
    std::vector<QPointer<const Process::ProcessModel>> processes;
  };
  std::vector<Added> m_added;
  std::vector<Added> m_created;

  Process::ProcessModel*
  added(const IntervalModel& interval, const Id<Process::ProcessModel>& id);
  Process::ProcessModel*
  created(const IntervalModel& interval, const Id<Process::ProcessModel>& id);
  //! In a process that holds others
  struct Hosted
  {
    QPointer<const Process::ProcessModel> host;
    std::vector<QPointer<const Process::ProcessModel>> processes;
  };
  std::vector<Hosted> m_hosted;
  Process::ProcessModel*
  hosted(const Process::ProcessModel& host, const Id<Process::ProcessModel>& id);
  //! A new process shows its sound in its inputs and outputs, if it has these.
  void showOwnPorts(const Process::ProcessModel& proc);
  void completeAdded();

public:
  Macro(score::AggregateCommand* cmd, const score::DocumentContext& ctx);
  ~Macro();

  StateModel&
  createState(const Scenario::ProcessModel& scenar, const Id<EventModel>& ev, double y);

  std::tuple<TimeSyncModel&, EventModel&, StateModel&>
  createDot(const Scenario::ProcessModel& scenar, Scenario::Point pt);

  IntervalModel&
  createBox(const Scenario::ProcessModel& scenar, TimeVal start, TimeVal end, double y);

  IntervalModel& createIntervalAfter(
      const Scenario::ProcessModel& scenar, const Id<Scenario::StateModel>& state,
      Scenario::Point pt);

  IntervalModel& createInterval(
      const Scenario::ProcessModel& scenar, const Id<Scenario::StateModel>& start,
      const Id<Scenario::StateModel>& end, bool graphal = false);

  Process::ProcessModel* createProcess(
      const Scenario::StateModel& st, const UuidKey<Process::ProcessModel>& key,
      const QString& data);

  Process::ProcessModel* createProcess(
      const Scenario::IntervalModel& interval, const UuidKey<Process::ProcessModel>& key,
      const QString& data, const QPointF& pos);

  Process::ProcessModel* createProcess(
      const Scenario::IntervalModel& interval, const Process::ProcessData& data,
      const QPointF& pos);

  template <typename T>
  T& createProcess(
      const Scenario::IntervalModel& interval, const QString& data, const QPointF& pos)
  {
    return *safe_cast<T*>(
        this->createProcess(interval, Metadata<ConcreteKey_k, T>::get(), data, pos));
  }

  Process::ProcessModel* createProcessInNewSlot(
      const Scenario::IntervalModel& interval, const UuidKey<Process::ProcessModel>& key,
      const QString& data);

  Process::ProcessModel* createProcessInNewSlot(
      const Scenario::IntervalModel& interval, const UuidKey<Process::ProcessModel>& key,
      const QString& data, const QPointF& pos);

  Process::ProcessModel* createProcessInNewSlot(
      const Scenario::IntervalModel& interval, const Process::ProcessData& data);
  Process::ProcessModel* createProcessInNewSlot(
      const Scenario::IntervalModel& interval, const Process::ProcessData& data,
      const QPointF& pos);

  template <typename T>
  T& createProcessInNewSlot(const Scenario::IntervalModel& interval, const QString& data)
  {
    return *safe_cast<T*>(
        this->createProcessInNewSlot(interval, Metadata<ConcreteKey_k, T>::get(), data));
  }

  Process::ProcessModel*
  loadProcess(const Scenario::IntervalModel& interval, const rapidjson::Value& procdata);
  Process::ProcessModel* loadProcessInSlot(
      const Scenario::IntervalModel& interval, const rapidjson::Value& procdata);
  Process::ProcessModel* loadProcessFromPreset(
      const IntervalModel& interval, const Process::Preset& preset,
      QPointF pos = QPointF{});

  //! A child of a process host (Nodal, Javascript).
  Process::ProcessModel* createChildProcess(
      const Process::ProcessModel& host, const UuidKey<Process::ProcessModel>& key,
      const QString& data, QPointF pos);
  //! With the name of what was dropped, if it has one.
  Process::ProcessModel* createChildProcess(
      const Process::ProcessModel& host, const Process::ProcessData& data, QPointF pos);
  Process::ProcessModel* loadChildProcessFromPreset(
      const Process::ProcessModel& host, const Process::Preset& preset, QPointF pos);

  void createViewForNewProcess(
      const IntervalModel& interval, const Process::ProcessModel& proc);

  void clearInterval(const Scenario::IntervalModel&);

  void resizeInterval(const IntervalModel& itv, const TimeVal& dur);

  void setIntervalMin(const IntervalModel& itv, const TimeVal& dur, bool noMin);

  void setIntervalMax(const IntervalModel& itv, const TimeVal& dur, bool infinite);

  void createSlot(const Scenario::IntervalModel& interval);

  void addLayer(
      const Scenario::IntervalModel& interval, int slot_index,
      const Process::ProcessModel& proc);

  void addLayerToLastSlot(
      const Scenario::IntervalModel& interval, const Process::ProcessModel& proc);

  void addLayerInNewSlot(
      const Scenario::IntervalModel& interval, const Process::ProcessModel& proc);

  void addLayer(const Scenario::SlotPath& slotpath, const Process::ProcessModel& proc);

  void showRack(const Scenario::IntervalModel& interval);

  void resizeSlot(
      const Scenario::IntervalModel& interval, const SlotPath& slotPath, double newSize);

  void resizeSlot(
      const Scenario::IntervalModel& interval, SlotPath&& slotPath, double newSize);

  //! Its front process, in a slot of its own of the same height, before \p to.
  void moveSlot(const Scenario::IntervalModel& interval, int from, int to);

  IntervalModel&
  duplicate(const Scenario::ProcessModel& scenario, const Scenario::IntervalModel& itv);

  Process::ProcessModel& duplicateProcess(
      const Scenario::IntervalModel& itv, const Process::ProcessModel& process);

  //! `copy` holds "Processes" and "Cables", as copySelectedProcesses writes them
  void pasteProcesses(
      const Scenario::IntervalModel& interval, rapidjson::Value& copy, ExpandMode mode,
      QPointF pos);

  void pasteElements(
      const Scenario::ProcessModel& scenario, const rapidjson::Value& objs,
      Scenario::Point pos);

  void pasteElementsAfter(
      const ProcessModel& scenario, const TimeSyncModel& sync,
      const rapidjson::Value& objs, double scale);

  void mergeTimeSyncs(
      const Scenario::ProcessModel& scenario, const Id<TimeSyncModel>& a,
      const Id<TimeSyncModel>& b);

  void moveProcess(
      const Scenario::IntervalModel& old_interval,
      const Scenario::IntervalModel& new_interval,
      const Id<Process::ProcessModel>& proc);

  void moveSlot(
      const IntervalModel& old_interval, const IntervalModel& new_interval,
      int slot_idx);

  void removeProcess(
      const Scenario::IntervalModel& interval, const Id<Process::ProcessModel>& proc);

  Process::Cable& createCable(      const Scenario::ScenarioDocumentModel& dp, const Process::Port& source,
      const Process::Port& sink, Process::CableType t);

  void
  removeCable(const Scenario::ScenarioDocumentModel& dp, const Process::Cable& theCable);

  void loadCables(const ObjectPath& parent, const Dataflow::SerializedCables& c);
  void removeElements(const Scenario::ProcessModel& scenario, const Selection& sel);

  void addMessages(const Scenario::StateModel& state, State::MessageList msgs);

  void findAndReplace(
      std::span<QObject*> sel, const State::Address& oldRoot,
      const State::Address& newRoot);

  std::vector<Process::ProcessModel*>
  automate(const Scenario::IntervalModel& scenar, const QString& addr);

  Process::ProcessModel*
  automate(const Scenario::IntervalModel& parent, const Process::Inlet& port);

  Process::ProcessModel& automate(
      const IntervalModel& interval, const std::vector<SlotPath>& slotList,
      Id<Process::ProcessModel> curveId, State::AddressAccessor address,
      const Curve::CurveDomain& dom, bool tween);

  template <typename Property, typename T, typename U>
  void setProperty(const T& object, U&& value)
  {
    auto cmd
        = new typename score::PropertyCommand_T<Property>::template command<void>::type{
            object, std::forward<U>(value)};
    m.submit(cmd);
  }

  //! After createProcess() without a ProcessData, for a process that the user adds:
  //! see ProcessModelFactory::begin
  void begin(const Process::ProcessModel& proc);
  //! Before automations of the addresses are added to the interval, or changed
  //! there: what this changes around the interval is given back by an undo
  void keepValuesAround(
      const IntervalModel& interval, std::span<const State::Address> addresses);
  void submit(score::Command* cmd);
  //! `cmd` is done already
  void addApplied(score::Command* cmd);
  void commit();
  void release();
  //! Forgets the commands without undoing them: for a document that goes away.
  void discard();

  int count() const;
  //! Takes back the last command submitted. It is not undone.
  std::unique_ptr<score::Command> takeLast();
};
}
}
