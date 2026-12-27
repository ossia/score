#pragma once
#include <Process/Dataflow/PortForward.hpp>
#include <Process/ExpandMode.hpp>
#include <Process/Preset.hpp>
#include <Process/ProcessFlags.hpp>
#include <Process/TimeValue.hpp>

#include <Magnetism/MagneticInfo.hpp>

#include <score/model/Component.hpp>
#include <score/model/EntityImpl.hpp>
#include <score/model/Identifier.hpp>
#include <score/model/ModelMetadata.hpp>
#include <score/plugins/SerializableInterface.hpp>
#include <score/selection/Selectable.hpp>
#include <score/selection/Selection.hpp>
#include <score/serialization/VisitorInterface.hpp>
#include <score/tools/Metadata.hpp>

#include <ossia/detail/small_vector.hpp>

#include <QString>

#include <QMetaProperty>
#include <score_lib_process_export.h>
#include <smallfun.hpp>

#include <memory>
#include <optional>
#include <vector>
#include <verdigris>

class ProcessStateDataInterface;
namespace ossia
{
class value;
}
namespace score
{
class Command;
struct DocumentContext;
}
namespace Device
{
struct FullAddressAccessorSettings;
}
namespace Process
{
//! Whether a node item shows its contents, and whether that was decided by the
//! user or is still left to the "too many ports to draw" heuristic.
//!
//! Auto is the default so that documents saved before this existed, and freshly
//! created processes, keep behaving the way they always did.
enum class FoldMode : int8_t
{
  Auto,
  Folded,
  Unfolded
};

//! What a process does while it plays.
enum class NodeState : int8_t
{
  On,       //!< It runs
  Bypassed, //!< It does not run: its input comes out unchanged
  Muted     //!< It does not run and gives nothing
};

class Port;
class Inlet;
class ControlInlet;
struct PatternRef;
class Outlet;
class AudioInlet;
class AudioOutlet;
class MidiInlet;
class MidiOutlet;
struct Monitor;
class ProcessModelFactory;
class LayerFactory;
class ProcessModel;
class ProcessHost;
class UserPorts;
class LayerFactory;
class ExternalFileMap;
struct Inlets;
struct Outlets;

//! The ports of the same type between which a bypassed process passes its input.
struct BypassPorts
{
  const Inlet* inlet{};
  const Outlet* outlet{};
  friend bool operator==(const BypassPorts&, const BypassPorts&) = default;
};

/**
 * @brief The Process class
 *
 * Interface to implement to make a process.
 */
class SCORE_LIB_PROCESS_EXPORT ProcessModel
    : public score::Entity<ProcessModel>
    , public score::SerializableInterface<ProcessModel>
{
  W_OBJECT(ProcessModel)
  SCORE_SERIALIZE_FRIENDS
public:
  Selectable selection{this};
  ProcessModel(
      TimeVal duration, const Id<ProcessModel>& id, const QString& name,
      QObject* parent);

  ProcessModel(DataStream::Deserializer& vis, QObject* parent);
  ProcessModel(JSONObject::Deserializer& vis, QObject* parent);

  virtual ~ProcessModel();

  // If the process can have multiple distinct implementations
  // for which presets are incompatible, e.g. VST, Faust...
  // This allows to differentiate them
  virtual QString effect() const noexcept;

  // A user-friendly text to show to the users
  virtual QString prettyName() const noexcept;
  virtual QString prettyShortName() const noexcept = 0;
  virtual QString category() const noexcept = 0;
  virtual QStringList tags() const noexcept = 0;
  virtual ProcessFlags flags() const noexcept = 0;

  //// Features of a process
  /// Duration
  void setParentDuration(ExpandMode mode, const TimeVal& t) noexcept;

  virtual TimeVal contentDuration() const noexcept;

  void setDuration(const TimeVal& other) noexcept;
  const TimeVal& duration() const noexcept;
  //! The process's length in flicks. Read-only: the duration follows the
  //! parent interval, and is changed through it.
  double durationInFlicks() const noexcept { return duration().impl; }

  /// Nodal things
  QPointF position() const noexcept;
  QSizeF size() const noexcept;

  void setPosition(const QPointF& v);
  void setSize(const QSizeF& v);

  void positionChanged(QPointF p) E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, positionChanged, p)
  void sizeChanged(QSizeF p) E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, sizeChanged, p)
  //! What contentDuration() returns may have changed
  void contentDurationChanged() E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, contentDurationChanged)

  PROPERTY(
      QPointF, position W_READ position W_WRITE setPosition W_NOTIFY positionChanged)
  PROPERTY(QSizeF, size W_READ size W_WRITE setSize W_NOTIFY sizeChanged)

  FoldMode foldMode() const noexcept;
  void setFoldMode(FoldMode v);
  void foldModeChanged(FoldMode v) E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, foldModeChanged, v)
  PROPERTY(
      FoldMode, foldMode W_READ foldMode W_WRITE setFoldMode W_NOTIFY foldModeChanged)

  //! Whether the node item should be drawn folded: the user's choice when there
  //! is one, the port-count heuristic otherwise.
  bool folded() const noexcept;

  //! The size a node item draws the process at while folded. size() keeps the
  //! unfolded size the node goes back to; this one is not saved, and stays
  //! empty until a node item has laid the folded process out.
  QSizeF foldedSize() const noexcept { return m_foldedSize; }
  void setFoldedSize(QSizeF v) noexcept { m_foldedSize = v; }

  /// States. The process has ownership.
  virtual ProcessStateDataInterface* startStateData() const noexcept;
  virtual ProcessStateDataInterface* endStateData() const noexcept;

  /// Selection
  virtual Selection selectableChildren() const noexcept;
  virtual Selection selectedChildren() const noexcept;
  virtual void setSelection(const Selection& s) const noexcept;

  static constexpr double DefaultSlotHeight = 300.;
  double getSlotHeight() const noexcept;
  void setSlotHeight(double) noexcept;

  const Process::Inlets& inlets() const noexcept { return m_inlets; }
  const Process::Outlets& outlets() const noexcept { return m_outlets; }

  Process::Inlet* inlet(const Id<Process::Port>&) const noexcept;
  Process::Outlet* outlet(const Id<Process::Port>&) const noexcept;

  //! Non-null when this process owns child processes (see ProcessHost).
  virtual ProcessHost* asHost() noexcept { return nullptr; }
  //! Not null if the user can give ports to the process.
  virtual UserPorts* userPorts() noexcept { return nullptr; }
  //! Made and removed by what it is in, not by the user.
  virtual bool madeByParent() const noexcept { return false; }
  const UserPorts* userPorts() const noexcept
  {
    return const_cast<ProcessModel*>(this)->userPorts();
  }
  const ProcessHost* asHost() const noexcept
  {
    return const_cast<ProcessModel*>(this)->asHost();
  }

  virtual void loadPreset(const Preset& preset);
  virtual Preset savePreset() const noexcept;
  virtual std::vector<Process::Preset> builtinPresets() const noexcept;
  //! Whether the preset applies to this process: same process key and same effect
  virtual bool presetMatches(const Preset& preset) const noexcept;
  //! Whether loading it can add, remove or change ports: cables are then
  //! saved and matched again around the load. Ports that follow the process's
  //! script or controls (DynamicPorts), or a preset of another script, do;
  //! controls only given values do not.
  virtual bool presetChangesPorts(const Preset& preset) const noexcept;
  //! presetChangesPorts for a process whose ports come from its script
  //! (effect()) alone: a preset of the same script keeps them.
  bool scriptPresetChangesPorts(const Preset& preset) const noexcept;

  // Called when an ancestor was moved in the timeline
  virtual void ancestorStartDateChanged();
  virtual void ancestorTempoChanged();

  //! What it has in the scenes of the interval around it, by name, for it to be
  //! moved to other scenes and back. Empty if nothing of it is in scenes.
  virtual QByteArray scenePlacement() const;
  //! Given what scenePlacement() was: as it was in these scenes, matched by the
  //! names in others.
  virtual void setScenePlacement(const QByteArray&);

  virtual void forEachControl(
      smallfun::function<void(Process::ControlInlet&, const ossia::value&)>) const;

  /** Report — and let the caller relocate — every file this process
   * references, for project consolidation. See Process/ExternalFiles.hpp.
   *
   * The default implementation covers file- and folder-valued control ports,
   * so only a process that stores a path outside of a port needs to override
   * it; such an override must still call this base implementation.
   */
  virtual void mapExternalFiles(Process::ExternalFileMap& map);

  //! What an input whose value is an index lets choose now, for those which do
  //! not list it themselves
  virtual std::vector<std::pair<QString, ossia::value>>
  namedValues(const Process::ControlInlet& inlet) const;
  //! For an input that chooses a pattern: the patterns, in order
  virtual std::vector<PatternRef> patternsOf(const Process::ControlInlet& inlet) const;

  /** For a process carrying the ExternalSourceRefreshable flag: whether the
   * source it was copied from holds something else than what the document
   * does. The answer must be cheap -- callers may ask on every repaint -- so
   * implementations cache it rather than looking at the disk each time.
   */
  virtual bool externalSourceOutOfDate() const noexcept;

  /** The command bringing the document's copy back in line with that source.
   * Null when there is nothing to update to.
   */
  virtual score::Command*
  refreshFromExternalSource(const score::DocumentContext& ctx) const;

  /** The command for an address given to one of the ports, when the process
   * takes more from it than the address, such as its range. Null otherwise.
   */
  virtual score::Command* changePortAddress(
      const Process::Port& port,
      const Device::FullAddressAccessorSettings& address) const;

  void externalSourceOutOfDateChanged(bool v)
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, externalSourceOutOfDateChanged, v)

  // Magnetism
  virtual std::optional<Process::MagneticInfo>
  magneticPosition(const QObject* o, const TimeVal t) const noexcept;

  //! Publishes a preset parameter under score:/controls/<name>, so that a state
  //! can snapshot data not held in ports
  bool scriptable() const noexcept { return m_scriptable; }
  void setScriptable(bool b);
  void scriptableChanged(bool b) E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, scriptableChanged, b)
  PROPERTY(
      bool, scriptable W_READ scriptable W_WRITE setScriptable W_NOTIFY scriptableChanged)

  //! Whether the process runs, passes its input or gives nothing. Its own
  //! state: what contains it has its own, which is not reflected here.
  NodeState nodeState() const noexcept { return m_nodeState; }
  void setNodeState(NodeState s);
  void nodeStateChanged(NodeState s)
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, nodeStateChanged, s)
  PROPERTY(
      NodeState,
      nodeState W_READ nodeState W_WRITE setNodeState W_NOTIFY nodeStateChanged)

  //! A muted process does not run: its node is left out of the graph
  //! (ossia::time_process::mute). Alternative takes of a recording are
  //! separate processes of which only one is unmuted.
  bool muted() const noexcept { return m_nodeState == NodeState::Muted; }
  //! Setting one of muted and bypassed clears the other.
  void setMuted(bool b);
  void mutedChanged(bool b) E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, mutedChanged, b)
  PROPERTY(bool, muted W_READ muted W_WRITE setMuted W_NOTIFY mutedChanged)

  //! A bypassed process does not run: what enters it comes out unchanged, see
  //! bypassPorts() (ossia::time_process::bypass).
  bool bypassed() const noexcept { return m_nodeState == NodeState::Bypassed; }
  void setBypassed(bool b);
  void bypassedChanged(bool b) E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, bypassedChanged, b)
  PROPERTY(bool, bypassed W_READ bypassed W_WRITE setBypassed W_NOTIFY bypassedChanged)

  //! Where the input goes through while bypassed: by default from the first
  //! inlet that is not a control to the first outlet, when they are of the same
  //! type. None: the process gives nothing while bypassed.
  virtual std::optional<BypassPorts> bypassPorts() const noexcept;
  //! The other ways through, of other types than the first one: none by default.
  virtual std::vector<BypassPorts> otherBypassPorts() const;

  // Clip duration things
  bool loops() const noexcept { return m_loops; }
  void setLoops(bool b);
  void loopsChanged(bool b) E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, loopsChanged, b)
  PROPERTY(bool, loops W_READ loops W_WRITE setLoops W_NOTIFY loopsChanged)

  TimeVal startOffset() const noexcept { return m_startOffset; }
  void setStartOffset(TimeVal b);
  void startOffsetChanged(TimeVal b)
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, startOffsetChanged, b)
  PROPERTY(
      TimeVal,
      startOffset W_READ startOffset W_WRITE setStartOffset W_NOTIFY startOffsetChanged)

  TimeVal loopDuration() const noexcept { return m_loopDuration; }
  void setLoopDuration(TimeVal b);
  void loopDurationChanged(TimeVal b)
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, loopDurationChanged, b)
  PROPERTY(
      TimeVal, loopDuration W_READ loopDuration W_WRITE setLoopDuration W_NOTIFY
                   loopDurationChanged)

  virtual void setCreatingControls(bool ok);
  bool creatingControls() const noexcept;
  void creatingControlsChanged(bool b)
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, creatingControlsChanged, b)
  PROPERTY(
      bool, creatingControls W_READ creatingControls W_WRITE setCreatingControls W_NOTIFY
                creatingControlsChanged)

  // FIXME ugh
  QWidget* scriptUI{};
  QWidget* externalUI{};

  //! Where this process's script editor / custom UI open, overriding the
  //! user's default when set (see Process::UIPlacementSettings). Kept in the
  //! document; empty means "use the default".
  const QString& scriptEditorPlacement() const noexcept
  {
    return m_scriptEditorPlacement;
  }
  void setScriptEditorPlacement(const QString& p) noexcept
  {
    m_scriptEditorPlacement = p;
  }
  const QString& processUIPlacement() const noexcept { return m_processUIPlacement; }
  void setProcessUIPlacement(const QString& p) noexcept { m_processUIPlacement = p; }

  /// Execution
  bool executing() const noexcept { return m_executing; }
  void setExecuting(bool v);
  void startExecution() E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, startExecution)
  void stopExecution() E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, stopExecution)
  void resetExecution() E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, resetExecution)

  //! Where the playhead is in the process, in [0; 1]: pushed by the parent
  //! interval while it runs, for the items that draw a running position.
  void executionPosition(double arg_1)
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, executionPosition, arg_1)

  void durationChanged(const TimeVal& arg_1)
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, durationChanged, arg_1)

  PROPERTY(double, duration W_READ durationInFlicks W_NOTIFY durationChanged)
  void useParentDurationChanged(bool arg_1)
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, useParentDurationChanged, arg_1)

  void slotHeightChanged(double arg_1)
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, slotHeightChanged, arg_1)
  void prettyNameChanged() E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, prettyNameChanged)

  void inletsChanged() E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, inletsChanged)
  void outletsChanged() E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, outletsChanged)

  void controlAdded(const Id<Process::Port>& arg_1)
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, controlAdded, arg_1)
  void controlRemoved(const Process::Port& arg_1)
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, controlRemoved, arg_1)
  void controlOutletAdded(const Id<Process::Port>& arg_1)
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, controlOutletAdded, arg_1)
  void controlOutletRemoved(const Process::Port& arg_1)
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, controlOutletRemoved, arg_1)

  void benchmark(double arg_1) E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, benchmark, arg_1)
  void externalUIVisible(bool v) const
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, externalUIVisible, v)
  void scriptUIVisible(bool v) const
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, scriptUIVisible, v)

  void flagsChanged() const
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, flagsChanged)

  //! What the running process shares with its views (see Process::Monitor):
  //! set by its executor while it runs, null otherwise.
  const std::shared_ptr<Monitor>& monitor() const noexcept { return m_monitor; }
  void setMonitor(std::shared_ptr<Monitor> m);
  void monitorChanged() const E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, monitorChanged)

