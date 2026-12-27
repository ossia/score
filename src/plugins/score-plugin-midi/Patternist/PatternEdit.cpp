#include "PatternEdit.hpp"

#include <score/serialization/JSONParseFlags.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/math.hpp>

#include <QCoreApplication>
#include <QMimeData>

#include <algorithm>
#include <cmath>
#include <ranges>

namespace Patternist
{
static constexpr auto patternMimeType = "application/x-score-patternist-pattern";

Note toggledNote(Note current) noexcept
{
  return current == Note::Rest ? Note::Note : Note::Rest;
}

bool setStep(Pattern& p, int lane, int step, Note n) noexcept
{
  if(!ossia::valid_index(lane, p.lanes))
    return false;
  auto& steps = p.lanes[lane].pattern;
  if(!ossia::valid_index(step, steps) || steps[step] == n)
    return false;
  steps[step] = n;
  return true;
}

void clear(Pattern& p) noexcept
{
  for(Lane& lane : p.lanes)
    std::fill(lane.pattern.begin(), lane.pattern.end(), Note::Rest);
}

void rotate(Pattern& p, int steps) noexcept
{
  normalize(p);
  for(Lane& lane : p.lanes)
  {
    const int len = std::min<int>(laneLength(p, lane), lane.pattern.size());
    if(len <= 0)
      continue;
    const int r = ((steps % len) + len) % len;
    std::rotate(
        lane.pattern.begin(), lane.pattern.begin() + (len - r) % len,
        lane.pattern.begin() + len);
    std::rotate(
        lane.params.begin(), lane.params.begin() + (len - r) % len,
        lane.params.begin() + len);
  }
}

void randomize(Pattern& p, std::mt19937& rng, int lane) noexcept
{
  normalize(p);
  std::uniform_real_distribution<double> dist{0., 1.};
  for(int li = 0; li < int(p.lanes.size()); li++)
  {
    if(lane >= 0 && li != lane)
      continue;
    Lane& l = p.lanes[li];
    // Steps falling on a quarter note are the beats.
    const int stepsPerBeat = std::max(1, laneDivision(p, l) / 4);
    const int len = laneLength(p, l);
    for(int i = 0; i < len && i < int(l.pattern.size()); i++)
    {
      const double chance = (i % stepsPerBeat == 0) ? 0.5 : 0.2;
      l.pattern[i] = dist(rng) < chance ? Note::Note : Note::Rest;
    }
  }
}

void euclidean(const Pattern& p, Lane& l, int hits, int rotation, Combine c) noexcept
{
  const int len = std::min<int>(laneLength(p, l), l.pattern.size());
  for(int i = 0; i < len; i++)
  {
    const bool hit = euclidHit(i, len, hits, rotation);
    Note& n = l.pattern[i];
    switch(c)
    {
      case Combine::Replace:
        n = hit ? Note::Note : Note::Rest;
        break;
      case Combine::Add:
        if(hit && n == Note::Rest)
          n = Note::Note;
        break;
      case Combine::Mask:
        if(!hit)
          n = Note::Rest;
        break;
    }
  }
}

bool transpose(Pattern& p, int semitones) noexcept
{
  bool moved = false;
  for(Lane& l : p.lanes)
  {
    if(l.note > 127)
      continue;
    const int n = std::clamp(int(l.note) + semitones, 0, 127);
    moved |= n != l.note;
    l.note = uint8_t(n);
  }
  return moved;
}

//! A note no lane plays, as close under `ref` as there is one: lanes go from
//! the high notes down. Above it once everything under is taken.
static uint8_t freeNote(const Pattern& p, int ref) noexcept
{
  for(int n = ref - 1; n >= 0; n--)
    if(!hasLane(p, uint8_t(n)))
      return uint8_t(n);
  for(int n = ref + 1; n < 128; n++)
    if(!hasLane(p, uint8_t(n)))
      return uint8_t(n);
  return uint8_t(ref);
}

int addLane(Pattern& p, int after)
{
  if(std::ssize(p.lanes) >= Pattern::maxLanes)
    return -1;

  int at{};
  if(ossia::valid_index(after, p.lanes))
  {
    at = after + 1;
  }
  else
  {
    // Under the last note lane: the accent and the slide close the list.
    at = int(p.lanes.size());
    while(at > 0 && isControlLane(p.lanes[at - 1]))
      at--;
  }

  // Named after the nearest note lane, the one above first.
  int ref = -1;
  for(int i = at - 1; i >= 0 && ref < 0; i--)
    if(!isControlLane(p.lanes[i]))
      ref = p.lanes[i].note;
  for(int i = at; i < std::ssize(p.lanes) && ref < 0; i++)
    if(!isControlLane(p.lanes[i]))
      ref = p.lanes[i].note;

  Lane lane;
  lane.note = ref < 0 ? uint8_t(36) : freeNote(p, ref);
  lane.pattern.assign(std::max(p.length, 1), Note::Rest);
  lane.params.resize(lane.pattern.size());
  p.lanes.insert(p.lanes.begin() + at, std::move(lane));
  return at;
}

int moveLane(Pattern& p, int lane, int delta) noexcept
{
  if(!ossia::valid_index(lane, p.lanes))
    return -1;
  const int to = std::clamp(lane + delta, 0, int(p.lanes.size()) - 1);
  if(to == lane)
    return -1;
  const auto b = p.lanes.begin();
  if(to < lane)
    std::rotate(b + to, b + lane, b + lane + 1);
  else
    std::rotate(b + lane, b + lane + 1, b + to + 1);
  return to;
}

bool hasLane(const Pattern& p, uint8_t note) noexcept
{
  return std::any_of(
      p.lanes.begin(), p.lanes.end(), [note](const Lane& l) { return l.note == note; });
}

bool addControlLane(Pattern& p, uint8_t note) noexcept
{
  if(std::ssize(p.lanes) >= Pattern::maxLanes || hasLane(p, note))
    return false;
  Lane lane{std::vector<Note>(p.length, Note::Rest), note};
  // Starts as a moderate accent, and its depth sets how far each step goes.
  lane.velocity = 0.5f;
  lane.params.resize(lane.pattern.size());
  p.lanes.push_back(std::move(lane));
  return true;
}

int duplicateLane(Pattern& p, int lane)
{
  if(!ossia::valid_index(lane, p.lanes) || isControlLane(p.lanes[lane]))
    return -1;
  const int to = addLane(p, lane);
  if(to < 0)
    return -1;
  const auto note = p.lanes[to].note;
  p.lanes[to] = p.lanes[lane];
  p.lanes[to].note = note;
  return to;
}

void removeLane(Pattern& p, int lane)
{
  if(p.lanes.size() > 1 && ossia::valid_index(lane, p.lanes))
    p.lanes.erase(p.lanes.begin() + lane);
}

void removeLanes(Pattern& p, const std::vector<int>& lanes)
{
  if(lanes.size() >= p.lanes.size())
    return clearLanes(p, lanes);
  for(int lane : lanes | std::views::reverse)
    removeLane(p, lane);
}

void setLength(Pattern& p, int length)
{
  p.length = length;
  normalize(p);
}

QMimeData* patternToMime(const Pattern& p)
{
  auto mime = new QMimeData;
  const QByteArray json = toJson(p);
  mime->setData(patternMimeType, json);
  mime->setText(QString::fromUtf8(json));
  return mime;
}

std::optional<Pattern> patternFromMime(const QMimeData& mime)
{
  QByteArray json = mime.data(patternMimeType);
  if(json.isEmpty())
    json = mime.text().trimmed().toUtf8();
  // Most of what goes through the clipboard is not JSON at all: parse quietly.
  if(!json.startsWith('{'))
    return std::nullopt;

  rapidjson::Document doc;
  doc.Parse<score::jsonParseFlags>(json.constData(), json.size());
  if(doc.HasParseError() || !doc.IsObject() || !doc.HasMember("Lanes")
     || !doc["Lanes"].IsArray() || !doc.HasMember("Length")
     || !doc.HasMember("Division"))
    return std::nullopt;

  JSONWriter wr{doc};
  Pattern p;
  wr.writeTo(p);
  if(p.lanes.empty())
    return std::nullopt;
  return p;
}

Pattern copySteps(const Pattern& p, const StepSelection& s)
{
  Pattern res;
  res.division = p.division;
  res.length = 1;
  for(int r = 0; r < int(s.steps.size()); r++)
  {
    Lane l;
    if(ossia::valid_index(s.lane0 + r, p.lanes))
    {
      const Lane& src = p.lanes[s.lane0 + r];
      for(int step : s.steps[r])
      {
        l.pattern.push_back(writtenNote(p, src, step));
        l.params.push_back(stepParams(src, step));
      }
    }
    l.length = std::clamp<int>(l.pattern.size(), 0, Pattern::maxLength);
    res.length = std::max(res.length, l.length);
    res.lanes.push_back(std::move(l));
  }
  return res;
}

void pasteSteps(Pattern& p, const Pattern& steps, int lane, const std::vector<int>& starts)
{
  normalize(p);
  if(lane < 0)
    return;
  for(int r = 0; r < int(steps.lanes.size()) && r < int(starts.size()); r++)
  {
    if(lane + r >= int(p.lanes.size()))
      break;
    Lane& dst = p.lanes[lane + r];
    const Lane& src = steps.lanes[r];
    const int len = std::min<int>(laneLength(p, dst), dst.pattern.size());
    // A copied lane is padded up to the longest one: its length says how
    // many steps it holds.
    const int count
        = std::min({laneLength(steps, src), int(src.pattern.size()), len});
    if(len <= 0 || starts[r] < 0)
      continue;
    for(int i = 0; i < count; i++)
    {
      const int step = (starts[r] + i) % len;
      dst.pattern[step] = src.pattern[i];
      dst.params[step] = stepParams(src, i);
    }
  }
}

void clearSteps(Pattern& p, const StepSelection& s) noexcept
{
  normalize(p);
  for(int r = 0; r < int(s.steps.size()); r++)
  {
    if(!ossia::valid_index(s.lane0 + r, p.lanes))
      break;
    Lane& l = p.lanes[s.lane0 + r];
    for(int step : s.steps[r])
    {
      if(ossia::valid_index(step, l.pattern))
      {
        l.pattern[step] = Note::Rest;
        l.params[step] = StepParams{};
      }
    }
  }
}

static constexpr auto stepsMimeType = "application/x-score-patternist-steps";

QMimeData* stepsToMime(const Pattern& steps)
{
  auto mime = new QMimeData;
  mime->setData(stepsMimeType, toJson(steps));
  return mime;
}

static std::optional<Pattern> fromMime(const QMimeData& mime, const char* type)
{
  const QByteArray json = mime.data(type);
  if(!json.startsWith('{'))
    return std::nullopt;
  rapidjson::Document doc;
  doc.Parse<score::jsonParseFlags>(json.constData(), json.size());
  if(doc.HasParseError() || !doc.IsObject() || !doc.HasMember("Lanes"))
    return std::nullopt;
  JSONWriter wr{doc};
  Pattern p;
  wr.writeTo(p);
  if(p.lanes.empty())
    return std::nullopt;
  return p;
}

std::optional<Pattern> stepsFromMime(const QMimeData& mime)
{
  return fromMime(mime, stepsMimeType);
}

static constexpr auto lanesMimeType = "application/x-score-patternist-lanes";

Pattern copyLanes(const Pattern& p, const std::vector<int>& lanes)
{
  Pattern res;
  res.length = p.length;
  res.division = p.division;
  for(int l : lanes)
    if(ossia::valid_index(l, p.lanes))
      res.lanes.push_back(p.lanes[l]);
  return res;
}

bool pasteLanes(Pattern& p, const Pattern& lanes, const std::vector<int>& targets)
{
  const Pattern before = p;
  const int n = std::min(lanes.lanes.size(), targets.size());
  for(int i = 0; i < n; i++)
  {
    if(!ossia::valid_index(targets[i], p.lanes))
      continue;
    Lane& to = p.lanes[targets[i]];
    Lane from = lanes.lanes[i];
    from.note = to.note;
    from.mute = to.mute;
    from.solo = to.solo;
    from.velocity = to.velocity;
    // A lane that followed the copied pattern's length keeps its steps.
    if(from.length == 0 && lanes.length != p.length)
      from.length = std::clamp(lanes.length, 1, Pattern::maxLength);
    to = std::move(from);
  }
  normalize(p);
  return !(p == before);
}

void clearLanes(Pattern& p, const std::vector<int>& lanes)
{
  normalize(p);
  for(int l : lanes)
  {
    if(!ossia::valid_index(l, p.lanes))
      continue;
    auto& lane = p.lanes[l];
    std::fill(lane.pattern.begin(), lane.pattern.end(), Note::Rest);
    std::fill(lane.params.begin(), lane.params.end(), StepParams{});
  }
}

QMimeData* lanesToMime(const Pattern& lanes)
{
  auto mime = new QMimeData;
  mime->setData(lanesMimeType, toJson(lanes));
  return mime;
}

std::optional<Pattern> lanesFromMime(const QMimeData& mime)
{
  return fromMime(mime, lanesMimeType);
}

//! General MIDI percussion, notes 35 to 81.
static QString drumName(int note)
{
  static const char* const names[] = {
      QT_TRANSLATE_NOOP("Patternist", "Kick 2"),
      QT_TRANSLATE_NOOP("Patternist", "Kick"),
      QT_TRANSLATE_NOOP("Patternist", "Stick"),
      QT_TRANSLATE_NOOP("Patternist", "Snare"),
      QT_TRANSLATE_NOOP("Patternist", "Clap"),
      QT_TRANSLATE_NOOP("Patternist", "Snare 2"),
      QT_TRANSLATE_NOOP("Patternist", "Low tom 2"),
      QT_TRANSLATE_NOOP("Patternist", "Closed HH"),
      QT_TRANSLATE_NOOP("Patternist", "Low tom"),
      QT_TRANSLATE_NOOP("Patternist", "Pedal HH"),
      QT_TRANSLATE_NOOP("Patternist", "Mid tom 2"),
      QT_TRANSLATE_NOOP("Patternist", "Open HH"),
      QT_TRANSLATE_NOOP("Patternist", "Mid tom"),
      QT_TRANSLATE_NOOP("Patternist", "High tom 2"),
      QT_TRANSLATE_NOOP("Patternist", "Crash"),
      QT_TRANSLATE_NOOP("Patternist", "High tom"),
      QT_TRANSLATE_NOOP("Patternist", "Ride"),
      QT_TRANSLATE_NOOP("Patternist", "China"),
      QT_TRANSLATE_NOOP("Patternist", "Ride bell"),
      QT_TRANSLATE_NOOP("Patternist", "Tambourine"),
      QT_TRANSLATE_NOOP("Patternist", "Splash"),
      QT_TRANSLATE_NOOP("Patternist", "Cowbell"),
      QT_TRANSLATE_NOOP("Patternist", "Crash 2"),
      QT_TRANSLATE_NOOP("Patternist", "Vibraslap"),
      QT_TRANSLATE_NOOP("Patternist", "Ride 2"),
      QT_TRANSLATE_NOOP("Patternist", "Hi bongo"),
      QT_TRANSLATE_NOOP("Patternist", "Lo bongo"),
      QT_TRANSLATE_NOOP("Patternist", "Mute conga"),
      QT_TRANSLATE_NOOP("Patternist", "Hi conga"),
      QT_TRANSLATE_NOOP("Patternist", "Lo conga"),
      QT_TRANSLATE_NOOP("Patternist", "Hi timbale"),
      QT_TRANSLATE_NOOP("Patternist", "Lo timbale"),
      QT_TRANSLATE_NOOP("Patternist", "Hi agogo"),
      QT_TRANSLATE_NOOP("Patternist", "Lo agogo"),
      QT_TRANSLATE_NOOP("Patternist", "Cabasa"),
      QT_TRANSLATE_NOOP("Patternist", "Maracas"),
      QT_TRANSLATE_NOOP("Patternist", "Whistle"),
      QT_TRANSLATE_NOOP("Patternist", "Whistle 2"),
      QT_TRANSLATE_NOOP("Patternist", "Guiro"),
      QT_TRANSLATE_NOOP("Patternist", "Guiro 2"),
      QT_TRANSLATE_NOOP("Patternist", "Claves"),
      QT_TRANSLATE_NOOP("Patternist", "Hi block"),
      QT_TRANSLATE_NOOP("Patternist", "Lo block"),
      QT_TRANSLATE_NOOP("Patternist", "Cuica"),
      QT_TRANSLATE_NOOP("Patternist", "Cuica 2"),
      QT_TRANSLATE_NOOP("Patternist", "Triangle"),
      QT_TRANSLATE_NOOP("Patternist", "Triangle 2"),
  };
  constexpr int first = 35;
  if(note < first || note >= first + int(std::size(names)))
    return {};
  return QCoreApplication::translate("Patternist", names[note - first]);
}

static QString noteName(int note)
{
  static constexpr const char* names[12]
      = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
  return QStringLiteral("%1%2").arg(names[note % 12]).arg(note / 12 - 1);
}

QString laneLabel(int note, LaneLabels mode)
{
  if(note == 255 || note == -1)
    return QObject::tr("Accent");
  if(note == 254 || note == -2)
    return QObject::tr("Slide");
  if(note < 0 || note > 127)
    return {};

  switch(mode)
  {
    case LaneLabels::Name:
      return noteName(note);
    case LaneLabels::Number:
      return QString::number(note);
    case LaneLabels::DrumName:
      if(auto name = drumName(note); !name.isEmpty())
        return name;
      return noteName(note);
    case LaneLabels::NameAndNumber:
    default:
      return QStringLiteral("%1 %2").arg(noteName(note)).arg(note);
  }
}

float stepField(const StepParams& p, StepField f) noexcept
{
  switch(f)
  {
    case StepField::Pitch:
      return p.pitch;
    case StepField::PitchRandom:
      return p.pitchRandom;
    default:
      return Process::stepField(p, f);
  }
}

void setStepField(StepParams& p, StepField f, float v) noexcept
{
  const auto r = fieldRange(f);
  switch(f)
  {
    case StepField::Pitch:
      p.pitch = int8_t(std::lround(std::clamp(v, r.min, r.max)));
      break;
    case StepField::PitchRandom:
      p.pitchRandom = uint8_t(std::lround(std::clamp(v, r.min, r.max)));
      break;
    default:
      Process::setStepField(p, f, v);
      break;
  }
}

void randomizeField(
    Pattern& p, std::mt19937& rng, StepField f, int lane,
    std::span<const int> steps) noexcept
{
  normalize(p);
  for(int li = 0; li < int(p.lanes.size()); li++)
  {
    if(lane >= 0 && li != lane)
      continue;
    Lane& l = p.lanes[li];
    const int len = std::min<int>(laneLength(p, l), l.params.size());
    for(int i = 0; i < len; i++)
      if(steps.empty() || ossia::contains(steps, i))
        setStepField(l.params[i], f, randomFieldValue(f, rng));
  }
  normalize(p);
}

void resetField(
    Pattern& p, StepField f, int lane, std::span<const int> steps) noexcept
{
  normalize(p);
  const float v = stepField(StepParams{}, f);
  for(int li = 0; li < int(p.lanes.size()); li++)
  {
    if(lane >= 0 && li != lane)
      continue;
    auto& params = p.lanes[li].params;
    for(int i = 0; i < std::ssize(params); i++)
      if(steps.empty() || ossia::contains(steps, i))
        setStepField(params[i], f, v);
  }
}
}
