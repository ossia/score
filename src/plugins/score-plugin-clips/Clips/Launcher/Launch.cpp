#include "Launch.hpp"

#include <Process/Style/ScenarioStyle.hpp>
#include <Process/Style/Volume.hpp>

#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <score/widgets/QuantificationWidget.hpp>

#include <ossia/detail/flicks.hpp>
#include <ossia/math/safe_math.hpp>

#include <QObject>

#include <algorithm>

SCORE_SERALIZE_DATASTREAM_DEFINE(Clips::LaunchSettings)
SCORE_SERALIZE_DATASTREAM_DEFINE(Clips::Lane)

namespace Clips
{
LaunchSettings LaunchSettings::bounded() const noexcept
{
  LaunchSettings s = *this;
  if(s.quantization)
    s.quantization = ossia::safe_isfinite(*s.quantization)
                         ? std::clamp(*s.quantization, 0., 64.)
                         : 0.;
  if(s.lateTolerance)
    s.lateTolerance = std::clamp(
        *s.lateTolerance, std::chrono::milliseconds{0}, std::chrono::milliseconds{10000});
  s.follow.chance
      = ossia::safe_isfinite(s.follow.chance) ? std::clamp(s.follow.chance, 0., 1.) : 1.;
  s.follow.loops = std::max(s.follow.loops, 1);
  if(s.follow.kind != FollowKind::Clip)
    s.follow.clip.reset();
  return s;
}

std::vector<std::pair<QString, double>> quantizations()
{
  auto res = score::QuantificationWidget::choices();
  std::erase_if(res, [](const auto& choice) { return choice.second < 0.; });
  for(auto& [name, rate] : res)
    name = name.trimmed();
  return res;
}

QString beats(TimeVal t)
{
  return QString::number(double(t.impl) / ossia::quarter_duration<double>, 'f', 1);
}

QStringList launchModes()
{
  return {
      QObject::tr("Trigger"), QObject::tr("Toggle"), QObject::tr("Gate"),
      QObject::tr("Retrigger")};
}

QString launchModeHelp(LaunchMode mode)
{
  switch(mode)
  {
    case LaunchMode::Trigger:
      return QObject::tr("Trigger\nStarts the clip. Pressed while the clip plays, it "
                         "does nothing: the clip goes on.");
    case LaunchMode::Toggle:
      return QObject::tr("Toggle\nStarts the clip. Pressed while the clip plays, it "
                         "stops it.");
    case LaunchMode::Gate:
      return QObject::tr("Gate\nPlays the clip as long as it is held.");
    case LaunchMode::Retrigger:
      return QObject::tr("Retrigger\nStarts the clip. Pressed while the clip plays, it "
                         "starts it again from the beginning.");
  }
  return {};
}

std::vector<std::pair<QString, FollowKind>> followKinds()
{
  return {
      {QObject::tr("Nothing"), FollowKind::None},
      {QObject::tr("Stop"), FollowKind::Stop},
      {QObject::tr("The next clip"), FollowKind::Next},
      {QObject::tr("The previous clip"), FollowKind::Previous},
      {QObject::tr("The first clip"), FollowKind::First},
      {QObject::tr("The last clip"), FollowKind::Last},
      {QObject::tr("Another clip"), FollowKind::Random},
      {QObject::tr("A given clip"), FollowKind::Clip}};
}
}

template <>
void DataStreamReader::read(const Clips::LaunchSettings& s)
{
  m_stream << s.quantization << s.lateTolerance.has_value()
           << qint64(s.lateTolerance ? s.lateTolerance->count() : 0) << s.follow.clip
           << s.follow.chance << s.follow.loops << (int32_t)s.follow.kind
           << (int32_t)s.mode << s.trigger.expression << s.release.expression
           << s.atClipEnd << s.legato;
}

template <>
void DataStreamWriter::write(Clips::LaunchSettings& s)
{
  bool tolerates{};
  qint64 late{};
  int32_t kind{}, mode{};
  m_stream >> s.quantization >> tolerates >> late >> s.follow.clip >> s.follow.chance
      >> s.follow.loops >> kind >> mode >> s.trigger.expression >> s.release.expression
      >> s.atClipEnd >> s.legato;
  s.lateTolerance.reset();
  if(tolerates)
    s.lateTolerance.emplace(late);
  s.follow.kind = Clips::FollowKind{kind};
  s.mode = Clips::LaunchMode{mode};
}