protected:
  // Used to scale the process.
  // This should be commutative :
  //   setDurationWithScale(2); setDurationWithScale(3);
  // yields the same result as :
  //   setDurationWithScale(3); setDurationWithScale(2);
  virtual void setDurationAndScale(const TimeVal& newDuration) noexcept;

  // Does nothing if newDuration < currentDuration
  virtual void setDurationAndGrow(const TimeVal& newDuration) noexcept;

  // Does nothing if newDuration > currentDuration
  virtual void setDurationAndShrink(const TimeVal& newDuration) noexcept;

  Process::Inlets m_inlets;
  Process::Outlets m_outlets;

private:
  TimeVal m_duration{};
  double m_slotHeight{}; //! Height in full view
  TimeVal m_startOffset{};
  TimeVal m_loopDuration{};
  QPointF m_position{};
  QSizeF m_size{};
  QSizeF m_foldedSize{};
  QString m_scriptEditorPlacement;
  QString m_processUIPlacement;
  std::shared_ptr<Monitor> m_monitor;
  bool m_loops{};
  bool m_muted{};
  bool m_scriptable{};
  bool m_executing{};
  FoldMode m_foldMode{FoldMode::Auto};
  NodeState m_nodeState{NodeState::On};
};

SCORE_LIB_PROCESS_EXPORT
ProcessModel* parentProcess(QObject* obj) noexcept;
SCORE_LIB_PROCESS_EXPORT
const ProcessModel* parentProcess(const QObject* obj) noexcept;

