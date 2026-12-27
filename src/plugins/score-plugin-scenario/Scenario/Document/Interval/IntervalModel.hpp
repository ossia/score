#pragma once
#include <array>
#include <Process/Dataflow/PictureStack.hpp>
#include <Process/Dataflow/TimeSignature.hpp>
#include <Process/Instantiations.hpp>
#include <Process/Process.hpp>
#include <Process/DurationHolder.hpp>
#include <Process/Scene/SceneHolder.hpp>
#include <Process/Scene/TriggerState.hpp>
#include <Process/TimeValue.hpp>

#include <Scenario/Document/Interval/ExecutionState.hpp>
#include <Scenario/Document/Interval/IntervalDurations.hpp>
#include <Scenario/Document/Interval/Slot.hpp>
#include <Scenario/Document/Interval/TimeSignatureMap.hpp>
#include <Scenario/Document/Metatypes.hpp>
#include <Scenario/Document/ModelConsistency.hpp>

#include <LocalTree/AddressHolder.hpp>

#include <score/model/Component.hpp>
#include <score/model/EntityImpl.hpp>
#include <score/model/EntityMap.hpp>
#include <score/model/IdentifiedObject.hpp>
#include <score/model/Identifier.hpp>
#include <score/selection/Selectable.hpp>
#include <score/serialization/MapSerialization.hpp>
#include <score/tools/Metadata.hpp>
#include <score/tools/std/Optional.hpp>

#include <QObject>
#include <QPointer>

#include <nano_signal_slot.hpp>

#include <span>
#include <verdigris>

class DataStream;
class JSONObject;
namespace Process
{
class AudioInlet;
class AudioOutlet;
struct SceneMarker;
struct SceneSettings;
struct SceneStatus;
struct SceneRequest;
}
namespace Curve
{
class Model;
}
namespace Scenario
{
class SceneModel;
class StateModel;
class TempoProcess;

//! Which scenes an interval plays
enum class SceneLevel : uint8_t
{
  Parent,
  Own,
  None
};

class SCORE_PLUGIN_SCENARIO_EXPORT IntervalModel final
    : public score::Entity<IntervalModel>
    , public Nano::Observer
    , public LocalTree::AddressHolder
    , public Process::PictureStack
    , public Process::SceneHolder
    , public Process::DurationHolder
{
  W_OBJECT(IntervalModel)

  SCORE_SERIALIZE_FRIENDS
  friend struct IntervalSaveData;
  friend struct SlotPath;

public:
  std::unique_ptr<Process::AudioInlet> inlet;
  std::unique_ptr<Process::AudioOutlet> outlet;
  //! What goes in and out besides the sound: MIDI, textures, geometries. They are always
  //! there, null if the application has no such type. Saved once they are used.
  //! @{
  std::array<std::unique_ptr<Process::Inlet>, 3> otherInlets;
  std::array<std::unique_ptr<Process::Outlet>, 3> otherOutlets;
  //! @}

  /** Properties of the class **/
  score::EntityMap<Process::ProcessModel, true> processes;
  //! The processes added last are above.
  std::optional<int64_t> pictureRank(const QObject& object) const noexcept override;

  Selectable selection{this};
  ModelConsistency consistency{nullptr};
  IntervalDurations duration{*this};

  /** The class **/
  IntervalModel(
      const Id<IntervalModel>&, double yPos, const score::DocumentContext& ctx,
      QObject* parent);

  ~IntervalModel();

  // Serialization
  IntervalModel(
      DataStream::Deserializer& vis, const score::DocumentContext& ctx, QObject* parent);
  IntervalModel(
      JSONObject::Deserializer& vis, const score::DocumentContext& ctx, QObject* parent);
  IntervalModel(
      DataStream::Deserializer&& vis, const score::DocumentContext& ctx,
      QObject* parent);
  IntervalModel(
      JSONObject::Deserializer&& vis, const score::DocumentContext& ctx,
      QObject* parent);

  const score::DocumentContext& context() const noexcept { return m_context; }
  const Id<StateModel>& startState() const noexcept;
  void setStartState(const Id<StateModel>& eventId);

  const Id<StateModel>& endState() const noexcept;
  void setEndState(const Id<StateModel>& endState);

  const TimeVal& date() const noexcept;
  void setStartDate(const TimeVal& start);
  void translate(const TimeVal& deltaTime);

  //! The interval's start, in flicks, relative to its parent scenario.
  //!
  //! Read-only and in flicks: that is how time is already spelled on the
  //! Javascript side (TokenRequestValueType::date and friends return a raw
  //! .impl), and leaving it read-only keeps every position change going through
  //! a command, so undo still works.
  double dateInFlicks() const noexcept { return date().impl; }

  double heightPercentage() const noexcept;

  void startExecution();
  void stopExecution();
  // Resets the execution display recursively
  void reset();

  void setHeightPercentage(double arg);
  void setExecutionState(IntervalExecutionState);

  IntervalExecutionState executionState() const;

  // Mode
  enum ViewMode : bool
  {
    Temporal = 0,
    Nodal = 1
  };
  ViewMode viewMode() const noexcept;
  void setViewMode(ViewMode v);
  //! Whether the mode was decided: by the user, or when the interval was
  //! first shown. Until then it may still be chosen from what it holds.
  bool viewModeSettled() const noexcept { return m_viewModeSettled; }
  void setViewModeSettled() noexcept { m_viewModeSettled = true; }
  void viewModeChanged(ViewMode v)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, viewModeChanged, v)