template <>
void JSONReader::read(const Clips::LaunchSettings& s)
{
  stream.StartObject();
  if(s.quantization)
    obj["Quantization"] = *s.quantization;
  if(s.lateTolerance)
    obj["LateTolerance"] = int64_t(s.lateTolerance->count());
  if(s.atClipEnd)
    obj["AtClipEnd"] = s.atClipEnd;
  if(s.legato)
    obj["Legato"] = s.legato;
  if(s.mode != Clips::default_launch_mode)
    obj["Mode"] = (int)s.mode;
  if(!s.trigger.empty())
  {
    obj["Trigger"] = s.trigger.expression.toString();
    State::saveAnchors(*this, "TriggerAnchors", s.trigger.expression);
  }
  if(!s.release.empty())
  {
    obj["Release"] = s.release.expression.toString();
    State::saveAnchors(*this, "ReleaseAnchors", s.release.expression);
  }
  if(const auto& f = s.follow; f.kind != Clips::FollowKind::None)
  {
    obj["Follow"] = (int)f.kind;
    obj["FollowLoops"] = f.loops;
    obj["FollowChance"] = f.chance;
    if(f.clip)
      obj["FollowClip"] = f.clip->val();
  }
  stream.EndObject();
}

template <>
void JSONWriter::write(Clips::LaunchSettings& s)
{
  if(auto v = obj.tryGet("Quantization"))
    s.quantization = v->toDouble();
  if(auto v = obj.tryGet("LateTolerance"))
    s.lateTolerance.emplace(v->toInt());
  if(auto v = obj.tryGet("AtClipEnd"))
    s.atClipEnd = v->toBool();
  if(auto v = obj.tryGet("Legato"))
    s.legato = v->toBool();
  if(auto v = obj.tryGet("Mode"))
    if(const int m = v->toInt(); m >= 0 && m <= (int)Clips::LaunchMode::Retrigger)
      s.mode = Clips::LaunchMode{m};
  if(auto v = obj.tryGet("Trigger"))
    if(auto expr = State::parseExpression(v->toString()))
    {
      s.trigger.expression = *std::move(expr);
      State::loadAnchors(*this, "TriggerAnchors", s.trigger.expression);
    }
  if(auto v = obj.tryGet("Release"))
    if(auto expr = State::parseExpression(v->toString()))
    {
      s.release.expression = *std::move(expr);
      State::loadAnchors(*this, "ReleaseAnchors", s.release.expression);
    }
  if(auto v = obj.tryGet("Follow"))
    if(const int k = v->toInt(); k >= 0 && k <= (int)Clips::FollowKind::Clip)
      s.follow.kind = Clips::FollowKind{k};
  if(auto v = obj.tryGet("FollowLoops"))
    s.follow.loops = v->toInt();
  if(auto v = obj.tryGet("FollowChance"))
    s.follow.chance = v->toDouble();
  if(auto v = obj.tryGet("FollowClip"))
    s.follow.clip = Id<Clips::LauncherClip>{v->toInt()};
  s = s.bounded();
}

template <>
void DataStreamReader::read(const Clips::Lane& l)
{
  m_stream << l.id << l.name << l.color << l.gain << l.kept << l.track
           << l.ignoresScenes;
}

template <>
void DataStreamWriter::write(Clips::Lane& l)
{
  m_stream >> l.id >> l.name >> l.color >> l.gain >> l.kept >> l.track
      >> l.ignoresScenes;
}

template <>
void JSONReader::read(const Clips::Lane& l)
{
  stream.StartObject();
  obj[strings.id] = l.id;
  obj[strings.Name] = l.name;
  obj[strings.Color] = l.color.name();
  if(l.gain != 1.)
    obj["Gain"] = l.gain;
  if(!l.kept.empty())
    obj["Kept"] = l.kept;
  if(!l.track.isEmpty())
    obj["Track"] = l.track;
  if(l.ignoresScenes)
    obj["IgnoresScenes"] = l.ignoresScenes;
  stream.EndObject();
}

template <>
void JSONWriter::write(Clips::Lane& l)
{
  l.id <<= obj[strings.id];
  l.name = obj[strings.Name].toString();
  if(auto v = obj.tryGet(strings.Color))
    if(auto ref = score::ColorRef::ColorFromString(v->toString()))
      l.color = *ref;
  if(auto v = obj.tryGet("Gain"))
    l.gain = Process::boundedVolume(v->toDouble());
  if(auto v = obj.tryGet("Kept"))
    l.kept <<= *v;
  if(auto v = obj.tryGet("Track"))
    l.track = v->toString();
  if(auto v = obj.tryGet("IgnoresScenes"))
    l.ignoresScenes = v->toBool();
}
