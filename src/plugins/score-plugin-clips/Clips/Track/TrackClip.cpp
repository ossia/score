#include "TrackClip.hpp"

#include <Process/Style/ScenarioStyle.hpp>
#include <Process/TimeValueSerialization.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <score/model/EntitySerialization.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>
#include <score/tools/Bind.hpp>

#include <algorithm>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Clips::TrackClip)

namespace Clips
{
TrackClip::TrackClip(
    const Id<TrackClip>& id, TimeVal start, TimeVal contentDuration,
    const score::DocumentContext& ctx, QObject* parent)
    : Entity{id, Metadata<ObjectKey_k, TrackClip>::get(), parent}
    , m_context{ctx}
    , m_clip{std::make_unique<ClipModel>(Id<ClipModel>{0}, contentDuration, ctx, this)}
    , m_start{std::max(start, TimeVal::zero())}
{
  metadata().setInstanceName(*this);
  content().metadata().setName(metadata().getName());
  metadata().setColor(content().metadata().getColor());
  init();
}

TrackClip::TrackClip(
    const Id<TrackClip>& id, const ClipModel& source, const score::ModelMetadata& meta,
    const score::DocumentContext& ctx, QObject* parent)
    : Entity{id, Metadata<ObjectKey_k, TrackClip>::get(), parent}
    , m_context{ctx}
    , m_clip{ClipModel::clone(source, ctx, this)}
{
  metadata().setName(meta.getName());
  metadata().setColor(meta.getColor());
  metadata().setLabel(meta.getLabel());
  metadata().setComment(meta.getComment());
  init();
}

TrackClip::~TrackClip() = default;

void TrackClip::init()
{
  con(*m_clip, &ClipModel::settingsChanged, this, &TrackClip::placementChanged);
  // What the clip plays has its name when it is shown alone.
  auto& shown = content().metadata();
  con(metadata(), &score::ModelMetadata::NameChanged, &shown,
      &score::ModelMetadata::setName);
  con(metadata(), &score::ModelMetadata::ColorChanged, &shown,
      &score::ModelMetadata::setColor);
  con(metadata(), &score::ModelMetadata::CommentChanged, &shown,
      &score::ModelMetadata::setComment);
  // And its inspector changes those of what it plays.
  con(shown, &score::ModelMetadata::NameChanged, &metadata(),
      &score::ModelMetadata::setName);
  con(shown, &score::ModelMetadata::ColorChanged, &metadata(),
      &score::ModelMetadata::setColor);
  con(shown, &score::ModelMetadata::CommentChanged, &metadata(),
      &score::ModelMetadata::setComment);
}

Placement TrackClip::placement() const noexcept
{
  return {
      .start = m_start,
      .settings = m_clip->settings(),
      .layer = m_layer,
      .muted = m_muted};
}

void TrackClip::setPlacement(const Placement& p)
{
  Placement n = p;
  n.start = std::max(n.start, TimeVal::zero());
  n.settings = n.settings.bounded();
  if(n == placement())
    return;

  const bool moved = n.start != m_start;
  m_start = n.start;
  m_layer = n.layer;
  m_muted = n.muted;
  {
    const QSignalBlocker b{*m_clip};
    m_clip->setSettings(n.settings);
  }
  if(moved)
    content().ancestorStartDateChanged();
  m_clip->settingsChanged();
}
}

template <>
void DataStreamReader::read(const Clips::TrackClip& clip)
{
  m_stream << clip.m_start << clip.m_layer << clip.m_muted;
  readFrom(*clip.m_clip);
  insertDelimiter();
}

template <>
void DataStreamWriter::write(Clips::TrackClip& clip)
{
  m_stream >> clip.m_start >> clip.m_layer >> clip.m_muted;
  clip.m_clip = std::make_unique<Clips::ClipModel>(*this, clip.m_context, &clip);
  checkDelimiter();
}

template <>
void JSONReader::read(const Clips::TrackClip& clip)
{
  obj["Start"] = clip.m_start;
  if(clip.m_layer != 0)
    obj["Layer"] = clip.m_layer;
  if(clip.m_muted)
    obj["Muted"] = clip.m_muted;
  obj["Clip"] = *clip.m_clip;
}

template <>
void JSONWriter::write(Clips::TrackClip& clip)
{
  // Not in a clip that comes from a launcher
  if(auto v = obj.tryGet("Start"))
    clip.m_start <<= *v;
  if(auto v = obj.tryGet("Layer"))
    clip.m_layer = v->toInt();
  if(auto v = obj.tryGet("Muted"))
    clip.m_muted = v->toBool();
  JSONObject::Deserializer content{obj["Clip"]};
  clip.m_clip = std::make_unique<Clips::ClipModel>(content, clip.m_context, &clip);
}
