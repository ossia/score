#pragma once
#include <Clips/ClipModel.hpp>

#include <score/model/Entity.hpp>

#include <memory>

namespace Clips
{
//! Where a clip is on its track.
struct Placement
{
  TimeVal start{};
  ClipSettings settings;
  //! Clips of a higher layer are drawn, and their images composed, above.
  int32_t layer{};
  bool muted{};

  friend bool operator==(const Placement&, const Placement&) noexcept = default;

  [[nodiscard]] TimeVal end() const noexcept { return start + settings.length; }
};

//! A clip, its place on a track, its name and colour.
class SCORE_PLUGIN_CLIPS_EXPORT TrackClip final : public score::Entity<TrackClip>
{
  W_OBJECT(TrackClip)
  SCORE_SERIALIZE_FRIENDS

public:
  Selectable selection{this};

  TrackClip(
      const Id<TrackClip>& id, TimeVal start, TimeVal contentDuration,
      const score::DocumentContext& ctx, QObject* parent);
  //! With the same content as `source`
  TrackClip(
      const Id<TrackClip>& id, const ClipModel& source,
      const score::ModelMetadata& metadata, const score::DocumentContext& ctx,
      QObject* parent);

  template <IsDeserializer DeserializerVisitor>
  TrackClip(
      DeserializerVisitor&& vis, const score::DocumentContext& ctx, QObject* parent)
      : Entity{vis, parent}
      , m_context{ctx}
  {
    vis.writeTo(*this);
    init();
  }

  ~TrackClip() override;

  [[nodiscard]] ClipModel& clip() const noexcept { return *m_clip; }
  [[nodiscard]] Scenario::IntervalModel& content() const noexcept
  {
    return m_clip->content();
  }

  [[nodiscard]] const TimeVal& start() const noexcept { return m_start; }
  [[nodiscard]] TimeVal end() const noexcept
  {
    return m_start + m_clip->settings().length;
  }
  [[nodiscard]] int32_t layer() const noexcept { return m_layer; }
  [[nodiscard]] bool muted() const noexcept { return m_muted; }

  [[nodiscard]] Placement placement() const noexcept;
  void setPlacement(const Placement& p);

  //! Anything in placement() changed.
  void placementChanged() E_SIGNAL(SCORE_PLUGIN_CLIPS_EXPORT, placementChanged)

private:
  void init();

  const score::DocumentContext& m_context;
  std::unique_ptr<ClipModel> m_clip;
  TimeVal m_start{};
  int32_t m_layer{};
  bool m_muted{};
};
}

DEFAULT_MODEL_METADATA(Clips::TrackClip, "Clip")
TR_TEXT_METADATA(, Clips::TrackClip, PrettyName_k, "Clip")