  // Node view properties (both small and full view)
  //! Whether it has a nodal canvas, in its small or its full view. Adding the
  //! first process without a time axis makes one, with a new viewport.
  bool hasNodalSlot() const noexcept;

  //! The point of the node canvas shown at the center of the view, in canvas
  //! coordinates. Unset until the canvas has been shown once: the view then
  //! picks one (the center of the nodes, or what an older document's pan
  //! offset amounts to) and stores it here.
  std::optional<QPointF> nodalCenter() const noexcept;
  //! None: the canvas centers on its nodes when it is shown.
  void setNodalCenter(std::optional<QPointF> center);
  //! Pan offset relative to the nodes' center, the only thing documents saved
  //! before nodalCenter() existed stored. Read-only, for its conversion.
  QPointF legacyNodalOffset() const noexcept;
  double nodalScale() const noexcept;
  void setNodalScale(double z);

  // Full view properties:
  ZoomRatio zoom() const noexcept;
  void setZoom(const ::ZoomRatio& zoom);

  TimeVal midTime() const noexcept;
  void setMidTime(const TimeVal& value);

  void setSmallViewVisible(bool);
  bool smallViewVisible() const noexcept;

  const Rack& smallView() const noexcept { return m_smallView; }
  const FullRack& fullView() const noexcept { return m_fullView; }

  void clearSmallView();
  void clearFullView();
  void replaceSmallView(const Rack& other);
  //! Same result as replaceSmallView, but when `other` only adds one slot or
  //! one layer to the current rack (what undoing a process removal does), it
  //! is applied incrementally: the presenters then create that slot or layer
  //! instead of rebuilding every slot of the interval.
  void restoreSmallView(const Rack& other);
  void replaceFullView(const FullRack& other);
  //! Same result as replaceFullView; when only the last slot changes places,
  //! the others keep their presenters.
  void restoreFullView(const FullRack& other);

  // Adding and removing slots and layers is only for the small view
  void addSlot(Slot s);
  void addSlot(Slot s, int pos);
  void removeSlot(int pos);

  void addLayer(int slot, Id<Process::ProcessModel>);
  void removeLayer(int slot, Id<Process::ProcessModel>);

  void putLayerToFront(int slot, Id<Process::ProcessModel>);
  void putLayerToFront(int slot, std::nullopt_t);

  void swapSlots(int pos1, int pos2, Slot::RackView fullview);

  double getSlotHeight(const SlotId& slot) const;
  //! What setSlotHeight takes back: 0 for the full view's nodal slot while
  //! it follows the small view's, else the height
  double storedSlotHeight(const SlotId& slot) const;
  //! 0 sets the full view's nodal slot back to following the small view's
  void setSlotHeight(const SlotId& slot, double height);
  //! In the full view, for the slots whose height was never changed. Not saved.
  void setSharedSlotHeight(double height) noexcept { m_sharedSlotHeight = height; }
  [[nodiscard]] bool sharesHeight(const SlotId& slot) const;
  [[nodiscard]] double shownSlotHeight(const Process::ProcessModel& proc) const noexcept;
  double getHeight() const noexcept;

