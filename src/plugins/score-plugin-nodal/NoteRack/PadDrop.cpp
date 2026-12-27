#include "PadDrop.hpp"

#include <Process/Commands/SetControlValue.hpp>
#include <Process/Dataflow/Port.hpp>

#include <Scenario/Application/Drops/DropLayerInInterval.hpp>
#include <Scenario/Application/Drops/DroppedProcesses.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioEditor.hpp>

#include <EffectSequencer/DroppedEffect.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/MacroCommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>

#include <core/document/Document.hpp>

#include <ossia/detail/algorithms.hpp>

#include <Process/ProcessMimeSerialization.hpp>

#include <QDir>
#include <QMimeData>
#include <QPointer>
#include <QTimer>
#include <QUrl>

#include <NoteRack/Commands/NoteRackCommands.hpp>
#include <NoteRack/PadPorts.hpp>
#include <NoteRack/Sampler.hpp>


#include <ctre.hpp>

#include <algorithm>
#include <bitset>
#include <string_view>

namespace NoteRack
{
namespace
{
using EffectSequencer::NewEffect;
using Scenario::Command::Macro;
using Scenario::Command::ReparentProcess;

//! What the sound files that are dropped become elsewhere.
const UuidKey<Process::ProcessModel>& soundFile()
{
  static const auto key = UuidKey<Process::ProcessModel>::fromString(
      QStringLiteral("63174570-d608-44bf-a9cb-e6f5a11f73cc"));
  return key;
}

QStringList soundPatterns(const score::DocumentContext& ctx)
{
  QStringList filters;
  for(const auto& handler : ctx.app.interfaces<Process::ProcessDropHandlerList>())
    if(handler.processKey() == soundFile())
      for(const auto& extension : handler.fileExtensions())
        filters.push_back("*." + extension);
  return filters;
}

//! The files of these types in the folder, by name.
QFileInfoList soundsIn(const QString& folder, const score::DocumentContext& ctx)
{
  const auto filters = soundPatterns(ctx);
  if(filters.isEmpty())
    return {};
  return QDir{folder}.entryInfoList(
      filters, QDir::Files | QDir::Readable, QDir::Name | QDir::IgnoreCase);
}

bool isFolder(const QUrl& url)
{
  return url.isLocalFile() && QFileInfo{url.toLocalFile()}.isDir();
}

//! With what is in the folders in place of them.
QList<QUrl>
openFolders(const QList<QUrl>& urls, qsizetype most, const score::DocumentContext& ctx)
{
  QList<QUrl> res;
  res.reserve(urls.size());
  for(const auto& url : urls)
  {
    if(!isFolder(url))
      res.push_back(url);
    else
      for(const auto& file : soundsIn(url.toLocalFile(), ctx))
      {
        if(res.size() >= most)
          break;
        res.push_back(QUrl::fromLocalFile(file.filePath()));
      }
  }
  return res;
}

constexpr int notes = 128;

bool playsByItself(const Process::ProcessModel& proc)
{
  return !padPorts(proc).notes;
}

//! The pad gives it its notes, and takes what it makes.
std::vector<const Process::Port*> cabledPorts(const Process::ProcessModel& proc)
{
  const auto ports = padPorts(proc);
  std::vector<const Process::Port*> res;
  if(ports.notes)
    res.push_back(ports.notes);
  for(auto& outs : ports.outputs)
    res.insert(res.end(), outs.begin(), outs.end());
  return res;
}

struct Dropping
{
  Macro& m;
  const Model& model;
  const score::DocumentContext& ctx;
  PadPlace at;
  //! In the pad that is there, chosen before anything changes.
  PadSource source;
  std::vector<UuidKey<Process::ProcessModel>> inFile;
  int32_t first{};
  int32_t last{};

  int32_t place(const NewEffect& made)
  {
    if(last != 0 && ossia::contains(inFile, made.key))
      source = nullptr;
    int32_t id = 0;
    if(at.pad != 0)
      id = placeInPad(m, model, at.pad, made, source, ctx) ? at.pad : 0;
    else
      id = placeInNewPad(
          m, model, at.note.value_or(model.freeNote()), made, ctx);
    if(id == 0)
      return 0;
    inFile.push_back(made.key);
    done(id);
    return id;
  }

  void pad(const Process::Preset& preset)
  {
    if(const auto id = loadPad(m, model, at.pad, at.note, preset))
      done(id);
  }

  //! What comes with it in the same file goes in the same pad.
  void done(int32_t id)
  {
    if(first == 0)
      first = id;
    last = id;
    at = {.pad = id};
    if(source)
      source = nullptr;
  }

  void nextFile(PadPlace place)
  {
    at = place;
    source = {};
    inFile.clear();
    last = 0;
  }

