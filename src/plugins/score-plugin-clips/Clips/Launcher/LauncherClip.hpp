#pragma once
#include <Clips/Launcher/Launch.hpp>
#include <LocalTree/ScriptableReference.hpp>

#include <score/model/Entity.hpp>

#include <memory>

namespace Clips
{
//! A clip in a cell of a launcher, its name and colour, and how it is launched.
class SCORE_PLUGIN_CLIPS_EXPORT LauncherClip final
    : public score::Entity<LauncherClip>
    , public LocalTree::AddressHolder
{
  W_OBJECT(LauncherClip)
  SCORE_SERIALIZE_FRIENDS

public:
  Selectable selection{this};

  LauncherClip(
      const Id<LauncherClip>& id, TimeVal contentDuration,
      const score::DocumentContext& ctx, QObject* parent);
  //! With the same content as `source`
  LauncherClip(
      const Id<LauncherClip>& id, const ClipModel& source,
      const score::ModelMetadata& metadata, const score::DocumentContext& ctx,
      QObject* parent);

  template <IsDeserializer DeserializerVisitor>
  LauncherClip(
      DeserializerVisitor&& vis, const score::DocumentContext& ctx, QObject* parent)
      : Entity{vis, parent}
      , m_context{ctx}
  {
    vis.writeTo(*this);
    init();
  }

  ~LauncherClip() override;

  [[nodiscard]] ClipModel& clip() const noexcept { return *m_clip; }
  [[nodiscard]] Scenario::IntervalModel& content() const noexcept
  {
    return m_clip->content();
  }

  [[nodiscard]] const Id<Lane>& lane() const noexcept { return m_lane; }
  [[nodiscard]] const Id<Process::Scene>& scene() const noexcept { return m_scene; }
  [[nodiscard]] const LaunchSettings& launch() const noexcept { return m_launch; }
  [[nodiscard]] bool muted() const noexcept { return m_muted; }

  [[nodiscard]] CellPlacement placement() const noexcept;
  void setPlacement(const CellPlacement& p);

  //! Anything in placement() changed.
  void placementChanged() E_SIGNAL(SCORE_PLUGIN_CLIPS_EXPORT, placementChanged)

  void forEachAddress(
      const std::function<void(const State::AddressAccessor&)>& f) const override;
  void mapAddresses(const LocalTree::AddressMapping& map) override;
  score::Command* changeAddresses(const LocalTree::AddressMapping& map) const override;
  QString holderName() const override;
  void onAddressesChanged(QObject& receiver, std::function<void()> f) override;
  //! By mapAddresses
  void addressesChanged() E_SIGNAL(SCORE_PLUGIN_CLIPS_EXPORT, addressesChanged)

private:
  void init();

  const score::DocumentContext& m_context;
  std::unique_ptr<ClipModel> m_clip;
  LaunchSettings m_launch;
  Id<Lane> m_lane;
  Id<Process::Scene> m_scene;
  bool m_muted{};
};
}

DEFAULT_MODEL_METADATA(Clips::LauncherClip, "Clip")
TR_TEXT_METADATA(, Clips::LauncherClip, PrettyName_k, "Clip")