  //! Must be called with a process which is a child of this interval.
  double getSlotHeightForProcess(const Id<Process::ProcessModel>& p) const;

  const Slot* findSmallViewSlot(int slot) const;
  const Slot& getSmallViewSlot(int slot) const;
  Slot& getSmallViewSlot(int slot);

  const FullSlot* findFullViewSlot(int slot) const;
  const FullSlot& getFullViewSlot(int slot) const;
  FullSlot& getFullViewSlot(int slot);

  //! The saved mute: only commands and scripts change it. Setting it also sets
  //! the live one.
  bool muted() const noexcept { return m_muted; }
  void setMuted(bool m);

  //! The mute that plays, never saved: goes back to muted() at the end of the
  //! execution, as the live speed.
  bool liveMuted() const noexcept { return m_liveMuted; }
  void setLiveMuted(bool m);

  bool soloed() const noexcept { return m_soloed; }
  void setSoloed(bool m);

  //! Silenced because another bus is soloed. Computed by the document from
  //! the buses' solo states, never saved.
  bool soloMuted() const noexcept { return m_soloMuted; }
  void setSoloMuted(bool m);

  //! What the execution hears: muted, or silenced by another bus's solo.
  bool effectivelyMuted() const noexcept { return m_liveMuted || m_soloMuted; }

  bool graphal() const noexcept { return m_graphal; }
  void setGraphal(bool m);

  bool executing() const noexcept { return m_executing; }
  void setExecuting(bool m);

  //! How far down its full view was scrolled when it was left. Not saved.
  int scroll() const noexcept { return m_scroll; }
  void setScroll(int px) noexcept { m_scroll = px; }

  //! Whether a start or a stop was asked and waits for its time, a bar for
  //! instance. Execution feedback, not saved.
  bool startWaits() const noexcept { return m_startWaits; }
  bool stopWaits() const noexcept { return m_stopWaits; }
  void setWaiting(bool start, bool stop);

  // Tempo stuff
  bool hasTimeSignature() const noexcept { return m_hasSignature; }
  void setHasTimeSignature(bool b);

  TimeVal contentDuration() const noexcept;

  TempoProcess* tempoCurve() const noexcept;

  void ancestorStartDateChanged();
  void ancestorTempoChanged();

  void addSignature(TimeVal t, ossia::time_signature sig);
  void removeSignature(TimeVal t);
  void setTimeSignatureMap(const TimeSignatureMap& map);
  const TimeSignatureMap& timeSignatureMap() const noexcept;

  ossia::musical_sync quantizationRate() const noexcept;
  void setQuantizationRate(ossia::musical_sync b);

  //! In a scenario playing its exclusive groups, starting this interval stops
  //! the running intervals of the same group. -1: in no group.
  static constexpr int maxExclusiveGroup = 999;
  int exclusiveGroup() const noexcept { return m_exclusiveGroup; }
  void setExclusiveGroup(int g);

  //! How many times the interval started since the document started playing.
  //! Execution feedback, not saved.
  int runCount() const noexcept { return m_runCount; }
  void setRunCount(int c);

  //! Published under score:/intervals/<name> to play and stop it remotely.
  bool scriptable() const noexcept { return m_scriptable; }
  void setScriptable(bool b);

  //! The scenes this interval has, null if it plays those of its parents, or none.
  const Process::SceneSettings* scenes() const noexcept;
  const Process::SceneSettings* heldScenes() const noexcept override { return scenes(); }
  bool endsSceneSearch() const noexcept override { return m_ownScenes; }
  SceneLevel sceneLevel() const noexcept;
  void onHeldScenesChanged(
      const QObject& receiver, std::function<void()> f) const override;
  TimeVal latestEnd() const noexcept override;
  //! Whether it can play this date
  bool reaches(const TimeVal& date) const noexcept;
  void onLatestEndChanged(
      const QObject& receiver, std::function<void()> f) const override;
  //! What was last set, even without any scene in it, or if it is not used: an interval
  //! that plays those of its parents keeps its own.
  const Process::SceneSettings* sceneSettings() const noexcept { return m_scenes.get(); }
  //! `own`: what is inside does not play the scenes of the parents. Without any scene,
  //! it plays none.
  void setScenes(const std::optional<Process::SceneSettings>& s, bool own);
  const std::vector<Process::SceneMarker>& sceneMarkers() const noexcept;
  void setSceneMarkers(const std::vector<Process::SceneMarker>& markers);
  //! One for each scene of sceneSettings(). Null for another.
  SceneModel* sceneModel(const Id<Process::Scene>& scene) const noexcept;
  const std::vector<std::unique_ptr<SceneModel>>& sceneModels() const noexcept
  {
    return m_sceneModels;
  }

