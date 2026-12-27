#include <Media/AudioLoopMetadata.hpp>
#include <Media/PathHints.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QDir>

#include <cmath>
#include <ctre.hpp>

#include <algorithm>
#include <initializer_list>
#include <string_view>

namespace Media
{
namespace
{
struct SourceLength
{
  int64_t frames{};
  int rate{};

  bool valid() const noexcept { return frames > 0 && rate > 0; }
  double beats(double bpm) const noexcept { return bpm * frames / (60. * rate); }

  bool closeToWholeSeconds(int64_t tolerance) const noexcept
  {
    const auto remainder = frames % rate;
    return remainder <= tolerance || rate - remainder <= tolerance;
  }
};

// Examine one path component at a time, nearest first. No filesystem walk.
QStringView takeName(QStringView& path)
{
  const auto separator = path.lastIndexOf(u'/');
  const auto name = path.mid(separator + 1);
  path = separator < 0 ? QStringView{} : path.left(separator);
  return name;
}

struct SplitPath
{
  explicit SplitPath(const QString& path)
      : full{QDir::fromNativeSeparators(path)}
  {
  }
  SplitPath(const SplitPath&) = delete;
  SplitPath& operator=(const SplitPath&) = delete;

  const QString full;
  QStringView folders{full};
  const QStringView name{takeName(folders)};
};

std::u16string_view utf16(QStringView str) noexcept
{
  return {str.utf16(), std::size_t(str.size())};
}

QStringView toView(std::u16string_view str) noexcept
{
  return {str.data(), qsizetype(str.size())};
}

bool same(QStringView a, QStringView b) noexcept
{
  return !a.compare(b, Qt::CaseInsensitive);
}

bool allDigits(QStringView str)
{
  return ossia::all_of(str, [](QChar c) { return c.isDigit(); });
}

bool isSeparator(QChar c)
{
  return c == u'-' || c == u'_';
}

bool isUppercaseAscii(QChar c)
{
  return c >= u'A' && c <= u'Z';
}

// A camel-case suffix ("100,5 bpmVinyl") is a separate word.
bool wordEndsAt(QStringView name, qsizetype pos)
{
  if(pos >= name.size() || !name[pos].isLetterOrNumber())
    return true;
  return name[pos].isUpper() && name[pos - 1].isLower();
}

// Permit a single separator, not a missing value like "bassnote 29 --bpm".
QStringView trimBeforeUnit(QStringView str)
{
  while(!str.isEmpty() && str.back().isSpace())
    str.chop(1);
  if(!str.isEmpty() && isSeparator(str.back()))
    str.chop(1);
  return str;
}

double parseTempo(QStringView number)
{
  if(number.contains(u','))
    return number.toString().replace(u',', u'.').toDouble();
  return number.toDouble();
}

// Zero for a number that is not a usable tempo.
double trailingTempo(QStringView str)
{
  auto start = str.size();
  while(start > 0)
  {
    const auto c = str[start - 1];
    if(!c.isDigit() && c != u'.' && c != u',')
      break;
    --start;
  }

  // A dot after a word separates tokens (Pad.127.5bpm). Keep every
  // separator between digits so malformed numbers still fail as a whole.
  if(start > 0 && str[start] == u'.' && str[start - 1].isLetter())
    ++start;

  const bool negative = start == 1 && str[0] == u'-';
  if(negative || !str[start].isDigit())
    return 0.;

  const double bpm = parseTempo(str.mid(start));
  return AudioLoopMetadata::validTempo(bpm) ? bpm : 0.;
}

// Return zero for an explicit but unusable tag: do not silently substitute
// a parent tempo for a malformed or conflicting tempo on the asset itself.
std::optional<double> bpmToken(QStringView name)
{
  static constexpr QStringView unit = u"bpm";

  std::optional<double> result;
  for(auto pos = name.indexOf(unit, 0, Qt::CaseInsensitive); pos >= 0;
      pos = name.indexOf(unit, pos + unit.size(), Qt::CaseInsensitive))
  {
    if(!wordEndsAt(name, pos + unit.size()))
      continue;

    const auto value = trimBeforeUnit(name.left(pos));
    if(value.isEmpty() || !value.back().isDigit())
      continue;

    const double bpm = trailingTempo(value);
    const bool conflict = result && *result != bpm;
    if(bpm == 0. || conflict)
      return 0.;
    result = bpm;
  }
  return result;
}

bool loopsWord(QStringView name)
{
  static constexpr QStringView word = u"loops";

  for(auto pos = name.indexOf(word, 0, Qt::CaseInsensitive); pos >= 0;
      pos = name.indexOf(word, pos + word.size(), Qt::CaseInsensitive))
  {
    const auto end = pos + word.size();
    const bool starts = pos == 0 || !name[pos - 1].isLetter()
                        || (name[pos - 1].isLower() && name[pos].isUpper());
    const bool ends = end == name.size() || !name[end].isLetter();
    if(starts && ends)
      return true;
  }
  return false;
}

bool oneShots(QStringView name)
{
  if(same(name, u"Hits") || same(name, u"Fills"))
    return true;

  static constexpr QStringView labels[]{
      u"one shot", u"one-shot", u"one_shot", u"oneshot"};
  return ossia::any_of(labels, [name](QStringView label) {
    return name.contains(label, Qt::CaseInsensitive);
  });
}

// "Loops & One-Shots" holds both.
bool onlyOneShots(QStringView folder)
{
  return oneShots(folder) && !loopsWord(folder);
}

// name-tempo-take, e.g. drums-128-01
struct TakeName
{
  QStringView prefix;
  int bpm{};
};

std::optional<TakeName> parseTake(QStringView name)
{
  const auto dot = name.lastIndexOf(u'.');
  if(dot < 8)
    return {};

  const auto stem = name.left(dot);
  const auto sep = stem.lastIndexOf(u'-');
  if(sep < 5 || stem[sep - 4] != u'-' || stem[sep - 3] != u'1')
    return {};

  const auto take = stem.mid(sep + 1);
  if((take.size() != 2 && take.size() != 3) || !allDigits(take))
    return {};

  const int bpm = stem.mid(sep - 3, 3).toInt();
  if(bpm < 100)
    return {};
  return TakeName{.prefix = stem.left(sep - 4), .bpm = bpm};
}

// name-CODE
bool endsWithSeriesCode(QStringView prefix)
{
  if(prefix.size() <= 4 || prefix[prefix.size() - 4] != u'-')
    return false;
  return ossia::all_of(prefix.right(3), [](QChar c) { return c.isUpper(); });
}

// A bare number is usually a catalogue index. Only accept the narrow
// name-tempo-take form when whole bars fit to within one source frame.
std::optional<double>
takeTempo(QStringView name, QStringView folders, SourceLength length)
{
  const auto take = parseTake(name);
  if(!take || oneShots(name))
    return {};

  const auto [frames, rate] = length;
  const auto [prefix, bpm] = *take;
  const double bars = std::round(frames * double(bpm) / (240. * rate));
  if(bars < 1. || bars > 16. || std::abs(bars * 240. * rate / bpm - frames) > 1.)
    return {};

  // A round duration alone would match alarm-120-01 or sine-100-12.
  // Require a musical label or a structured series (name-CODE-bpm-NNN).
  bool musical = endsWithSeriesCode(prefix) || loopsWord(prefix)
                 || prefix.contains(u"drum", Qt::CaseInsensitive)
                 || prefix.contains(u"beat", Qt::CaseInsensitive);
  for(int i = 0; i < 2 && !folders.isEmpty(); ++i)
  {
    const auto folder = takeName(folders);
    if(onlyOneShots(folder))
      return {};
    musical |= loopsWord(folder);
  }

  if(!musical)
    return {};
  return bpm;
}

// Match instrument words, not substrings such as the 'key' in 'monkey'.
// Accept numbers and camel-case names (Pad_06, StratusChords, DrumKit).
QStringView takeWord(QStringView& text, bool splitCamelCase)
{
  qsizetype start = 0;
  while(start < text.size() && !text[start].isLetter())
    ++start;

  auto end = start;
  while(end < text.size() && text[end].isLetter())
  {
    const bool camelCase = end > start && text[end - 1].isLower() && text[end].isUpper();
    if(splitCamelCase && camelCase)
      break;
    ++end;
  }

  const auto word = text.mid(start, end - start);
  text = text.mid(end);
  return word;
}

std::optional<StretchCharacter> classify(QStringView text, bool splitCamelCase = false)
{
  static constexpr QStringView rhythm[]{
      u"drum",    u"drums", u"percussion", u"percussive", u"beat",   u"beats",
      u"kick",    u"snare", u"hat",        u"hats",       u"cymbal", u"clap",
      u"timpani", u"bongo", u"conga",      u"tom",        u"mallets"};
  static constexpr QStringView melody[]{
      u"pad",       u"pads",     u"key",         u"keys",        u"keyboard",
      u"keyboards", u"piano",    u"lead",        u"flute",       u"guitar",
      u"guitars",   u"violin",   u"viola",       u"cello",       u"banjo",
      u"sax",       u"clarinet", u"oboe",        u"harpsichord", u"clavinet",
      u"string",    u"strings",  u"choir",       u"ensemble",    u"vocal",
      u"vocals",    u"voice",    u"vox",         u"brass",       u"marimba",
      u"bell",      u"bass",     u"bassline",    u"ambiance",    u"ambient",
      u"sitar",     u"mandolin", u"bandoneon",   u"melody",      u"melodic",
      u"orchestra", u"chord",    u"chords",      u"texture",     u"atmosphere",
      u"horn",      u"wind",     u"synthesizer", u"sustained"};

  while(!text.isEmpty())
  {
    const auto word = takeWord(text, splitCamelCase);
    const auto matches = [word](QStringView key) { return same(word, key); };
    if(ossia::any_of(rhythm, matches))
      return StretchCharacter::Rhythm;
    if(ossia::any_of(melody, matches))
      return StretchCharacter::Melody;
  }
  return {};
}

// Zero when the token cannot be a tempo.
int bareTempo(QStringView token)
{
  if(token.size() < 2 || token.size() > 3)
    return 0;

  int value = 0;
  for(const QChar c : token)
  {
    if(c < u'0' || c > u'9')
      return 0;
    value = value * 10 + c.unicode() - u'0';
  }
  return value >= 60 && value < 200 ? value : 0;
}

int bareTempo(std::u16string_view token)
{
  return bareTempo(toView(token));
}

// A matched label is a candidate, not an instruction to crop audio. Count
// against the full recording, including the writer's rounding at the seam.
std::optional<double> phraseTempo(
    int bpm, SourceLength length, std::initializer_list<int> bars, double tolerance)
{
  const auto [frames, rate] = length;
  for(const int n : bars)
  {
    const double grid = n * 240. * rate;
    if(std::abs(grid - double(frames) * bpm) <= tolerance * bpm)
      return grid / frames;
  }
  return {};
}

bool containsBareTempo(QStringView title)
{
  qsizetype start = 0;
  for(qsizetype i = 0; i <= title.size(); ++i)
  {
    if(i < title.size() && !isSeparator(title[i]) && !title[i].isSpace())
      continue;
    if(bareTempo(title.mid(start, i - start)))
      return true;
    start = i + 1;
  }
  return false;
}

// Three-letter catalogue codes (ABC_120-title or ABC-98-part-1).
// Don't treat arbitrary uppercase words or effect identifiers as series.
int catalogueTempo(QStringView stem)
{
  if(stem.size() < 8 || !isSeparator(stem[3]) || stem.startsWith(u"SFX")
     || !ossia::all_of(stem.left(3), isUppercaseAscii))
    return 0;

  const int end = isSeparator(stem[6]) ? 6 : 7;
  const int bpm = bareTempo(stem.mid(4, end - 4));
  if(!bpm || !isSeparator(stem[end]))
    return 0;

  // Numeric four-digit titles are distinct from a second tempo or take.
  const auto title = stem.mid(end + 1).trimmed();
  if(title.size() == 4 && allDigits(title))
    return bpm;
  if(title.isEmpty() || !title.front().isLetter())
    return 0;

  // Reject another plausible tempo token instead of guessing its meaning.
  return containsBareTempo(title) ? 0 : bpm;
}

// "02 085 C#min"
bool isKitFolder(QStringView kit)
{
  const bool accidental = kit.size() == 12;
  if(kit.size() != 11 && !accidental)
    return false;
  if(kit[6] != u' ' || kit[7] < u'A' || kit[7] > u'G')
    return false;
  if(accidental && kit[8] != u'#' && kit[8] != u'b')
    return false;
  return kit.endsWith(u"maj") || kit.endsWith(u"min");
}

// 02 085 C#min/WAV/02 bass.wav. The kit number must repeat on the
// stem. Neither a neighbouring kit nor the kit's demo mix qualifies.
int kitTempo(QStringView stem, QStringView parent, QStringView grandparent)
{
  if(stem.size() < 4 || !stem[0].isDigit() || !stem[1].isDigit() || stem[2] != u' ')
    return 0;

  const auto kit = same(parent, u"WAV") ? grandparent : parent;
  if(!isKitFolder(kit) || !kit.startsWith(stem.left(3)))
    return 0;
  return bareTempo(kit.mid(3, 3));
}

// Piano_120_F, Pad_140-Fmin and Drum(90).
int loopLabelTempo(QStringView stem)
{
  if(stem.endsWith(u')'))
  {
    const auto open = stem.lastIndexOf(u'(');
    if(open > 0)
      return bareTempo(stem.mid(open + 1, stem.size() - open - 2));
  }

  const auto m = ctre::match<".+_([0-9]{2,3})[_\\-][A-G][#b]?(?:maj|min)?">(utf16(stem));
  return bareTempo(m.get<1>().to_view());
}

// Brass130mj02-D2: the abbreviated mode must agree with the folder.
int modeLabelTempo(QStringView stem, std::u16string_view mode)
{
  const auto m = ctre::match<"[A-Za-z]+([0-9]{3})(mj|mn)[0-9]{2}\\-[A-G][#b]?[0-9]?">(
      utf16(stem));
  return m.get<2>().to_view() == mode ? bareTempo(m.get<1>().to_view()) : 0;
}

// Require both a musical folder and a precise token grammar. A bare take
// number, octave (F3) or sample index is not evidence of tempo.
int musicalLabel(QStringView stem, QStringView parent, QStringView grandparent)
{
  // 06_120_(E)
  if(parent.endsWith(u"_arps", Qt::CaseInsensitive))
  {
    const auto m
        = ctre::match<"[0-9]{2,3}_([0-9]{2,3})_\\([A-Ga-g][#b]?\\)">(utf16(stem));
    return bareTempo(m.get<1>().to_view());
  }

  if(same(parent, u"beats"))
  {
    const auto m = ctre::match<"([0-9]{3})\\-[0-9]{3}">(utf16(stem));
    return bareTempo(m.get<1>().to_view());
  }

  if(grandparent == u"Major")
    return modeLabelTempo(stem, u"mj");
  if(grandparent == u"Minor")
    return modeLabelTempo(stem, u"mn");

  if(same(parent, u"guitar") || same(parent, u"bass") || same(parent, u"synth"))
  {
    const auto m = ctre::match<"([0-9]{3})[A-G][#b]?m?[0-9]{3}">(utf16(stem));
    return bareTempo(m.get<1>().to_view());
  }

  if(loopsWord(parent) || loopsWord(grandparent))
    return loopLabelTempo(stem);
  return 0;
}

// A leading tempo with a series and take, or a key and series, can survive
// a short edit. Keep the one-frame rule for ordinary title/part names.
int seriesTempo(QStringView stem)
{
  const auto first = stem.indexOf(u'_');
  if(first < 2 || stem.size() > 128)
    return 0;

  const int bpm = bareTempo(stem.left(first));
  if(!bpm)
    return 0;

  // 120_16th_Twist_AB01, 120_Bass_AB01_FX, 120_G_NearBass_AB.
  // No free-standing numbers in the title or processing suffix.
  const auto label = utf16(stem.mid(first + 1));
  const bool take
      = bool(ctre::match<"(?:[0-9]{1,2}(?:th|nd|rd|st)_)?[A-Za-z][A-Za-z0-9]*"
                         "(?:[ _\\-][A-Za-z][A-Za-z0-9]*){0,3}"
                         "_[A-Z]{2}[0-9]{2}(?:_(?:[A-Za-z]{2,6})?)?">(label));
  const bool keyed
      = bool(ctre::match<"[A-G][sb#]?m?_[A-Za-z][A-Za-z0-9]*_[A-Z]{2}">(label));
  return take || keyed ? bpm : 0;
}

// A three-digit tempo followed by a title (128 Freelander Breaks).
// Exclude takes, pitches with octaves, and competing numeric tokens.
int titledTempo(QStringView stem, SourceLength length, StemEvidence evidence)
{
  if(stem.size() < 7 || stem[3] != u' ' || stem.front() != u'1')
    return 0;

  const auto title = stem.mid(4);
  if(!title.front().isLetter() || !title.back().isLetter())
    return 0;
  if(!ossia::all_of(title, [](QChar c) { return c.isLetter() || c == u' '; }))
    return 0;

  // A round number of seconds is common for numbered field recordings.
  // Require sampler provenance in that case, never an active region.
  if(evidence != StemEvidence::EmptySampler && length.closeToWholeSeconds(2))
    return 0;
  return bareTempo(stem.left(3));
}

bool isLoopLabel(QStringView label)
{
  return label.startsWith(u"loop", Qt::CaseInsensitive) && allDigits(label.mid(4));
}

// Bare suffixes need a corroborating folder or loop label.
bool corroboratedSuffix(QStringView title, QChar separator, QStringView parent, int bpm)
{
  const auto space = parent.lastIndexOf(u' ');
  if(space > 0 && bareTempo(parent.mid(space + 1)) == bpm)
    return true;
  return isLoopLabel(title.mid(title.lastIndexOf(separator) + 1));
}

// Leading tempos are only meaningful on structured stem names (128-Title-Part).
int leadingTempo(
    QStringView stem, qsizetype split, QStringView parent, SourceLength length)
{
  const auto part = stem.mid(split + 1);
  const auto first = stem.indexOf(stem[split]);
  if(first == split || first + 1 == split || !part.front().isLetter()
     || !stem[first + 1].isLetter())
    return 0;

  const int bpm = bareTempo(stem.left(first));
  if(!bpm)
    return 0;

  // Round-length recordings can fit by accident (120-field-recording).
  if(length.closeToWholeSeconds(1))
  {
    const bool abbreviation = part.size() <= 4 && part.toString().isUpper();
    const bool musical
        = classify(stem, true) || loopsWord(parent) || part == u"Full" || abbreviation;
    if(!musical)
      return 0;
  }
  return bpm;
}

int partTempo(QStringView stem, QStringView parent, SourceLength length)
{
  const auto split = std::max(stem.lastIndexOf(u'_'), stem.lastIndexOf(u'-'));
  if(split < 1 || split + 1 == stem.size())
    return 0;

  if(const int bpm = bareTempo(stem.mid(split + 1)))
    return corroboratedSuffix(stem.left(split), stem[split], parent, bpm) ? bpm : 0;
  return leadingTempo(stem, split, parent, length);
}

std::optional<double> stemTempo(
    QStringView name, QStringView folders, SourceLength length,
    StemEvidence evidence = StemEvidence::Untagged)
{
  const auto dot = name.lastIndexOf(u'.');
  if(dot < 5)
    return {};

  const auto stem = name.left(dot);
  const auto parent = takeName(folders);
  const auto grandparent = takeName(folders);
  if(oneShots(name) || oneShots(parent) || oneShots(grandparent))
    return {};

  // Some catalogue series have millisecond-rounded endpoints.
  if(const int bpm = catalogueTempo(stem))
    return phraseTempo(bpm, length, {1, 2, 4, 8, 16, 32}, length.rate / 2000.);
  if(const int bpm = kitTempo(stem, parent, grandparent))
    return phraseTempo(bpm, length, {2, 4, 8, 16}, 1.);
  if(const int bpm = musicalLabel(stem, parent, grandparent))
    return phraseTempo(bpm, length, {1, 2, 3, 4, 5, 8}, 1.);

  // Allow minor edits only with an independent series signature: at most
  // 0.1% of the phrase, capped at 10 ms regardless of source duration.
  if(const int bpm = seriesTempo(stem))
  {
    const double tolerance = std::min(length.frames * .001, length.rate * .01);
    return phraseTempo(bpm, length, {2, 4, 8, 16}, tolerance);
  }

  if(const int bpm = titledTempo(stem, length, evidence))
    return phraseTempo(bpm, length, {2, 4, 5}, 2.);
  if(const int bpm = partTempo(stem, parent, length))
    return phraseTempo(bpm, length, {2, 4, 8, 16}, 1.);
  return {};
}

// A folder's project tempo can cover both loops and arbitrary hits. Only
// inherit it for at least one complete beat, within 0.01 beat of the grid.
bool onBeatGrid(double beats)
{
  const double nearest = std::round(beats);
  return nearest >= 1. && std::abs(beats - nearest) <= 0.01;
}

std::optional<double> nearestFolderTempo(QStringView folders)
{
  while(!folders.isEmpty())
    if(const auto bpm = bpmToken(takeName(folders)))
      return bpm;
  return {};
}

// A near-miss in a filename can be resolved by a frame-confirmed
// parent (e.g. 174 vs 175 BPM over 72 beats). Don't reinterpret the
// musical length or substitute an unrelated project tempo.
bool folderRefinesTempo(double named, double folder, SourceLength length)
{
  return std::abs(named - folder) <= 1.
         && std::round(length.beats(named)) == std::round(length.beats(folder));
}

// Use exactly the same edited grid as the untagged edition. Never
// inherit an alternative from a folder or a trailing catalogue number.
std::optional<double> leadingStemTempo(const SplitPath& path, SourceLength length)
{
  const auto split = path.name.indexOf(u'_');
  if(split < 2 || split > 3)
    return {};

  const int leading = bareTempo(path.name.left(split));
  if(!leading)
    return {};

  const auto stem = stemTempo(path.name, path.folders, length);
  if(!stem || std::round(*stem) != leading)
    return {};

  auto folders = path.folders;
  for(int depth = 0; depth < 2 && !folders.isEmpty(); ++depth)
  {
    const auto other = bpmToken(takeName(folders));
    if(other && *other != leading)
      return {};
  }
  return stem;
}

// Loops/Full Patterns and Loops/No Kicks identify the material even
// when the filename is just a title. Do not search distant ancestors.
bool inPatternCategory(QStringView folders)
{
  static constexpr QStringView patterns[]{u"Full Patterns", u"No Kicks",
                                          u"Drum Patterns", u"Full Mixes",
                                          u"Variations",    u"Stems"};

  const auto category = takeName(folders);
  if(!same(takeName(folders), u"Loops"))
    return false;
  return ossia::any_of(
      patterns, [category](QStringView label) { return same(category, label); });
}
}

std::optional<double>
estimatePathTempo(const QString& path, int64_t frames, int rate, StemEvidence evidence)
{
  const SplitPath split{path};
  const SourceLength length{frames, rate};

  const auto named = bpmToken(split.name);
  if(named && *named == 0.)
    return {};
  if(!length.valid())
    return named;
  if(named && onBeatGrid(length.beats(*named)))
    return named;

  if(const auto folder = nearestFolderTempo(split.folders))
  {
    if(!onBeatGrid(length.beats(*folder)))
      return named;
    if(named && !folderRefinesTempo(*named, *folder, length))
      return named;
    return folder;
  }

  if(named)
    return named;
  if(const auto take = takeTempo(split.name, split.folders, length))
    return take;
  if(evidence != StemEvidence::None)
    return stemTempo(split.name, split.folders, length, evidence);
  return {};
}

std::optional<double> estimateTempo(const QString& path, int64_t frames, int rate)
{
  // Bare stem labels are not strong enough to repair a sampler program.
  return estimatePathTempo(path, frames, rate, StemEvidence::None);
}

std::optional<double> localLoopTempo(const QString& path)
{
  const SplitPath split{path};
  QStringView rest{split.full};

  std::optional<double> tempo;
  for(int depth = 0; depth < 3 && !rest.isEmpty(); ++depth)
  {
    const auto name = takeName(rest);
    if(oneShots(name))
      return {};

    const auto bpm = bpmToken(name);
    if(!bpm)
      continue;
    if(*bpm == 0. || (tempo && *tempo != *bpm))
      return {};
    tempo = bpm;
  }
  return tempo;
}

std::optional<double> matchingPhraseTempo(const QString& path)
{
  SplitPath split{path};
  const auto bpm = bpmToken(split.name);
  if(!bpm || bpm != bpmToken(takeName(split.folders)))
    return {};
  return localLoopTempo(path);
}

bool keyedPhrase(const QString& path)
{
  SplitPath split{path};
  const auto folder = takeName(split.folders);
  if(!same(folder, u"chords") && !same(folder, u"melodies"))
    return false;

  // Require a separate musical key immediately before the explicit BPM.
  return bool(ctre::search<".[ _][A-Ga-g][#bB]?[mM]?[ _][0-9]{2,3} ?[bB][pP][mM]\\b">(
      utf16(split.name)));
}

std::optional<double> filenameOctave(
    const QString& path, int64_t frames, int rate, uint32_t beats, uint32_t minimum)
{
  const SourceLength length{frames, rate};
  if(beats < minimum || beats % 4 || !length.valid())
    return {};

  const SplitPath split{path};
  auto bpm = bpmToken(split.name);
  if(!bpm)
    bpm = leadingStemTempo(split, length);
  else if(*bpm == 0. || bpm != localLoopTempo(path))
    return {};
  if(!bpm)
    return {};

  // Compare exact beat counts, not a loose ratio of estimated tempos.
  const bool faster = *bpm * frames > 60. * beats * rate;
  const uint64_t count = faster ? uint64_t(beats) * 2 : beats / 2;
  if(count < minimum || count % 4)
    return {};

  const double grid = 60. * count * rate;
  const double octave = grid / frames;
  if(std::abs(grid / *bpm - frames) > 1. || !AudioLoopMetadata::validTempo(octave))
    return {};
  return octave;
}

bool inLoopsFolder(const QString& path)
{
  SplitPath split{path};
  if(oneShots(split.name))
    return false;

  for(int depth = 0; depth < 2 && !split.folders.isEmpty(); ++depth)
  {
    const auto folder = takeName(split.folders);
    if(onlyOneShots(folder))
      return false;
    if(same(folder, u"loops"))
      return true;
  }
  return false;
}

bool inLoopsFolder(const QString& path, double expected)
{
  SplitPath split{path};
  if(oneShots(split.name) || bpmToken(split.name))
    return false;

  for(int depth = 0; depth < 2 && !split.folders.isEmpty(); ++depth)
  {
    const auto folder = takeName(split.folders);
    if(onlyOneShots(folder))
      return false;
    if(const auto bpm = bpmToken(folder))
      return loopsWord(folder) && std::abs(*bpm - expected) <= 0.1;
  }
  return false;
}

bool namedLoopCollection(const QString& path, int64_t frames, int rate)
{
  // Avoid short hits and long demos when the only evidence is the name.
  if(rate <= 0 || frames < rate || frames > int64_t(60) * rate)
    return false;

  SplitPath split{path};
  if(oneShots(split.name))
    return false;

  // The plural distinguishes collection labels (909Loops_01) from a
  // description such as "High Frequency Feedback Loop 11".
  if(!loopsWord(split.name))
    return inPatternCategory(split.folders);

  for(int depth = 0; depth < 5 && !split.folders.isEmpty(); ++depth)
  {
    const auto folder = takeName(split.folders);
    if(onlyOneShots(folder))
      return false;
    // A direct FX category is not the same as an FX processing stage
    // (e.g. Kit/FX/Dry), which may still contain musical loops.
    if(depth == 0 && same(folder, u"FX"))
      return false;
    if(loopsWord(folder))
      return true;
  }
  return false;
}

StretchCharacter stretchCharacter(const AudioLoopMetadata* tags, const QString& path)
{
  if(tags)
  {
    if(const auto c = classify(tags->instrumentName))
      return *c;
    if(const auto c = classify(tags->instrumentCategory))
      return *c;
    for(const auto& tag : tags->descriptors)
      if(const auto c = classify(tag))
        return *c;
  }

  // The basename and two local folders, never the entire library or home.
  const SplitPath split{path};
  QStringView rest{split.full};
  for(int depth = 0; depth < 3 && !rest.isEmpty(); ++depth)
    if(const auto c = classify(takeName(rest), true))
      return *c;
  return StretchCharacter::Rhythm;
}
}
