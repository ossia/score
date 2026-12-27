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


#include <algorithm>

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
  //! One for each thing, the next one first
  std::vector<PadPlace> places;
  //! In the pad that is there, chosen before anything changes.
  PadSource source;
  std::vector<UuidKey<Process::ProcessModel>> inFile;
  int32_t first{};
  int32_t last{};
  PadPlace at{places.back()};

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

  void nextFile()
  {
    if(last == 0)
      return;
    places.pop_back();
    if(!places.empty())
      at = places.back();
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
    Dropping d{m, *to, ctx, {at}, source};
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

int droppedPads(const QMimeData& mime, const score::DocumentContext& ctx)
{
  const auto urls = mime.urls();
  if(urls.isEmpty() || mime.hasFormat(score::mime::processpreset())
     || mime.hasFormat(score::mime::layerdata()))
    return 1;
  const auto& handlers = ctx.app.interfaces<Process::ProcessDropHandlerList>();
  const auto& samplers = ctx.app.interfaces<PadSamplerList>();
  return ossia::count_if(openFolders(urls, notes, ctx), [&](const QUrl& url) {
    const auto file = url.toLocalFile();
    if(const auto suffix = QFileInfo{file}.suffix(); suffix == QStringLiteral("scp")
                                                      || suffix == QStringLiteral("layer"))
      return true;
    return ossia::any_of(handlers.candidates(score::FilePath{file}), [&](auto handler) {
      return handler->processKey() != soundFile() || samplers.find(file, ctx.app);
    });
  });
}

std::vector<PadPlace>
filledPads(const Model& model, PadPlace at, int count, DropFill fill)
{
  std::vector<PadPlace> res;
  count = std::min(count, notes);
  if(count <= 0)
    return res;
  res.reserve(count);
  const auto first = model.pad(at.pad);
  if(count == 1)
  {
    if(first)
      res.push_back({.pad = at.pad, .note = first->note});
    else
      res.push_back({.note = at.note.value_or(model.freeNote())});
    return res;
  }

  if(!first && !at.note)
    fill = DropFill::EmptyPads;
  const int start = first ? first->note : at.note.value_or(36);
  for(int i = 0; i < notes && std::ssize(res) < count; i++)
  {
    const auto note = uint8_t((start + i) % notes);
    const Pad* there = i == 0 ? first : nullptr;
    bool full = false;
    for(const auto& pad : model.pads())
      if(pad.note == note)
      {
        full |= !model.isEmpty(pad);
        if(!there)
          there = &pad;
      }
    if(!full || fill == DropFill::Replace)
      res.push_back({.pad = there ? there->id : 0, .note = note});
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

  auto fill = DropFill::Replace;
  const int count = int(ossia::count_if(dropped, [&](auto& d) { return !nothingElse(d); }));
  auto places = filledPads(model, at, count, fill);
  const auto full = ossia::count_if(places, [&](const PadPlace& p) {
    const auto pad = model.pad(p.pad);
    return pad && !model.isEmpty(*pad);
  });
  if(count > 1 && full > 0 && options.chooseFill)
  {
    const auto chosen = options.chooseFill(int(full));
    if(!alive || !chosen)
      return;
    fill = *chosen;
    places = filledPads(model, at, count, fill);
  }
  if(places.empty())
    return;
  at = places.front();
  std::ranges::reverse(places);

  // A pad takes the place of all of the other
  PadSource source;
  if(!(dropped.front().preset && isPadPreset(*dropped.front().preset))
     && !chooseSource(model, at, ctx, options, source))
    return;
  Macro m{new DropOnPadsMacro, ctx};
  Dropping to{m, model, ctx, std::move(places), source};
  for(const auto& d : dropped)
  {
    if(to.places.empty())
      break;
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
    to.nextFile();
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