  //! What the execution plays
  const Process::SceneStatus& sceneStatus() const noexcept;
  void setSceneStatus(const Process::SceneStatus& s);
  //! The one launched before the interval plays
  void forgetWaitingScene();
  //! Whether the markers of the scenes start them: a performance control, neither
  //! saved nor undone. It stays so whatever the interval does.
  bool followsMarkers() const noexcept { return m_followsMarkers; }
  void setFollowsMarkers(bool follows);
  //! The marker it is asked to play from, as long as it waits for the grid
  const std::optional<TimeVal>& waitingMarker() const noexcept { return m_waitingMarker; }
  void setWaitingMarker(std::optional<TimeVal> date);

  //! What the execution does with the triggers of the scenes
  const Process::TriggerStates& triggerStates() const noexcept;
  void setTriggerStates(Process::TriggerStates s);

  //! Those of the scenes: their triggers and what they send
  void forEachAddress(
      const std::function<void(const State::AddressAccessor&)>& f) const override;
  void mapAddresses(const LocalTree::AddressMapping& map) override;
  void onAddressesChanged(QObject& receiver, std::function<void()> f) override;
  score::Command* changeAddresses(const LocalTree::AddressMapping& map) const override;
  QString holderName() const override;

  void setStartMarker(TimeVal t);
  TimeVal startMarker() const noexcept;
  double startMarkerInFlicks() const noexcept { return startMarker().impl; }
  inline IntervalDurations* getDurations() noexcept { return &duration; }