  //! What a sound would take the place of, if this sampler can play it instead.
  const Process::ProcessModel* playedBy(const PadSampler& sampler) const
  {
    const auto pad = model.pad(at.pad);
    if(!pad)
      return nullptr;
    const auto sources = sourcesOf(model, *pad, ctx);
    const auto there = source ? *source : sources.size() == 1 ? sources.front() : nullptr;
    return there && sampler.made(*there) ? there : nullptr;
  }

  void sound(const PadSampler& sampler, const QString& file)
  {
    if(const auto there = playedBy(sampler))
    {
      sampler.load(m, *there, file, ctx);
      done(at.pad);
      return;
    }
    const uint8_t note = noteAt();
    const NewEffect made{
        soundFile(), {}, nullptr,
        [&](Macro& m, const Process::ProcessModel& graph, QPointF pos) {
      const auto p = sampler.make(m, graph, file, pos, ctx);
      if(const auto root = p ? sampler.rootNote(*p) : nullptr)
        m.submit(new Process::SetControlValue{*root, int(note)});
      return p;
    }};
    place(made);
  }

  //! What the pad that comes next, or that is there, sends
  uint8_t noteAt() const
  {
    const auto pad = model.pad(at.pad);
    return pad ? pad->sentNote() : at.note.value_or(model.freeNote());
  }
};

//! False: cancelled.
bool chooseSource(
    const Model& model, PadPlace at, const score::DocumentContext& ctx,
    const PadDrop& options, PadSource& source)
{
  const auto pad = model.pad(at.pad);
  if(!pad)
    return true;
  const auto sources = sourcesOf(model, *pad, ctx);
  if(sources.size() <= 1 || !options.chooseSource)
    return true;
  const QPointer alive{&model};
  const auto chosen = options.chooseSource(sources);
  if(!alive || !model.pad(at.pad) || sourcesOf(model, *model.pad(at.pad), ctx) != sources)
    return false;
  if(chosen)
    source = ossia::valid_index(*chosen, sources) ? sources[*chosen] : nullptr;
  return bool(chosen);
}

void moveHere(
    const Model& model, PadPlace at, const Process::ProcessModel& proc,
    const score::DocumentContext& ctx, bool slot, const PadDrop& options)
{
  // It can remove what the drag comes from, or goes to
  QTimer::singleShot(
      0, &ctx.document,
      [&ctx, at, slot, options, from = QPointer<const Process::ProcessModel>{&proc},
       to = QPointer<const Model>{&model}] {
    if(!from || !to || !ReparentProcess::canMove(*from, *to))
      return;
    if(at.pad != 0)
    {
      // In what it is in already
      const auto pad = to->pad(at.pad);
      if(!pad || from->parent() == to->graph(*pad))
        return;
    }
    PadSource source;
    if(!chooseSource(*to, at, ctx, options, source) || !from)
      return;
    const auto box = qobject_cast<const Scenario::IntervalModel*>(from->parent());
    Macro m{new DropOnPadsMacro, ctx};
    Dropping d{m, *to, ctx, at, source};
    const auto id = d.place(EffectSequencer::fromHere(*from, cabledPorts(*from), ctx));
    if(id == 0)
      return;
    if(box && slot)
      Scenario::removeEmptiedBox(m, *box);
    m.commit();
    if(options.made)
      options.made(id);
  });
}
}

QString soundFilter(const score::DocumentContext& ctx)
{
  if(ossia::none_of(ctx.app.interfaces<PadSamplerList>(), [&](const PadSampler& s) {
       return s.isThere(ctx.app);
     }))
    return {};
  const auto patterns = soundPatterns(ctx);
  if(patterns.isEmpty())
    return {};
  return QObject::tr("Sound files (%1)").arg(patterns.join(QLatin1Char(' ')));
}

bool canDropOnPads(
    const Model& model, const QMimeData& mime, const score::DocumentContext& ctx)
{
  return EffectSequencer::canDropIn(model, mime, ctx)
         || ossia::any_of(mime.urls(), [&](const QUrl& url) {
              return isFolder(url) && !soundsIn(url.toLocalFile(), ctx).isEmpty();
            });
}

std::vector<std::optional<uint8_t>> notesInNames(const QStringList& files)
{
  static constexpr auto named = ctre::search<
      u"(?<![A-Za-z0-9#])([A-G])([#sb]?)(-?[0-9])(?![A-Za-z0-9])">;
  static constexpr auto numbered = ctre::search_all<
      u"(?<![A-Za-z0-9.])([0-9]{2,3})(?![A-Za-z0-9.]| ?[Bb][Pp][Mm])">;
  static constexpr auto number = [](std::u16string_view digits) {
    int n = 0;
    for(const char16_t c : digits)
      n = c == u'-' ? n : n * 10 + (c - u'0');
    return digits.starts_with(u'-') ? -n : n;
  };
  // The lowest key of a piano: those before number the files
  static constexpr int least = 21;

  std::vector<std::optional<uint8_t>> res(files.size()), numbers(files.size());
  std::bitset<notes> taken;
  bool allNumbered = true;
  for(qsizetype i = 0; i < files.size(); i++)
  {
    const auto base = QFileInfo{files[i]}.completeBaseName();
    const std::u16string_view name{
        reinterpret_cast<const char16_t*>(base.utf16()), std::size_t(base.size())};
    if(const auto m = named(name))
    {
      static constexpr int semitones[] = {9, 11, 0, 2, 4, 5, 7};
      const auto sign = m.get<2>().to_view();
      const int note = semitones[*m.get<1>().begin() - u'A']
                       + 12 * (number(m.get<3>().to_view()) + 1)
                       + (sign.empty() ? 0 : sign == u"b" ? -1 : 1);
      if(note >= 0 && note < notes)
      {
        if(!taken.test(note))
          res[i] = uint8_t(note);
        taken.set(note);
        continue;
      }
    }
    int found = 0;
    for(const auto& m : numbered(name))
      if(const int n = number(m.get<1>().to_view()); n >= least && n < notes)
      {
        numbers[i] = uint8_t(n);
        found++;
      }
    allNumbered &= found == 1;
  }
  for(const auto& n : numbers)
  {
    if(!n)
      continue;
    allNumbered &= !taken.test(*n);
    taken.set(*n);
  }
  if(allNumbered)
    for(std::size_t i = 0; i < res.size(); i++)
      if(numbers[i])
        res[i] = numbers[i];
  return res;
}

std::vector<std::optional<uint8_t>>
droppedPads(const QMimeData& mime, const score::DocumentContext& ctx)
{
  const auto urls = mime.urls();
  if(urls.isEmpty() || mime.hasFormat(score::mime::processpreset())
     || mime.hasFormat(score::mime::layerdata()))
    return {std::nullopt};
  const auto& handlers = ctx.app.interfaces<Process::ProcessDropHandlerList>();
  const auto& samplers = ctx.app.interfaces<PadSamplerList>();
  // Without a name for what is no sound
  QStringList files;
  for(const auto& url : openFolders(urls, notes, ctx))
  {
    const auto file = url.toLocalFile();
    const auto suffix = QFileInfo{file}.suffix();
    bool sound = false, other = suffix == QStringLiteral("scp")
                                || suffix == QStringLiteral("layer");
    if(!other)
      for(const auto handler : handlers.candidates(score::FilePath{file}))
        (handler->processKey() == soundFile() ? sound : other) = true;
    if(other)
      files.push_back(QString{});
    else if(sound && samplers.find(file, ctx.app))
      files.push_back(file);
  }
  return notesInNames(files);
}

std::vector<std::optional<PadPlace>> filledPads(
    const Model& model, PadPlace at, const std::vector<std::optional<uint8_t>>& asked,
    DropFill fill)
{
  const auto count = std::min(asked.size(), std::size_t(notes));
  std::vector<std::optional<PadPlace>> res(count);
  if(count == 0)
    return res;
  const auto first = model.pad(at.pad);
  const auto find = [&](uint8_t note, const Pad* there) {
    bool full = false;
    for(const auto& pad : model.pads())
      if(pad.note == note)
      {
        full |= !model.isEmpty(pad);
        if(!there)
          there = &pad;
      }
    return std::pair{PadPlace{.pad = there ? there->id : 0, .note = note}, full};
  };
  const bool anywhere = !first && !at.note;
  if(count == 1)
  {
    if(first)
      res[0] = {.pad = at.pad, .note = first->note};
    else if(anywhere && asked[0] && !find(*asked[0], nullptr).second)
      res[0] = find(*asked[0], nullptr).first;
    else
      res[0] = {.note = at.note.value_or(model.freeNote())};
    return res;
  }

  if(anywhere)
    fill = DropFill::EmptyPads;
  std::bitset<notes> taken;
  const auto place = [&](std::size_t i, uint8_t note, const Pad* there) {
    if(taken.test(note))
      return false;
    const auto [found, full] = find(note, there);
    if(full && fill == DropFill::EmptyPads)
      return false;
    res[i] = found;
    taken.set(note);
    return true;
  };
  for(std::size_t i = 0; i < count; i++)
    if(asked[i])
      place(i, *asked[i], first && first->note == *asked[i] ? first : nullptr);

  const int start = first ? first->note : at.note.value_or(36);
  int next = 0;
  for(std::size_t i = 0; i < count; i++)
    while(!res[i] && next < notes)
    {
      place(i, uint8_t((start + next) % notes), next == 0 ? first : nullptr);
      next++;
    }
  return res;
}

void dropOnPads(
    const Model& model, PadPlace at, const QMimeData& mime,
    const score::DocumentContext& ctx, const PadDrop& options)
{
  if(const auto urls = mime.urls(); ossia::any_of(urls, isFolder))
  {
    QMimeData files;
    files.setUrls(openFolders(urls, notes, ctx));
    if(!files.urls().isEmpty())
      dropOnPads(model, at, files, ctx, options);
    else if(options.nothing)
      options.nothing();
    return;
  }
  if(const auto proc = EffectSequencer::draggedProcess(mime, ctx))
  {
    moveHere(model, at, *proc, ctx, Scenario::isSlotDrag(mime), options);
    return;
  }

  // Menus may be shown: the rack can go away meanwhile
  const QPointer alive{&model};
  bool cancelled = false;
  Process::DropChooser choose;
  if(options.choose)
    choose = [&](const Process::DropQuestion& q) {
      const auto handler = options.choose(q);
      cancelled |= !handler;
      return handler;
    };
  const auto dropped = Scenario::droppedProcesses(mime, ctx, choose);
  if(!alive || cancelled)
    return;
  if(dropped.empty())
  {
    if(options.nothing)
      options.nothing();
    return;
  }
  const auto samplerOf = [&](const QString& file) {
    return options.sampler ? options.sampler
                           : ctx.app.interfaces<PadSamplerList>().find(file, ctx.app);
  };
  const auto isSound = [](const Process::ProcessDropHandler::ProcessDrop& p) {
    return p.creation.key == soundFile();
  };
  const auto silent = [&](const auto& d) {
    return ossia::any_of(d.processes, isSound) && !samplerOf(d.file);
  };
  const auto nothingElse = [&](const auto& d) {
    return silent(d) && ossia::all_of(d.processes, isSound);
  };
  if(ossia::any_of(dropped, silent) && options.noSampler)
    options.noSampler();
  if(ossia::all_of(dropped, nothingElse))
    return;

  QStringList names;
  for(const auto& d : dropped)
    if(!nothingElse(d))
      names.push_back(
          !d.processes.empty() && ossia::all_of(d.processes, isSound) ? d.file
                                                                      : QString{});
  const auto asked = options.byName
                         ? notesInNames(names)
                         : std::vector<std::optional<uint8_t>>(names.size());
  auto places = filledPads(model, at, asked);
  const auto full = ossia::count_if(places, [&](const auto& p) {
    const auto pad = p ? model.pad(p->pad) : nullptr;
    return pad && !model.isEmpty(*pad);
  });
  if(asked.size() > 1 && full > 0 && options.chooseFill)
  {
    const auto chosen = options.chooseFill(int(full));
    if(!alive || !chosen)
      return;
    places = filledPads(model, at, asked, *chosen);
  }
  const auto placed = ossia::find_if(places, [](const auto& p) { return p.has_value(); });
  if(placed == places.end())
    return;
  at = **placed;

  // A pad takes the place of all of the other
  PadSource source;
  if(!(dropped.front().preset && isPadPreset(*dropped.front().preset))
     && !chooseSource(model, at, ctx, options, source))
    return;
  Macro m{new DropOnPadsMacro, ctx};
  Dropping to{m, model, ctx, at, source};
  std::size_t next = 0;
  bool begun = false;
  for(const auto& d : dropped)
  {
    if(nothingElse(d))
      continue;
    const auto thing = next++;
    if(thing >= places.size() || !places[thing])
      continue;
    if(std::exchange(begun, true))
      to.nextFile(*places[thing]);
    if(d.preset)
    {
      if(isPadPreset(*d.preset))
        to.pad(*d.preset);
      else
        to.place(EffectSequencer::fromPreset(*d.preset));
    }
    else if(d.layer)
    {
      if(const auto made = EffectSequencer::fromLayer(*d.layer))
        to.place(*made);
    }
    bool heard = false;
    for(const auto& p : d.processes)
    {
      if(!isSound(p))
        to.place(EffectSequencer::fromFile(p, d.name, playsByItself));
      else if(const auto sampler = samplerOf(d.file); sampler && !heard)
      {
        to.sound(*sampler, d.file);
        heard = true;
      }
    }
  }
  if(to.first == 0)
  {
    const bool sounds = ossia::any_of(
        dropped, [&](auto& d) { return ossia::any_of(d.processes, isSound); });
    if(const auto& say = sounds ? options.noSampler : options.nothing)
      say();
    return;
  }
  m.commit();
  if(options.made)
    options.made(to.first);
}
}
