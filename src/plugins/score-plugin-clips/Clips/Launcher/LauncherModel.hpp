#pragma once
#include <Process/Dataflow/PictureStack.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/GenericProcessFactory.hpp>
#include <Process/Process.hpp>
#include <Process/Scene/SceneFollow.hpp>
#include <Process/Scene/SceneHolder.hpp>
#include <Process/Scene/TriggerState.hpp>

#include <Clips/Launcher/LanePorts.hpp>
#include <Clips/Launcher/Launch.hpp>
#include <Clips/Launcher/LauncherClip.hpp>
#include <Clips/Launcher/Metadata.hpp>

#include <score/model/EntityMap.hpp>

#include <nano_signal_slot.hpp>

#include <memory>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

namespace Scenario
{
class IntervalModel;
}

namespace Clips
{
struct Edit;
enum class PresetCables;
}
namespace Clips::Launcher
{
//! A row: a scene of the interval, or one that the clips are for and that the
//! interval does not have.
struct Row
{
  Id<Process::Scene> scene;
  QString name;
  score::ColorRef color;
  bool known{};

  friend bool operator==(const Row& a, const Row& b) noexcept
  {
    return a.scene == b.scene && a.name == b.name && a.color == b.color
           && a.known == b.known;
  }
};

//! What a lane plays, as told by the execution. Never saved.
struct LaneStatus
{
  enum Wait : uint8_t
  {
    Nothing,
    Start,
    Stop
  };
  std::optional<Id<LauncherClip>> playing, waiting;
  //! In the pass being played, in the time of the launcher
  TimeVal position{};
  TimeVal length{};
  //! Until what waits happens, if it can be known
  std::optional<TimeVal> wait;
  int32_t passes{};
  Wait waits{Nothing};