  void hasTimeSignatureChanged(bool arg_1)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, hasTimeSignatureChanged, arg_1)
  void timeSignaturesChanged(const TimeSignatureMap& arg_1)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, timeSignaturesChanged, arg_1)
  void quantizationRateChanged(ossia::musical_sync arg)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, quantizationRateChanged, arg)
  void exclusiveGroupChanged(int arg)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, exclusiveGroupChanged, arg)
  void runCountChanged(int arg) E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, runCountChanged, arg)
  void scriptableChanged(bool arg)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, scriptableChanged, arg)

  void waitingMarkerChanged()
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, waitingMarkerChanged)
  void followsMarkersChanged()
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, followsMarkersChanged)
  //! Those of one of sceneModels()
  void sceneProcessesChanged()
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, sceneProcessesChanged)
  void scenesChanged() E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, scenesChanged)
  void sceneStatusChanged() E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, sceneStatusChanged)
  //! Many times per second: how long the pending scene waits, and nothing else
  void sceneWaitChanged() E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, sceneWaitChanged)
  //! What contains it plays other parts of it: ScenarioInterface::unplayed
  void unplayedChanged() E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, unplayedChanged)
  void triggerStatesChanged()
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, triggerStatesChanged)
  //! To the execution: ignored when the interval is not part of what plays
  void sceneRequested(const Process::SceneRequest& r)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, sceneRequested, r)

  void requestHeightChange(double y)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, requestHeightChange, y)
  void heightPercentageChanged(double arg_1)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, heightPercentageChanged, arg_1)

  void dateChanged(const TimeVal& arg_1)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, dateChanged, arg_1)
  void startMarkerChanged(const TimeVal& arg_1)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, startMarkerChanged, arg_1)

  void focusChanged(bool arg_1)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, focusChanged, arg_1)
  void executionStateChanged(Scenario::IntervalExecutionState arg_1)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, executionStateChanged, arg_1)

  void executionEvent(Scenario::IntervalExecutionEvent ev)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, executionEvent, ev)

  void smallViewVisibleChanged(bool fv)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, smallViewVisibleChanged, fv)

  void rackChanged(Scenario::Slot::RackView fv)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, rackChanged, fv)
  void slotAdded(Scenario::SlotId arg_1)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, slotAdded, arg_1)
  void slotRemoved(Scenario::SlotId arg_1)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, slotRemoved, arg_1)
  void slotResized(Scenario::SlotId arg_1)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, slotResized, arg_1)
  void slotsSwapped(int slot1, int slot2, Slot::RackView fv)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, slotsSwapped, slot1, slot2, fv)
  void heightFinishedChanging()
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, heightFinishedChanging)

  void layerAdded(Scenario::SlotId arg_1, Id<Process::ProcessModel> arg_2)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, layerAdded, arg_1, arg_2)
  void layerRemoved(Scenario::SlotId arg_1, Id<Process::ProcessModel> arg_2)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, layerRemoved, arg_1, arg_2)
  void frontLayerChanged(int arg_1, OptionalId<Process::ProcessModel> arg_2)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, frontLayerChanged, arg_1, arg_2)

  void mutedChanged(bool arg_1)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, mutedChanged, arg_1)
  void liveMutedChanged(bool arg_1)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, liveMutedChanged, arg_1)
  void soloedChanged(bool arg_1)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, soloedChanged, arg_1)
  void soloMutedChanged(bool arg_1)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, soloMutedChanged, arg_1)
  void executingChanged(bool arg_1)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, executingChanged, arg_1)
  void waitingChanged() E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, waitingChanged)

  void busChanged(bool arg_1) E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, busChanged, arg_1)

  void graphalChanged(bool arg_1)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, graphalChanged, arg_1)

  void nodalCenterChanged(QPointF arg_1)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, nodalCenterChanged, arg_1)
  void nodalScaleChanged(double arg_1)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_EXPORT, nodalScaleChanged, arg_1)

  PROPERTY(bool, muted READ muted WRITE setMuted NOTIFY mutedChanged)
  PROPERTY(
      bool, liveMuted READ liveMuted WRITE setLiveMuted NOTIFY liveMutedChanged)
  PROPERTY(bool, soloed READ soloed WRITE setSoloed NOTIFY soloedChanged)
  PROPERTY(bool, graphal READ graphal WRITE setGraphal NOTIFY graphalChanged)
  PROPERTY(
      double, heightPercentage READ heightPercentage WRITE setHeightPercentage NOTIFY
                  heightPercentageChanged)

  PROPERTY(
      bool, timeSignature READ hasTimeSignature WRITE setHasTimeSignature NOTIFY
                hasTimeSignatureChanged)

  PROPERTY(
      ossia::musical_sync, quantizationRate READ quantizationRate WRITE
                               setQuantizationRate NOTIFY quantizationRateChanged)
  PROPERTY(
      int, exclusiveGroup READ exclusiveGroup WRITE setExclusiveGroup NOTIFY
               exclusiveGroupChanged)
  PROPERTY(int, runCount READ runCount NOTIFY runCountChanged)
  PROPERTY(bool, scriptable READ scriptable WRITE setScriptable NOTIFY scriptableChanged)
  W_PROPERTY(IntervalDurations*, durations READ getDurations CONSTANT)

  PROPERTY(double, date READ dateInFlicks NOTIFY dateChanged)
  PROPERTY(
      double, startMarker READ startMarkerInFlicks NOTIFY startMarkerChanged)

