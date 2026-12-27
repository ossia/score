#include "TimelineDrop.hpp"

#include <Process/Drop/ProcessDropHandler.hpp>
#include <Process/ProcessList.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Process/ScenarioModel.hpp>
#include <Scenario/Process/ScenarioPresenter.hpp>

#include <Clips/Commands/ClipCommands.hpp>
#include <Clips/Commands/DropContent.hpp>
#include <Clips/Launcher/Performance.hpp>
#include <Clips/Settings/ClipsSettings.hpp>
#include <Clips/Track/Copy.hpp>
#include <Clips/Track/Drop.hpp>
#include <Clips/Track/TrackModel.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/widgets/ApplicationStyle.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/math.hpp>

#include <QCheckBox>
#include <QCursor>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QMenu>
#include <QMimeData>
#include <QPointer>
#include <QUrl>
#include <QWidgetAction>

namespace Clips
{
bool DropClipsInInterval::canDrop(
    const score::DocumentContext&, const Scenario::IntervalModel&,
    const QMimeData& mime) const
{
  return mime.hasFormat(clipsMimeType);
}

static bool dropClips(
    const score::DocumentContext& ctx, const Scenario::IntervalModel& interval,
    const QMimeData& mime, TimeVal date)
{
  if(!mime.hasFormat(clipsMimeType))
    return false;
  Scenario::Command::Macro macro{new Command::DropInTrack, ctx};
  if(!Launcher::toTracks(macro, interval, readJson(mime.data(clipsMimeType)), date)
          .empty())
    macro.commit();
  return true;
}

bool DropClipsInInterval::drop(
    const score::DocumentContext& ctx, const Scenario::IntervalModel& interval, QPointF,
    const QMimeData& mime)
{
  return dropClips(ctx, interval, mime, TimeVal::zero());
}

namespace
{
//! Whether all of it has a course, thus a place on a track. Not what is imported
//! with a dialog of its own.
bool isMedia(const QMimeData& mime, const score::DocumentContext& ctx)
{
  const auto& handlers = ctx.app.interfaces<Process::ProcessDropHandlerList>();
  const auto& factories = ctx.app.interfaces<Process::ProcessFactoryList>();
  const auto urls = mime.urls();
  return !urls.empty() && ossia::all_of(urls, [&](const QUrl& url) {
    const auto path = url.toLocalFile();
    const QFileInfo file{path};
    if(!file.exists())
      return false;
    const auto all = handlers.candidates({path, path, file.fileName(), file.baseName()});
    return !all.empty() && ossia::all_of(all, [&](const auto handler) {
      if(handler->onlyDropsPaths())
        return false;
      const auto factory = factories.get(handler->processKey());
      if(!factory)
        return false;
      const auto flags = factory->flags();
      return (flags & Process::ProcessFlags::SupportsTemporal)
             && !(flags & Process::ProcessFlags::TimeIndependent);
    });
  });
}

std::vector<const Track::Model*> tracksOf(const Scenario::IntervalModel& interval)
{
  std::vector<const Track::Model*> res;
  for(const auto& p : interval.processes)
    if(const auto track = qobject_cast<const Track::Model*>(&p))
      res.push_back(track);
  return res;
}

enum class Destination
{
  Nothing,
  Process,
  NewTrack,
  TrackForEach,
  LastTrack
};

//! For the next drops
void remember(Settings::Model& settings, Destination to)
{
  const Settings::DroppedFilesChoices choices;
  switch(to)
  {
    case Destination::Nothing:
      break;
    case Destination::Process:
      settings.setDroppedFiles(choices.process);
      break;
    case Destination::NewTrack:
      settings.setDroppedFiles(choices.track);
      break;
    case Destination::TrackForEach:
      settings.setDroppedFiles(choices.trackForEach);
      break;
    case Destination::LastTrack:
      settings.setDroppedFiles(choices.clip);
      break;
  }
}

//! Whether one of the files has several tracks, each of which can be on its own
bool hasTracks(const QMimeData& mime, const score::DocumentContext& ctx)
{
  const auto& handlers = ctx.app.interfaces<Process::ProcessDropHandlerList>();
  return ossia::any_of(mime.urls(), [&](const QUrl& url) {
    const auto path = url.toLocalFile();
    const QFileInfo file{path};
    const score::FilePath f{path, path, file.fileName(), file.baseName()};
    return ossia::any_of(handlers.candidates(f), [&](const auto handler) {
      return handler->tracksIn(f, ctx) > 1;
    });
  });
}

Destination askDestination(
    const QMimeData& mime, const score::DocumentContext& ctx, Settings::Model& settings)
{
  QMenu menu;
  const auto urls = mime.urls();
  menu.addAction(
          urls.size() > 1
              ? QObject::tr("Import %1 files as").arg(urls.size())
              : QObject::tr("Import the .%1 file as")
                    .arg(QFileInfo{urls.front().toLocalFile()}.suffix().toLower()))
      ->setEnabled(false);
  menu.addSeparator();
  const auto process = menu.addAction(QObject::tr("Process"));
  const auto track = menu.addAction(QObject::tr("New track"));
  const auto each
      = hasTracks(mime, ctx) ? menu.addAction(QObject::tr("New track per MIDI track"))
                             : nullptr;

  menu.addSeparator();
  auto* const keep = new QCheckBox{QObject::tr("Remember my choice")};
  {
    // The box is a shade of the window, which a menu has already
    auto palette = keep->palette();
    palette.setColor(
        QPalette::Window, score::mix(
                              palette.color(QPalette::Window),
                              palette.color(QPalette::ButtonText), 0.2));
    keep->setPalette(palette);
  }
  auto* const line = new QWidget;
  auto* const lay = new QHBoxLayout{line};
  lay->setContentsMargins(9, 3, 9, 3);
  lay->addWidget(keep);
  auto* const keeps = new QWidgetAction{&menu};
  keeps->setText(keep->text());
  keeps->setDefaultWidget(line);
  menu.addAction(keeps);

  const auto chosen = menu.exec(QCursor::pos());
  auto res = Destination::Nothing;
  if(chosen == process)
    res = Destination::Process;
  else if(chosen == track)
    res = Destination::NewTrack;
  else if(chosen && chosen == each)
    res = Destination::TrackForEach;
  if(keep->isChecked())
    remember(settings, res);
  return res;
}

//! A clip for each of the processes of each file, on as many new tracks: those of
//! the next files follow on the same ones.
std::vector<TrackClip*> dropOnTracks(
    Scenario::Command::Macro& macro, const Scenario::IntervalModel& interval,
    TimeVal date, const std::vector<Dropped>& dropped)
{
  std::vector<TrackClip*> res;
  std::vector<const Track::Model*> tracks;
  for(const auto& file : dropped)
  {
    std::vector<Dropped> parts;
    for(const auto& p : file.processes)
    {
      auto& part = parts.emplace_back(file);
      part.processes = {p};
      if(!p.creation.prettyName.isEmpty())
        part.name = p.creation.prettyName;
    }
    if(parts.empty())
      parts.push_back(file);

    for(std::size_t i = 0; i < parts.size(); i++)
    {
      if(i == tracks.size())
        tracks.push_back(&Launcher::createTrack(macro, interval, parts[i].name));
      const auto clips = Track::drop(macro, *tracks[i], date, {parts[i]});
      res.insert(res.end(), clips.begin(), clips.end());
    }
    date += file.clipLength();
  }
  return res;
}

//! Where there is room for it, else after the others, else above them
TimeVal roomFor(const Track::Model& track, TimeVal length, TimeVal end)
{
  auto date = TimeVal::zero();
  for(const auto clip : track.clipsByDate())
  {
    if(clip->start() >= date + length)
      break;
    date = std::max(date, clip->end());
  }
  return date < end ? date : TimeVal::zero();
}
}

bool DropFilesInTracks::drop(
    const score::DocumentContext& ctx, const Scenario::IntervalModel& interval,
    const QMimeData& mime, TimeVal date) const
{
  if(mime.hasFormat(clipsMimeType))
    return dropClips(ctx, interval, mime, date);

  using namespace Settings;
  auto& settings = ctx.app.settings<Model>();
  const auto setting = settings.getDroppedFiles();
  const DroppedFilesChoices choices;
  const auto tracks = tracksOf(interval);
  if(setting == choices.process || (setting == choices.askWithTracks && tracks.empty())
     || !isMedia(mime, ctx))
    return false;

  const QPointer alive{&interval};
  auto to = Destination::NewTrack;
  if(setting == choices.ask || setting == choices.askWithTracks)
    to = askDestination(mime, ctx, settings);
  else if(setting == choices.trackForEach)
    to = Destination::TrackForEach;
  else if(setting == choices.clip && !tracks.empty())
    to = Destination::LastTrack;
  if(to == Destination::Process)
    return false;
  if(to == Destination::Nothing || !alive)
    return true;

  const QPointer last{to == Destination::LastTrack ? tracks.back() : nullptr};
  const auto dropped = askDropped(mime, interval, ctx);
  if(dropped.empty() || (to == Destination::LastTrack && !last))
    return true;
  auto length = TimeVal::zero();
  for(const auto& d : dropped)
    length += d.clipLength();

  Scenario::Command::Macro macro{new Command::DropInTrack, ctx};
  // As for a process
  if(interval.processes.empty())
    macro.resizeInterval(interval, date + length);
  std::vector<TrackClip*> clips;
  switch(to)
  {
    case Destination::LastTrack:
      clips = Track::drop(
          macro, *last, roomFor(*last, length, interval.duration.defaultDuration()),
          dropped);
      break;
    case Destination::TrackForEach:
      clips = dropOnTracks(macro, interval, date, dropped);
      break;
    default:
      clips
          = Track::drop(macro, Launcher::createTrack(macro, interval), date, dropped);
      break;
  }
  if(clips.empty())
    return true;
  macro.showRack(interval);
  macro.commit();

  Selection selected;
  for(const auto clip : clips)
    selected.append(*clip);
  score::SelectionDispatcher{ctx.selectionStack}.select(selected);
  return true;
}

std::optional<Scenario::IntervalFileDrop::BoxContent> DropFilesInTracks::inNewBox(
    const score::DocumentContext& ctx, const QObject& receiver,
    const QMimeData& mime) const
{
  auto& settings = ctx.app.settings<Settings::Model>();
  const auto setting = settings.getDroppedFiles();
  const Settings::DroppedFilesChoices choices;
  // There is no track yet in a new box
  if(setting == choices.process || setting == choices.askWithTracks
     || !isMedia(mime, ctx))
    return std::nullopt;

  const QPointer alive{&receiver};
  auto to = setting == choices.trackForEach ? Destination::TrackForEach
                                            : Destination::NewTrack;
  if(setting == choices.ask)
  {
    to = askDestination(mime, ctx, settings);
    if(to == Destination::Process)
      return std::nullopt;
    if(to == Destination::Nothing || !alive)
      return BoxContent{};
  }

  auto dropped = askDropped(mime, receiver, ctx);
  if(dropped.empty())
    return BoxContent{};
  auto length = TimeVal::zero();
  for(const auto& d : dropped)
    length += d.clipLength();
  const auto name = dropped.size() == 1 ? dropped.front().name : QString{};
  return BoxContent{
      length, name,
      [to, dropped = std::move(dropped)](
          Scenario::Command::Macro& macro, const Scenario::IntervalModel& box) {
    Selection made;
    const auto clips
        = to == Destination::TrackForEach
              ? dropOnTracks(macro, box, TimeVal::zero(), dropped)
              : Track::drop(
                    macro, Launcher::createTrack(macro, box), TimeVal::zero(), dropped);
    for(const auto clip : clips)
      made.append(*clip);
    return made;
  }};
}

DropClipsInScenario::DropClipsInScenario()
{
  m_acceptableMimeTypes.push_back(clipsMimeType);
}

bool DropClipsInScenario::drop(
    const Scenario::ScenarioPresenter& pres, QPointF pos, const QMimeData& mime)
{
  if(!mime.hasFormat(clipsMimeType))
    return false;
  const auto& ctx = pres.context().context;
  const auto pt = pres.toScenarioPoint(pos);

  Scenario::Command::Macro macro{new Command::DropInTrack, ctx};
  auto& interval = macro.createBox(
      pres.model(), pt.date, pt.date + TimeVal::fromMsecs(1000.), pt.y);
  const auto tracks = Launcher::toTracks(
      macro, interval, readJson(mime.data(clipsMimeType)), TimeVal::zero());
  if(tracks.empty())
    return true;

  TimeVal end{};
  for(const auto track : tracks)
    for(const auto& clip : track->clips)
      end = std::max(end, clip.end());
  if(end > TimeVal::zero())
    macro.resizeInterval(interval, end);
  macro.showRack(interval);
  macro.commit();
  return true;
}
}
