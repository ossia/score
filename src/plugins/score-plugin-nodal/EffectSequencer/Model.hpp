#pragma once
#include <Process/Dataflow/PictureStack.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/GenericProcessFactory.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessHost.hpp>
#include <Process/ProcessMetadata.hpp>
#include <Process/Scene/SceneHolder.hpp>
#include <Process/StepGrid/ShownPattern.hpp>

#include <Scenario/Document/Interval/NodeDiagram.hpp>

#include <EffectSequencer/Lane.hpp>
#include <EffectSequencer/LaneSeam.hpp>
#include <Nodal/GraphName.hpp>
#include <Nodal/Propagation.hpp>

#include <nano_observer.hpp>

#include <score_plugin_nodal_export.h>

#include <array>
#include <verdigris>

namespace Nodal
{
class Model;
}

namespace EffectSequencer
{
class Model;
}

PROCESS_METADATA(
    SCORE_PLUGIN_NODAL_EXPORT, EffectSequencer::Model,
    "9d3e5b1c-7a42-4c0f-8e6b-2f1a6c94d7e5", "EffectSequencer", "Effect sequencer",
    Process::ProcessCategory::Structure, "Structure",
    "Step sequencer for effects and synths: each lane plays one, on its steps",
    "ossia score", {},
    // Any: they come with its lanes and its cables
    {}, {}, QUrl(""),
    Process::ProcessFlags::SupportsLasting | Process::ProcessFlags::PutInNewSlot)