private:
  void on_addProcess(Process::ProcessModel&);
  void on_removingProcess(const Process::ProcessModel&);
  void initConnections();
  //! The full view goes as far as them
  void showSceneMarkers();
  void updateSceneModels();
  void makeOtherPorts();
  void on_sceneProcess(const Process::ProcessModel&);

  // Model for the full view.
  // Note : it is also present in m_intervalViewModels.
  const score::DocumentContext& m_context;

  Rack m_smallView;
  FullRack m_fullView;

  TimeSignatureMap m_signatures;
  std::unique_ptr<Process::SceneSettings> m_scenes;
  std::vector<std::unique_ptr<SceneModel>> m_sceneModels;
  std::unique_ptr<Process::SceneStatus> m_sceneStatus;
  std::unique_ptr<Process::TriggerStates> m_triggerStates;

  Id<StateModel> m_startState;
  Id<StateModel> m_endState;

  TimeVal m_startMarker;
  std::optional<TimeVal> m_waitingMarker;

  TimeVal m_date;
  double m_heightPercentage{0.5};

  //! Set once the full view's nodal slot is resized: until then it is as
  //! tall as the small view's, where the nodes were fitted
  double m_nodalFullViewSlotHeight{0};
  double m_sharedSlotHeight{0};
  double m_quantRate{-1.0};
  int m_exclusiveGroup{-1};
  int m_runCount{};
  int m_scroll{};
  bool m_scriptable{};

  ::ZoomRatio m_zoom{-1};
  TimeVal m_center{};
  QPointF m_nodalOffset{};
  std::optional<QPointF> m_nodalCenter{};
  double m_nodalScale{1.0};
  IntervalExecutionState m_executionState : 2;
  ViewMode m_viewMode : 1;
  bool m_smallViewShown : 1;
  bool m_muted : 1;
  bool m_liveMuted : 1;
  bool m_soloed : 1;
  bool m_soloMuted : 1;
  bool m_executing : 1;

  bool m_hasSignature : 1;
  bool m_graphal : 1;
  bool m_viewModeSettled : 1;
  bool m_followsMarkers : 1 = true;
  bool m_ownScenes : 1 = false;
  bool m_startWaits : 1 = false;
  bool m_stopWaits : 1 = false;
};

SCORE_PLUGIN_SCENARIO_EXPORT
bool isInFullView(const Scenario::IntervalModel& cstr) noexcept;
SCORE_PLUGIN_SCENARIO_EXPORT
bool isInFullView(const Process::ProcessModel& cstr) noexcept;

SCORE_PLUGIN_SCENARIO_EXPORT
bool isBus(
    const Scenario::IntervalModel& model, const score::DocumentContext& ctx) noexcept;

//! A node that has never been laid out has a null size in the model: this is
//! the smallest thing Process::NodeItem can draw, title bar included.
static const constexpr QSizeF minimumNodeFootprint{75., 42.};

//! Footprint used when placing nodes in the nodal view for a process whose
//! on-screen size is not known yet (never displayed, or folded).
SCORE_PLUGIN_SCENARIO_EXPORT
QSizeF nodeFootprint(const Process::ProcessModel& process) noexcept;

//! Horizontal gap left between two nodes chained one after the other.
static const constexpr double nodeHorizontalMargin = 40.;

//! Vertical gap left between two nodes that would otherwise cover each other.
static const constexpr double nodeVerticalMargin = 20.;

//! Slides `desired` horizontally until a node of that size does not overlap
//! any process of `model`. `towardsRight` picks the direction, so that a
//! chain of processes keeps reading left-to-right.
SCORE_PLUGIN_SCENARIO_EXPORT
QPointF freeProcessPosition(
    const Scenario::IntervalModel& model, QPointF desired, QSizeF size,
    bool towardsRight = true, const Process::ProcessModel* ignore = nullptr) noexcept;

//! Slides `desired` downwards until a node of that size does not overlap any
//! process of `model`. The X is left where the caller put it, so a node
//! chained after another one stays next to it however much is drawn further
//! to the right.
SCORE_PLUGIN_SCENARIO_EXPORT
QPointF freeProcessPositionBelow(
    const Scenario::IntervalModel& model, QPointF desired, QSizeF size,
    const Process::ProcessModel* ignore = nullptr) noexcept;

//! In a column from the top left of the processes of `model`, under them: what
//! is made there without being asked where, one under the other.
SCORE_PLUGIN_SCENARIO_EXPORT
QPointF newProcessPositionInColumn(
    const Scenario::IntervalModel& model, QSizeF size) noexcept;

//! The position closest to `desired` where a node of that size does not
//! overlap any process of `model`, whichever side of them it is on: what a
//! drop at `desired` gets when something is already there.
SCORE_PLUGIN_SCENARIO_EXPORT
QPointF freeProcessPositionNear(
    const Scenario::IntervalModel& model, QPointF desired, QSizeF size,
    const Process::ProcessModel* ignore = nullptr) noexcept;

