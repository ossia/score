#pragma once
#include <Process/Dataflow/PictureStack.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/GenericProcessFactory.hpp>
#include <Process/Process.hpp>

#include <Scenario/Application/SplittableProcess.hpp>

#include <Clips/Track/Metadata.hpp>
#include <Clips/Track/TrackClip.hpp>
#include <Dataflow/UserPorts.hpp>

#include <score/model/EntityMap.hpp>

#include <memory>
#include <span>
#include <vector>

namespace Clips
{
struct Edit;
enum class PresetCables;
}
namespace Clips::Track
{
//! Clips placed in time, free to overlap.
class SCORE_PLUGIN_CLIPS_EXPORT Model final
    : public Process::ProcessModel
    , public Process::PictureStack
    , public Scenario::SplittableProcess
{
  SCORE_SERIALIZE_FRIENDS
  PROCESS_METADATA_IMPL(Clips::Track::Model)
  W_OBJECT(Model)

public:
  score::EntityMap<TrackClip> clips;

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

  //! What the clips play goes to the interval, or leaves by the outlet of its kind
  //! if there is one: clips which play something bring it. The inlets are for all
  //! the clips.
  Process::UserPorts* userPorts() noexcept override { return &m_userPorts; }
  [[nodiscard]] const Dataflow::UserPortList& forwardedPorts() const noexcept
  {
    return m_userPorts;
  }

  [[nodiscard]] const score::DocumentContext& context() const noexcept
  {
    return m_context;
  }

  //! By start date, then by layer.
  [[nodiscard]] std::vector<TrackClip*> clipsByDate() const;

  //! What the first clip plays, which is what the track is for: the category
  //! of its process. Empty for a track without clips.
  [[nodiscard]] QString kind() const;

  //! Whether takes are recorded in this track.
  [[nodiscard]] bool armed() const noexcept { return m_armed; }
  void setArmed(bool b);
  void armedChanged(bool b) E_SIGNAL(SCORE_PLUGIN_CLIPS_EXPORT, armedChanged, b)
  PROPERTY(bool, armed W_READ armed W_WRITE setArmed W_NOTIFY armedChanged)

  //! What tells it from the others, for the lane of a launcher whose records
  //! made it. Empty for the other tracks.
  [[nodiscard]] const QString& lane() const noexcept { return m_lane; }
  void setLane(const QString& lane);
  void laneChanged(const QString& lane)
      E_SIGNAL(SCORE_PLUGIN_CLIPS_EXPORT, laneChanged, lane)
  PROPERTY(QString, lane W_READ lane W_WRITE setLane W_NOTIFY laneChanged)

  //! What replaces the clips by those of a preset; those which are the same stay.
  [[nodiscard]] Edit
  presetEdit(const Process::Preset& preset, PresetCables cables = {}) const;

  //! By layer, then the most recent above.
  std::optional<int64_t> pictureRank(const QObject& object) const noexcept override;

  //! After any change of the clips or of where they are.
  void clipsChanged() E_SIGNAL(SCORE_PLUGIN_CLIPS_EXPORT, clipsChanged)
  //! What is drawn of the clips apart from where they are
  void contentsChanged() E_SIGNAL(SCORE_PLUGIN_CLIPS_EXPORT, contentsChanged)

  std::optional<Process::MagneticInfo>
  magneticPosition(const QObject* o, const TimeVal t) const noexcept override;

private:
  void init();
  void on_clipAdded(TrackClip& clip);

  void loadPreset(const Process::Preset& preset) override;
  Process::Preset savePreset() const noexcept override;
  bool presetChangesPorts(const Process::Preset&) const noexcept override
  {
    return false;
  }

  QString prettyName() const noexcept override;
  TimeVal contentDuration() const noexcept override;

  void setDurationAndScale(const TimeVal& newDuration) noexcept override;
  void setDurationAndGrow(const TimeVal& newDuration) noexcept override;
  void setDurationAndShrink(const TimeVal& newDuration) noexcept override;

  Selection selectableChildren() const noexcept override;
  Selection selectedChildren() const noexcept override;
  void setSelection(const Selection& s) const noexcept override;

  void ancestorStartDateChanged() override;
  void ancestorTempoChanged() override;

  //! The inlets, and the outlets for values, come in each clip.
  struct Ports final : Dataflow::ForwardedOutlets
  {
    using ForwardedOutlets::ForwardedOutlets;
    bool canAdd(bool input, Process::PortType type) const noexcept override;
    bool inletsHaveOwnNode() const noexcept override { return true; }
    bool hasOutputs() const noexcept override { return true; }
    const Process::Inlet*
    output(const QObject& inside, Process::PortType type) const noexcept override;
    bool outletsForward() const noexcept override { return true; }
    std::vector<Process::Port*> counterparts(const Process::Port& port) const override;
    std::vector<NewPort> newInletsFor(const QObject& inside) const override;
    std::vector<NewPort> newOutletsFor(const QObject& inside) const override;
    bool canAddFor(
        const QObject& inside, bool input, Process::PortType type) const noexcept override;
    QByteArray saveCounterpart(const Process::Port& port) const override;
    void loadCounterpart(bool input, int position, const QByteArray& data) override;

  private:
    void inserted(Process::Port& port) override;
    void removed(Process::Port& port) override;
    [[nodiscard]] Model& track() const noexcept;
  };
  Ports m_userPorts{*this, m_inlets, m_outlets};
  const score::DocumentContext& m_context;
  QString m_lane;
  bool m_armed{};
};

using ProcessFactory = Process::ProcessFactory_T<Clips::Track::Model>;
}