SCORE_LIB_PROCESS_EXPORT
QString processLocalTreeAddress(const Process::ProcessModel& proc);

//! The name it was given, else that of its plug-in, shader... else its kind.
SCORE_LIB_PROCESS_EXPORT
QString titleOf(const ProcessModel& process);
//! The one that its host shows it by, else its own
SCORE_LIB_PROCESS_EXPORT
QString nameInHost(const ProcessModel& process);
}
DEFAULT_MODEL_METADATA(Process::ProcessModel, "Process")

Q_DECLARE_METATYPE(Id<Process::ProcessModel>)
W_REGISTER_ARGTYPE(Id<Process::ProcessModel>)
W_REGISTER_ARGTYPE(OptionalId<Process::ProcessModel>)

Q_DECLARE_METATYPE(Process::ProcessModel*)
Q_DECLARE_METATYPE(const Process::ProcessModel*)
W_REGISTER_ARGTYPE(Process::FoldMode)
W_REGISTER_ARGTYPE(Process::NodeState)
W_REGISTER_ARGTYPE(Process::ProcessModel*)
W_REGISTER_ARGTYPE(const Process::ProcessModel*)
W_REGISTER_ARGTYPE(QPointer<const Process::ProcessModel>)
W_REGISTER_ARGTYPE(QPointer<Process::ProcessModel>)

Q_DECLARE_METATYPE(std::shared_ptr<Process::Preset>)
W_REGISTER_ARGTYPE(std::shared_ptr<Process::Preset>)