//! The same for several nodes that are placed together. `title`: what is above
//! each node, and not covered either.
SCORE_PLUGIN_SCENARIO_EXPORT
QPointF freeProcessPositionNear(
    const Scenario::IntervalModel& model, QPointF desired, QSizeF size,
    std::span<const Process::ProcessModel* const> ignore,
    double title = 0.) noexcept;

SCORE_PLUGIN_SCENARIO_EXPORT
QPointF newProcessPosition(const Scenario::IntervalModel& model) noexcept;

//! Position for a node created around `center`, such as the middle of what a
//! view shows: centred there, below the nodes that are already in the way.
SCORE_PLUGIN_SCENARIO_EXPORT
QPointF newProcessPositionAround(
    const Scenario::IntervalModel& model, QPointF center) noexcept;

//! Position for a node created right after `previous` in the signal chain.
//! `created`, when it already lives in the interval, gives its size and is
//! excluded from the overlap test.
SCORE_PLUGIN_SCENARIO_EXPORT
QPointF newProcessPositionAfter(
    const Scenario::IntervalModel& model, const Process::ProcessModel& previous,
    const Process::ProcessModel* created = nullptr) noexcept;

//! Position for a node created right before `next` in the signal chain.
//! `created` is excluded from the overlap test as it already lives in the
//! interval by the time its final position is known.
SCORE_PLUGIN_SCENARIO_EXPORT
QPointF newProcessPositionBefore(
    const Scenario::IntervalModel& model, const Process::ProcessModel& next,
    const Process::ProcessModel* created = nullptr) noexcept;

//! The same for a node of a known size, which is not made yet
SCORE_PLUGIN_SCENARIO_EXPORT
QPointF newProcessPositionAfter(
    const Scenario::IntervalModel& model, const Process::ProcessModel& previous,
    QSizeF size) noexcept;
SCORE_PLUGIN_SCENARIO_EXPORT
QPointF newProcessPositionBefore(
    const Scenario::IntervalModel& model, const Process::ProcessModel& next,
    QSizeF size) noexcept;

struct ParentTimeInfo
{
  const IntervalModel* parent;
  const IntervalModel* lastFound;
  TimeVal delta;
};

SCORE_PLUGIN_SCENARIO_EXPORT
IntervalModel* closestParentInterval(const QObject*) noexcept;

SCORE_PLUGIN_SCENARIO_EXPORT
ParentTimeInfo closestParentWithMusicalMetrics(const IntervalModel*);

//! The quantization a launch or stop of `itv` by hand uses: its own, else the
//! one of the closest parent with musical metrics, else the root's; 0 when
//! none is set.
SCORE_PLUGIN_SCENARIO_EXPORT
double launchQuantization(const IntervalModel& itv);
SCORE_PLUGIN_SCENARIO_EXPORT
ParentTimeInfo closestParentWithTempo(const IntervalModel*);
SCORE_PLUGIN_SCENARIO_EXPORT
ParentTimeInfo closestParentWithQuantification(const IntervalModel* self);

SCORE_PLUGIN_SCENARIO_EXPORT
TimeVal timeDelta(const IntervalModel* child, const IntervalModel* parent);

//! Where `parent` has to be moved for `itv` to be at `date`. Nothing when what
//! is in between has no date there, as what a process hosts.
SCORE_PLUGIN_SCENARIO_EXPORT
std::optional<TimeVal> dateInParent(
    const IntervalModel& itv, TimeVal date, const IntervalModel& parent) noexcept;
}

DEFAULT_MODEL_METADATA(Scenario::IntervalModel, "Interval")

Q_DECLARE_METATYPE(Scenario::IntervalModel::ViewMode)
W_REGISTER_ARGTYPE(Scenario::IntervalModel::ViewMode)
Q_DECLARE_METATYPE(QPointer<Scenario::IntervalModel>)
W_REGISTER_ARGTYPE(QPointer<Scenario::IntervalModel>)

TR_TEXT_METADATA(, Scenario::IntervalModel, PrettyName_k, "Interval")

Q_DECLARE_METATYPE(Scenario::IntervalModel*)
W_REGISTER_ARGTYPE(Scenario::IntervalModel*)
Q_DECLARE_METATYPE(const Scenario::IntervalModel*)
W_REGISTER_ARGTYPE(const Scenario::IntervalModel*)