  friend bool operator==(const LaneStatus&, const LaneStatus&) noexcept = default;
};

//! What the interface, the scripts and the remotes ask. Same values as
//! ossia::launcher_request
struct Request
{
  enum Kind : uint8_t
  {
    Press,
    Release,
    Start,
    Stop,
    StopLane,
    StopAll
  };
  std::optional<Id<LauncherClip>> clip;
  std::optional<Id<Lane>> lane;
  //! Instead of what the clip says
  std::optional<double> quantization;
  Kind kind{Press};
};

/**
 * @brief Clips in a grid: a lane plays one at a time, a scene starts a row.
 *
 * What a lane plays leaves by the outlets of the lane, and what it hears comes by
 * its inlets: see LanePorts.
 *
 * The rows are the scenes of the closest interval which has some. A cell has at
 * most one clip.
 */
class SCORE_PLUGIN_CLIPS_EXPORT Model final
    : public Process::ProcessModel
    , public Process::PictureStack
    , public Process::SceneContent
{
  SCORE_SERIALIZE_FRIENDS
  PROCESS_METADATA_IMPL(Clips::Launcher::Model)
  W_OBJECT(Model)

public:
  std::unique_ptr<Process::ValueInlet> launch;
  std::unique_ptr<Process::MidiInlet> notes;
  score::EntityMap<LauncherClip> clips;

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

  Process::UserPorts* userPorts() noexcept override { return &m_portsOfLanes; }
  [[nodiscard]] LanePorts& lanePorts() noexcept { return m_portsOfLanes; }
  [[nodiscard]] const LanePorts& lanePorts() const noexcept
  {
    return m_portsOfLanes;
  }

  [[nodiscard]] const score::DocumentContext& context() const noexcept
  {
    return m_context;
  }

  [[nodiscard]] const std::vector<Lane>& lanes() const noexcept { return m_lanes; }
  [[nodiscard]] const Lane* lane(const Id<Lane>& id) const noexcept;
  void setLanes(std::vector<Lane> lanes);

  //! The MIDI note which launches the scene of the first row; the next ones
  //! launch the next rows.
  [[nodiscard]] int firstNote() const noexcept { return m_firstNote; }
  void setFirstNote(int note) noexcept;
  static constexpr int defaultFirstNote = 36;

  //! Off: the scenes that are launched elsewhere do not touch its clips, and those that
  //! are launched here only start them.
  [[nodiscard]] bool followsScenes() const noexcept { return m_followsScenes; }
  void setFollowsScenes(bool b);
  void followsScenesChanged(bool b)
      E_SIGNAL(SCORE_PLUGIN_CLIPS_EXPORT, followsScenesChanged, b)
  PROPERTY(
      bool, followsScenes W_READ followsScenes W_WRITE setFollowsScenes W_NOTIFY
                followsScenesChanged)

  //! From there on, the scenes that the interval does not have
  static constexpr int32_t firstUnknownScene = Process::SceneSettings::firstUnknown;

  //! In the order of the scenes, then the unknown ones.
  [[nodiscard]] std::vector<Row> rows() const;
  [[nodiscard]] LauncherClip*
  at(const Id<Lane>& lane, const Id<Process::Scene>& scene) const noexcept;

  //! The interval whose scenes are the rows, or where the first scene is to be
  //! added.
  [[nodiscard]] const Scenario::IntervalModel* scenesInterval() const noexcept;
  [[nodiscard]] bool hasScenes() const noexcept;

  //! A launcher which comes from somewhere else (a preset, another document)
  //! gets the scenes which have the same names, once. To be called before
  //! using the scenes of its clips.
  void matchScenes();
  [[nodiscard]] Process::SceneFollow sceneNames() const;
  void setSceneNames(Process::SceneFollow names);

  //! The scenes that the clips and the lanes are for, by their ids
  struct Placement
  {
    Process::SceneFollow names;
    std::vector<std::pair<Id<Lane>, std::vector<Id<Process::Scene>>>> kept;
    std::vector<std::pair<Id<LauncherClip>, Id<Process::Scene>>> clips;
    //! See matchScenes()
    bool matched{true};

    friend bool operator==(const Placement&, const Placement&) noexcept = default;
  };
  [[nodiscard]] Placement placement() const;
  //! As it is: nothing is matched by the names.
  void setPlacement(const Placement& p);

  //! What replaces the lanes and the clips by those of a preset; the clips which
  //! are the same stay.
  [[nodiscard]] Edit
  presetEdit(const Process::Preset& preset, PresetCables cables = {}) const;

  //! While a preset replaces the clips, and in the clipsChanged() that follows:
  //! what plays is replaced by what comes in its cell.
  enum class Recall : uint8_t
  {
    None,
    Ongoing,
    Done
  };
  [[nodiscard]] Recall recall() const noexcept { return m_recall; }
  void setRecall(Recall r) noexcept { m_recall = r; }

  //! The commands that filled this clip are about to be undone, and it goes with them:
  //! what plays of it stays whole until then.
  Nano::Signal<void(const LauncherClip&)> leaving;
  //! It is about to go back to the cell that it had: what it replaced plays on instead.
  Nano::Signal<void(const LauncherClip&)> returning;
  //! While a command is undone or redone: what comes in a cell was already there.
  Nano::Signal<void(bool)> replaying;

  //! By lane, for its outlets as for its clips.
  std::optional<int64_t> pictureRank(const QObject& object) const noexcept override;

  //! After any change of the clips or of the lanes.
  void clipsChanged() E_SIGNAL(SCORE_PLUGIN_CLIPS_EXPORT, clipsChanged)
  //! What is drawn of what the clips play
  void contentsChanged() E_SIGNAL(SCORE_PLUGIN_CLIPS_EXPORT, contentsChanged)

  //! For the execution. To launch and stop, see Clips::Launcher::launch
  void requested(const Request& r) E_SIGNAL(SCORE_PLUGIN_CLIPS_EXPORT, requested, r)

  //! What was asked before the execution started, in order, for it to take.
  using Pending = std::vector<std::variant<Request, Id<Process::Scene>>>;
  void setPending(Request r);
  void setPending(const Id<Process::Scene>& scene);
  [[nodiscard]] Pending takePending() { return std::exchange(m_pending, {}); }
  void forgetPending();
  void on_sceneRequested(const Process::SceneRequest& r);

  [[nodiscard]] LaneStatus status(const Id<Lane>& lane) const noexcept;
  void setStatus(std::vector<std::pair<Id<Lane>, LaneStatus>> s);
  void statusChanged() E_SIGNAL(SCORE_PLUGIN_CLIPS_EXPORT, statusChanged)

  //! What the execution does with the triggers of the clips
  [[nodiscard]] const Process::TriggerStates& triggerStates() const noexcept
  {
    return m_triggers;
  }
  void setTriggerStates(Process::TriggerStates s);
  void triggerStatesChanged()
      E_SIGNAL(SCORE_PLUGIN_CLIPS_EXPORT, triggerStatesChanged)

  //! Whether what is launched is written down, to be put in tracks after.
  [[nodiscard]] bool recording() const noexcept { return m_recording; }
  void setRecording(bool b);
  //! The tracks go next to the launcher in its interval: a launcher in another
  //! process has none, and does not record.
  [[nodiscard]] bool canRecord() const noexcept;
  void recordingChanged(bool b)
      E_SIGNAL(SCORE_PLUGIN_CLIPS_EXPORT, recordingChanged, b)
  //! After a recording, once it is written in tracks. `lost` is how many
  //! launches it lacks.
  void recorded(int lost) E_SIGNAL(SCORE_PLUGIN_CLIPS_EXPORT, recorded, lost)

  //! The scene that is selected in a view: the inspector is about it. Not in the
  //! document.
  [[nodiscard]] const std::optional<Id<Process::Scene>>& shownScene() const noexcept
  {
    return m_shownScene;
  }
  void setShownScene(std::optional<Id<Process::Scene>> scene) const
  {
    m_shownScene = std::move(scene);
  }

  [[nodiscard]] bool executing() const noexcept { return m_executing; }
  void setExecuting(bool b);
  void executingChanged(bool b)
      E_SIGNAL(SCORE_PLUGIN_CLIPS_EXPORT, executingChanged, b)

private:
  void init();
  void on_clipAdded(LauncherClip& clip);

  void loadPreset(const Process::Preset& preset) override;
  Process::Preset savePreset() const noexcept override;
  bool presetChangesPorts(const Process::Preset&) const noexcept override
  {
    return false;
  }

  QString prettyName() const noexcept override;

  void setDurationAndScale(const TimeVal& newDuration) noexcept override;
  void setDurationAndGrow(const TimeVal& newDuration) noexcept override;
  void setDurationAndShrink(const TimeVal& newDuration) noexcept override;

  Selection selectableChildren() const noexcept override;
  Selection selectedChildren() const noexcept override;
  void setSelection(const Selection& s) const noexcept override;

  void ancestorStartDateChanged() override;
  void ancestorTempoChanged() override;

  QByteArray scenePlacement() const override;
  void setScenePlacement(const QByteArray&) override;
  score::Command* copyScene(
      const Id<Process::Scene>& from, const Id<Process::Scene>& to) const override;
  void saveScene(JSONReader& r, const Id<Process::Scene>& scene) const override;
  score::Command*
  loadScene(const rapidjson::Value& saved, const Id<Process::Scene>& to) const override;
  score::Command* clearScene(const Id<Process::Scene>& scene) const override;
  score::Command* changeLevel(const Process::SceneLevelChange& change) const override;

  [[nodiscard]] QString unknownName(const Id<Process::Scene>& id) const;

  const score::DocumentContext& m_context;
  LanePorts m_portsOfLanes{*this, m_inlets, m_outlets};
  std::vector<Lane> m_lanes;
  //! The names of the scenes the clips are for, and where these scenes are
  Process::SceneFollow m_names;
  std::vector<std::pair<Id<Lane>, LaneStatus>> m_status;
  Process::TriggerStates m_triggers;
  Pending m_pending;
  int32_t m_firstNote{defaultFirstNote};
  bool m_matched{true};
  bool m_followsScenes{true};
  bool m_recording{};
  bool m_executing{};
  mutable std::optional<Id<Process::Scene>> m_shownScene;
  Recall m_recall{};
};

//! Launches a clip or stops; the document starts to play if it does not.
SCORE_PLUGIN_CLIPS_EXPORT void launch(const Model& launcher, const Request& r);
//! Same for a scene, from the launcher: for all that plays in it, or only for its clips if
//! it does not follow the scenes.
SCORE_PLUGIN_CLIPS_EXPORT void
launchScene(const Model& launcher, const Id<Process::Scene>& scene);
class ProcessFactory final : public Process::ProcessFactory_T<Clips::Launcher::Model>
{
  //! Two lanes, and two scenes if there are none, with the first one on play
  void begin(
      const Process::ProcessModel& proc,
      const std::function<void(score::Command*)>& submit) const override;
};
}
Q_DECLARE_METATYPE(Clips::Launcher::Request)
W_REGISTER_ARGTYPE(Clips::Launcher::Request)