namespace EffectSequencer
{
/**
 * @brief A step sequencer whose lanes are effects.
 *
 * The patterns only say when each lane is on; with every step off, the output
 * is the input. What a lane does with each type of port is what is cabled in it,
 * see LaneSignals, and the sequencer has the ports that its lanes need.
 */
class SCORE_PLUGIN_NODAL_EXPORT Model final
    : public Process::ProcessModel
    , public Process::ProcessHost
    , public Process::PictureStack
    , public Scenario::CellGridSource
    , public Process::PatternHolder
    , public Process::SceneContent
    , public Nano::Observer
{
  SCORE_SERIALIZE_FRIENDS
  W_OBJECT(Model)

public:
  PROCESS_METADATA_IMPL(Model)
  static constexpr int maxPatterns = Process::StepGridInlets::maxPatterns;
  static constexpr int maxLanes = Pattern::maxLanes;

  Model(
      const TimeVal& duration, const Id<Process::ProcessModel>& id,
      const score::DocumentContext& ctx, QObject* parent);
  template <typename Impl>
  Model(Impl& vis, const score::DocumentContext& ctx, QObject* parent)
      : Process::ProcessModel{vis, parent}
      , m_context{ctx}
  {
    vis.writeTo(*this);
    init();
  }
  ~Model() override;

  /**
   * What the signals come in and go out of, by the place of their type in
   * NoteRack::outputTypes. They are always there, with the same id; inlets() and
   * outlets() have those that a lane or something outside uses. Null for a type
   * that the application does not have.
   */
  //! @{
  std::array<std::unique_ptr<Process::Inlet>, signalCount> signalIn;
  std::array<std::unique_ptr<Process::Outlet>, signalCount> signalOut;
  static Id<Process::Port> signalId(Process::PortType type) noexcept;
  Process::Inlet* inlet(Process::PortType type) const noexcept;
  Process::Outlet* outlet(Process::PortType type) const noexcept;
  bool hasInlet(Process::PortType type) const noexcept;
  bool hasOutlet(Process::PortType type) const noexcept;
  //! @}

  std::unique_ptr<Process::ControlInlet> patternSelect;
  std::unique_ptr<Process::ControlInlet> quantization;
  std::unique_ptr<Process::ControlInlet> fill;
  std::unique_ptr<Process::ControlInlet> density;
  std::unique_ptr<Process::ControlInlet> velocity;
  std::unique_ptr<Process::ControlInlet> swing;
  std::unique_ptr<Process::ControlInlet> ratchet;
  std::unique_ptr<Process::ControlInlet> pace;
  std::unique_ptr<Process::ControlInlet> repeatTime;
  //! 0 - 1: how much of what comes in is heard while no lane is on.
  std::unique_ptr<Process::ControlInlet> inputLevel;

  score::EntityMap<Process::ProcessModel, true> nodes;

  Process::ProcessHost* asHost() noexcept override { return this; }
  score::EntityMap<Process::ProcessModel, true>& childProcesses() noexcept override
  {
    return nodes;
  }
  Process::ProcessModel& hostProcess() noexcept override { return *this; }
  score::Command* forgetChild(const Process::ProcessModel&) const override;
  bool mixesGraphs() const noexcept override { return true; }
  //! As the lanes, whenever their graphs were made.
  std::optional<int64_t> pictureRank(const QObject& object) const noexcept override;

  Scenario::CellGrid cellGrid() const override;
  void onCellGridChanged(QObject& context, std::function<void()> f) const override;

  const std::vector<Lane>& lanes() const noexcept { return m_lanes; }
  const std::vector<Pattern>& patterns() const noexcept { return m_patterns; }
  //! The shown one; there always is one.
  const Pattern& pattern() const noexcept { return m_patterns[shownPattern()]; }
  void setLanes(std::vector<Lane> l);
  //! The last `grown` ones are not kept once the selection comes back.
  void setPatterns(std::vector<Pattern> p, int grown = 0);
  //! How many of the last patterns were made by selecting past the end and not
  //! edited since.
  int grownPatterns() const noexcept { return m_grown; }
  //! Null when there is none of this id.
  const Lane* lane(int32_t id) const noexcept;
  //! The process of a lane; null when it is not there.
  Process::ProcessModel* graph(const Lane& l) const noexcept;
  LaneSignals signalsOf(const Lane& l) const noexcept;
  //! The same, by index, as signalsChanged() last said.
  LaneSignals signals(int lane) const noexcept;
  //! Those that the lanes use, in or out.
  LaneSignals signalsUsed() const noexcept;
  //! The one it was given, else that of the first effect in it.
  QString laneName(const Lane& l) const;
  QString childName(const Process::ProcessModel& graph) const override;
  bool showChild(const Process::ProcessModel& graph) const override;
  const Process::ProcessModel* shownChild() const noexcept override;
  //! An id no lane nor pattern uses.
  int32_t newLaneId() const noexcept;

  int currentPattern() const noexcept override { return m_currentPattern; }
  const Process::ControlInlet& patternInlet() const noexcept override
  {
    return *patternSelect;
  }
  bool isPatternEmpty(int index) const noexcept override;
  score::Command* makeEdit(const Process::PatternsEdit& edit) const override;
  //! The copies are made with the scenes: see Process::editPatterns
  score::Command*
  copyScene(const Id<Process::Scene>&, const Id<Process::Scene>&) const override
  {
    return nullptr;
  }
  void saveScene(JSONReader& r, const Id<Process::Scene>& scene) const override;
  score::Command* loadScene(
      const rapidjson::Value& saved, const Id<Process::Scene>& to) const override;
  void setCurrentPattern(int n);
  int shownPattern() const noexcept override
  {
    return m_shown.index(int(m_patterns.size()));
  }
  void showPattern(int n) override;
  void showAddedPattern(int n) override;
  void showPatternOnceGone(int n) override;
  //! Shows it and has it played, the document keeps what it selects.
  void askPattern(int n);
  const Process::ShownPattern& shown() const noexcept { return m_shown; }
  Routing routing() const noexcept { return m_routing; }
  void setRouting(Routing r);
  //! What inputLevel goes back to from 0. Not in the document.
  float lastInputLevel() const noexcept { return m_lastInputLevel; }
  void setLastInputLevel(float v) const noexcept { m_lastInputLevel = v; }

  //! What plays, for the grid to show.
  struct Playing
  {
    int pattern{-1};
    //! The one that waits for its quantization point.
    int pending{-1};
    struct LaneState
    {
      //! Steps since the pattern started, -1 before the first.
      int64_t step{-1};
      bool on{};
      bool operator==(const LaneState&) const noexcept = default;
    };
    //! As the lanes.
    std::vector<LaneState> lanes;
    bool operator==(const Playing&) const noexcept = default;
  };
  const Playing& playing() const noexcept { return m_playing; }

  //! The lane last selected in a view, where the next one starts. Not in the
  //! document.
  int32_t shownLane() const noexcept { return m_shownLane; }
  void setShownLane(int32_t id) const
  {
    if(std::exchange(m_shownLane, id) != id)
      shownLaneChanged(id);
  }
  mutable Nano::Signal<void(int32_t)> shownLaneChanged;
  void setPlaying(Playing p);

  std::vector<std::pair<QString, ossia::value>>
  namedValues(const Process::ControlInlet& inlet) const override;
  std::vector<Process::PatternRef>
  patternsOf(const Process::ControlInlet& inlet) const override;
  void loadPreset(const Process::Preset& preset) override;
  Process::Preset savePreset() const noexcept override;
  bool presetChangesPorts(const Process::Preset& preset) const noexcept override;
  std::optional<Process::BypassPorts> bypassPorts() const noexcept override;
  std::vector<Process::BypassPorts> otherBypassPorts() const override;

  //! What some lane hears or gives.
  void signalsChanged() E_SIGNAL(SCORE_PLUGIN_NODAL_EXPORT, signalsChanged)
  void lanesChanged() E_SIGNAL(SCORE_PLUGIN_NODAL_EXPORT, lanesChanged)
  void patternsChanged() E_SIGNAL(SCORE_PLUGIN_NODAL_EXPORT, patternsChanged)
  void patternAsked(int n) E_SIGNAL(SCORE_PLUGIN_NODAL_EXPORT, patternAsked, n);
  void currentPatternChanged(int n)
      E_SIGNAL(SCORE_PLUGIN_NODAL_EXPORT, currentPatternChanged, n)
  void shownPatternChanged(int n)
      E_SIGNAL(SCORE_PLUGIN_NODAL_EXPORT, shownPatternChanged, n)
  void routingChanged(EffectSequencer::Routing r)
      E_SIGNAL(SCORE_PLUGIN_NODAL_EXPORT, routingChanged, r)
  //! Where it is on the bars of its parents may have changed.
  void timeGridChanged() E_SIGNAL(SCORE_PLUGIN_NODAL_EXPORT, timeGridChanged)
  void playingChanged() E_SIGNAL(SCORE_PLUGIN_NODAL_EXPORT, playingChanged)

  PROPERTY(
      int, currentPattern READ currentPattern WRITE setCurrentPattern NOTIFY
               currentPatternChanged)
  PROPERTY(
      EffectSequencer::Routing,
      routing READ routing WRITE setRouting NOTIFY routingChanged)

private:
  void selectPattern(int n, bool asked);
  //! Once the ports are there.
  void init();
  void makeSignalPorts();
  void watch(Process::Port& port);
  void watch(Process::ProcessModel& child);
  void lanesRenamed(const std::vector<Lane>& before);
  void graphRenamed(const Process::ProcessModel& graph);
  void childAdded(Process::ProcessModel& child);
  void childRemoved(const Process::ProcessModel& child);
  std::vector<LaneSignals> allSignals() const;
  void updateSignals();
  void updatePorts() override { updateSignals(); }
  const Process::Port*
  portOnDemand(Process::PortType type, bool input) const noexcept override;
  //! Whether something outside of the sequencer needs this port.
  static bool usedOutside(const Process::Port& port) noexcept;
  void listPorts();
  std::vector<Process::ControlInlet*> controls() const;
  Process::Inlets listedInlets() const;
  Process::Outlets listedOutlets() const;
  void takePorts(Process::Inlets in, Process::Outlets out);

  void sanitize();
  void write(DataStreamReader& s) const;
  void read(DataStreamWriter& s);
  void write(JSONReader& s) const;
  void read(JSONWriter& s);
  void writeContent(JSONReader& s) const;
  void readContent(const rapidjson::Value& v);

  void setDurationAndScale(const TimeVal& newDuration) noexcept override;
  void setDurationAndGrow(const TimeVal& newDuration) noexcept override;
  void setDurationAndShrink(const TimeVal& newDuration) noexcept override;
  void ancestorStartDateChanged() override;
  void ancestorTempoChanged() override;

  const score::DocumentContext& m_context;
  std::vector<Lane> m_lanes;
  std::vector<Pattern> m_patterns;
  //! As the lanes.
  std::vector<LaneSignals> m_signals;
  //! Of the graphs of the lanes.
  std::vector<std::unique_ptr<Nodal::PropagationWatch>> m_propagation;
  Nodal::GraphNames m_names;
  bool m_naming{};
  Playing m_playing;
  mutable int32_t m_shownLane{};
  Process::ShownPattern m_shown{[this](int n) { shownPatternChanged(n); }};
  int m_currentPattern{};
  int m_grown{};
  Routing m_routing{Routing::Series};
  mutable float m_lastInputLevel{1.f};
  //! One bit for each of signalIn and signalOut
  uint8_t m_listedIn{};
  uint8_t m_listedOut{};
};

class ProcessFactory final : public Process::ProcessFactory_T<Model>
{
  void begin(
      const Process::ProcessModel& proc,
      const std::function<void(score::Command*)>& submit) const override;
};

//! A pattern for the clipboard, with the lanes that its steps are of
SCORE_PLUGIN_NODAL_EXPORT
void savePattern(JSONReader& r, const Model& from, const Pattern& pattern);
//! In another sequencer, its steps are those of the lanes at the same places.
SCORE_PLUGIN_NODAL_EXPORT
std::optional<Pattern> loadPattern(const rapidjson::Value& saved, const Model& to);

//! The sequencer that a graph is a lane of, or null
SCORE_PLUGIN_NODAL_EXPORT
const Model* sequencerOf(const Nodal::Model& graph) noexcept;
}
Q_DECLARE_METATYPE(EffectSequencer::Routing)
W_REGISTER_ARGTYPE(EffectSequencer::Routing)
