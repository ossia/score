#include "LauncherClip.hpp"

#include <Process/Style/ScenarioStyle.hpp>
#include <Process/TimeValueSerialization.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <Clips/Commands/ClipCommands.hpp>

#include <score/model/EntitySerialization.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>
#include <score/tools/Bind.hpp>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Clips::LauncherClip)

namespace Clips
{
LauncherClip::LauncherClip(
    const Id<LauncherClip>& id, TimeVal contentDuration,
    const score::DocumentContext& ctx, QObject* parent)
    : Entity{id, Metadata<ObjectKey_k, LauncherClip>::get(), parent}
    , m_context{ctx}
    , m_clip{std::make_unique<ClipModel>(Id<ClipModel>{0}, contentDuration, ctx, this)}
{
  metadata().setInstanceName(*this);
  content().metadata().setName(metadata().getName());
  content().setScenes(std::nullopt, true);
  metadata().setColor(content().metadata().getColor());
  init();
}

LauncherClip::LauncherClip(
    const Id<LauncherClip>& id, const ClipModel& source,
    const score::ModelMetadata& meta, const score::DocumentContext& ctx, QObject* parent)
    : Entity{id, Metadata<ObjectKey_k, LauncherClip>::get(), parent}
    , m_context{ctx}
    , m_clip{ClipModel::clone(source, ctx, this)}
{
  metadata().setName(meta.getName());
  metadata().setColor(meta.getColor());
  metadata().setLabel(meta.getLabel());
  metadata().setComment(meta.getComment());
  init();
}

LauncherClip::~LauncherClip() = default;

void LauncherClip::init()
{
  con(*m_clip, &ClipModel::settingsChanged, this, &LauncherClip::placementChanged);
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

CellPlacement LauncherClip::placement() const noexcept
{
  return {
      .lane = m_lane,
      .scene = m_scene,
      .settings = m_clip->settings(),
      .launch = m_launch,
      .muted = m_muted};
}

void LauncherClip::setPlacement(const CellPlacement& p)
{
  CellPlacement n = p;
  n.settings = n.settings.bounded();
  n.launch = n.launch.bounded();
  if(n == placement())
    return;

  m_lane = n.lane;
  m_scene = n.scene;
  m_launch = n.launch;
  m_muted = n.muted;
  {
    const QSignalBlocker b{*m_clip};
    m_clip->setSettings(n.settings);
  }
  m_clip->settingsChanged();
}

void LauncherClip::forEachAddress(
    const std::function<void(const State::AddressAccessor&)>& f) const
{
  LocalTree::forEachAddress(m_launch.trigger.expression, f);
  LocalTree::forEachAddress(m_launch.release.expression, f);
}

void LauncherClip::mapAddresses(const LocalTree::AddressMapping& map)
{
  if(m_launch.trigger.empty() && m_launch.release.empty())
    return;
  auto p = placement();
  bool changed = false;
  LocalTree::mapAddresses(p.launch.trigger.expression, map, changed);
  LocalTree::mapAddresses(p.launch.release.expression, map, changed);
  if(!changed || p.launch == m_launch)
    return;
  setPlacement(p);
  addressesChanged();
}

score::Command*
LauncherClip::changeAddresses(const LocalTree::AddressMapping& map) const
{
  auto p = placement();
  bool changed = false;
  LocalTree::mapAddresses(p.launch.trigger.expression, map, changed);
  LocalTree::mapAddresses(p.launch.release.expression, map, changed);
  if(!changed)
    return nullptr;
  EditBuilder edit{m_context};
  edit.place(*this, p);
  auto res = edit.finish();
  return res.empty() ? nullptr : new Command::SetClipsLaunch{std::move(res)};
}

QString LauncherClip::holderName() const
{
  return tr("Clip %1").arg(metadata().getName());
}

void LauncherClip::onAddressesChanged(QObject& receiver, std::function<void()> f)
{
  con(*this, &LauncherClip::placementChanged, &receiver, std::move(f));
}
}

template <>
void DataStreamReader::read(const Clips::LauncherClip& clip)
{
  m_stream << clip.m_lane << clip.m_scene << clip.m_launch << clip.m_muted;
  readFrom(*clip.m_clip);
  insertDelimiter();
}

template <>
void DataStreamWriter::write(Clips::LauncherClip& clip)
{
  m_stream >> clip.m_lane >> clip.m_scene >> clip.m_launch >> clip.m_muted;
  clip.m_clip = std::make_unique<Clips::ClipModel>(*this, clip.m_context, &clip);
  checkDelimiter();
}

template <>
void JSONReader::read(const Clips::LauncherClip& clip)
{
  obj["Lane"] = clip.m_lane;
  obj["Scene"] = clip.m_scene;
  if(clip.m_launch != Clips::LaunchSettings{})
    obj["Launch"] = clip.m_launch;
  if(clip.m_muted)
    obj["Muted"] = clip.m_muted;
  obj["Clip"] = *clip.m_clip;
}

template <>
void JSONWriter::write(Clips::LauncherClip& clip)
{
  // Not in a clip that comes from a track
  if(auto v = obj.tryGet("Lane"))
    clip.m_lane <<= *v;
  if(auto v = obj.tryGet("Scene"))
    clip.m_scene <<= *v;
  if(auto v = obj.tryGet("Launch"))
    clip.m_launch <<= *v;
  if(auto v = obj.tryGet("Muted"))
    clip.m_muted = v->toBool();
  JSONObject::Deserializer content{obj["Clip"]};
  clip.m_clip = std::make_unique<Clips::ClipModel>(content, clip.m_context, &clip);

  // Before intervals said which scenes they play
  const auto& interval = obj["Clip"].obj["Constraint"];
  if(!interval.HasMember("OwnScenes") && !interval.HasMember("Scenes"))
    clip.content().setScenes(std::nullopt, true);
}
