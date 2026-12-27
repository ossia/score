#include "TrackPresenter.hpp"

#include <Process/Dataflow/NodeItem.hpp>
#include <Process/Process.hpp>

#include <Scenario/Application/Menus/MusicalPosition.hpp>
#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Application/TakeHost.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Metadata/ChangeElementColor.hpp>
#include <Scenario/Commands/Metadata/ChangeElementName.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Palette/Tool.hpp>

#include <Clips/ClipPorts.hpp>
#include <Clips/Launcher/Performance.hpp>
#include <Clips/Track/Copy.hpp>
#include <Clips/Track/Drop.hpp>
#include <Clips/Track/TrackLayer.hpp>
#include <Clips/Track/TrackModel.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/Skin.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/selection/SelectionStack.hpp>
#include <score/tools/ProjectClipboard.hpp>
#include <score/tools/Bind.hpp>
#include <score/tools/GainScale.hpp>

#include <core/document/Document.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/math.hpp>

#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QGraphicsScene>
#include <QMenu>
#include <QMimeData>
#include <QTimer>

#include <Magnetism/MagnetismAdjuster.hpp>

#include <cmath>
#include <wobjectimpl.h>
W_OBJECT_IMPL(Clips::Track::Presenter)

namespace Clips::Track
{
namespace
{
constexpr double drag_distance = 3.;
constexpr double snap_distance = 10.;

std::vector<RowItem> itemsOf(const Model& track)
{
  std::vector<RowItem> res;
  res.reserve(track.clips.size());
  for(const auto& clip : track.clips)
    res.push_back(rowItem(clip.placement(), clip.id().val(), &clip));
  return res;
}

const Model& trackOf(const TrackClip& clip)
{
  return *safe_cast<const Model*>(clip.parent());
}

Launcher::CellIndex launcherCell(const Launcher::View& view, QPointF pos)
{
  const auto at = view.nearest(pos);
  return {
      std::clamp(at.lane, 0, int(view.launcher().lanes().size())), std::max(at.row, 0)};
}

rapidjson::Document clipboard(const score::DocumentContext& ctx)
{
  return readJson(score::CopiedObjects{ctx}->text().toUtf8());
}

//! Nothing when there is no saying before the drop, or too much to read
std::optional<TimeVal> lengthOf(const QMimeData& mime, const score::DocumentContext& ctx)
{
  constexpr int most_files = 8;
  if(mime.hasFormat(clipsMimeType))
    return copiedLength(readJson(mime.data(clipsMimeType)));
  const auto urls = mime.urls();
  if(urls.size() > most_files)
    return std::nullopt;
  // Those can ask how to read the file
  const auto& handlers = ctx.app.interfaces<Process::ProcessDropHandlerList>();
  if(ossia::any_of(urls, [&](const QUrl& url) {
       return ossia::any_of(
           handlers.candidates(score::FilePath{url.toLocalFile()}),
           [](const auto* handler) { return handler->onlyDropsPaths(); });
     }))
    return std::nullopt;
  std::optional<TimeVal> res;
  for(const auto& d : Scenario::droppedProcesses(mime, ctx, {}))
    res = res.value_or(TimeVal::zero()) + d.clipLength();
  return res;
}

//! Behind another process of the same slot, it is not there to be used.
bool isUsable(const QGraphicsItem& item, const QGraphicsItem& from)
{
  return item.isVisible() && (&item == &from || item.opacity() == 1.);
}

bool isAt(const QGraphicsItem& item, QPointF scenePos)
{
  const auto pos = item.mapFromScene(scenePos);
  return item.boundingRect().contains(pos)
         && (!item.isClipped() || item.clipPath().contains(pos));
}
}

Presenter::Presenter(
    const Model& track, View* view, const Process::Context& ctx, QObject* parent)
    : LayerPresenter{track, view, ctx, parent}
    , m_track{track}
    , m_view{view}
    , m_edit{ctx, [this] {
  if(editing())
  {
    m_edit.commit();
    cancel();
  }
}}
{
  connect(view, &View::pressed, this, &Presenter::on_pressed);
  connect(view, &View::moved, this, &Presenter::on_moved);
  connect(view, &View::released, this, &Presenter::on_released);
  connect(view, &View::doubleClicked, this, &Presenter::on_doubleClicked);
  connect(view, &View::hovered, this, [this](QPointF pos) {
    m_last = pos;
    if(splitsOnClick() && m_view->hit(pos).clip)
      m_view->setCursor(Qt::CrossCursor);
    showCut(QApplication::keyboardModifiers() & Qt::ShiftModifier);
  });
  connect(view, &View::unhovered, this, &Presenter::hideCut);
  {
    auto& tools = ctx.app.guiApplicationPlugin<Scenario::ScenarioApplicationPlugin>()
                      .editionSettings();
    // Shift
    con(tools, &Scenario::EditionSettings::lockModeChanged, this,
        [this](LockMode mode) { showCut(mode == LockMode::Constrained); });
    con(tools, &Scenario::EditionSettings::toolChanged, this, [this] {
      showCut(QApplication::keyboardModifiers() & Qt::ShiftModifier);
    });
  }
  connect(view, &View::keyPressed, this, &Presenter::on_key);
  connect(view, &View::dragEnter, this, [this](QPointF pos, const QMimeData& mime) {
    m_dropLength.reset();
    m_dropped = &mime;
    // How long it is takes reading the files: not for those which only pass by.
    m_readDropped.start(100);
    on_drag(pos, mime);
  });
  m_readDropped.setSingleShot(true);
  connect(&m_readDropped, &QTimer::timeout, this, [this] {
    if(!m_view->drop() || !m_dropped)
      return;
    m_dropLength = lengthOf(*m_dropped, m_context.context);
    on_drag(m_droppedAt, *m_dropped);
  });
  connect(view, &View::dragMove, this, &Presenter::on_drag);
  connect(view, &View::dropReceived, this, &Presenter::on_drop);
  connect(view, &View::ungrabbed, this, [this] {
    if(editing())
      cancel();
  });
  connect(view, &View::rightPressed, this, [this](QPointF pos) {
    if(editing())
      cancel();
    m_last = pos;
    requestFocus();
    m_selectedBefore = m_context.context.selectionStack.currentSelection();
    if(auto clip = m_view->hit(pos).clip; clip && !clip->selection.get())
      select(std::vector{clip});
    else if(selectedClips().empty())
      select(std::vector<TrackClip*>{});
  });

  con(track, &Model::clipsChanged, view, [view] {
    view->layoutChanged();
    view->showHelp();
  });
  con(track.metadata(), &score::ModelMetadata::ColorChanged, view,
      [view] { view->update(); });
  con(track, &Model::contentsChanged, view, [view] {
    view->update();
    view->showHelp();
  });
  con(ctx.selectionStack, &score::SelectionStack::currentSelectionChanged, view, [view] {
    if(const auto& clip = view->picked().clip; clip && !clip->selection.get())
      view->setPicked({});
    view->update();
  });

  // In a slot, the interval shows them, as they can go over its end
  if(const auto node = view->parentItem(); node && node->type() == Process::NodeItem::Type)
  {
    auto& live = Process::LiveTakes::instance();
    con(live, &Process::LiveTakes::added, this, &Presenter::showTake);
    con(live, &Process::LiveTakes::removed, this, [this](const Process::LiveTake* take) {
      std::erase_if(m_takes, [take](const auto& span) {
        if(span && span->take() != take)
          return false;
        delete span.data();
        return true;
      });
    });
    std::ranges::for_each(live.takes(), [this](auto* take) { showTake(take); });
  }
}

Presenter::~Presenter()
{
  hideCut();
  if(editing())
  {
    m_edit.commit();
    cancel();
  }
}

void Presenter::setWidth(qreal width, qreal)
{
  m_view->setWidth(width);
}

void Presenter::setHeight(qreal height)
{
  m_view->setHeight(height);
  layoutTakes();
}

std::optional<std::pair<double, double>>
Presenter::takeRow(const TimeVal& start, const TimeVal& end) const
{
  return m_view->rowOfNew(start, end);
}

void Presenter::showTake(Process::LiveTake* take)
{
  if(take->host != &m_track)
    return;
  auto span = new Process::LiveTakeSpan{*take, m_view};
  m_takes.push_back(span);
  connect(take, &Process::LiveTake::changed, this, [this] { layoutTakes(); });
  layoutTakes();
}

void Presenter::layoutTakes()
{
  for(const auto& span : m_takes)
    if(const auto take = span ? span->take() : nullptr)
    {
      const auto [top, height]
          = m_view->rowOfNew(TimeVal{take->start}, TimeVal{take->end});
      span->setGeometry(m_view->zoomRatio(), top, height);
    }
}

void Presenter::putToFront()
{
  m_view->setOpacity(1.);
}

void Presenter::putBehind()
{
  m_view->setOpacity(0.2);
}

void Presenter::on_zoomRatioChanged(ZoomRatio ratio)
{
  m_view->setZoomRatio(ratio);
  layoutTakes();
}

void Presenter::parentGeometryChanged() { }

bool Presenter::edits(const QObject& selected) const
{
  for(const QObject* o = &selected; o; o = o->parent())
    if(const auto clip = qobject_cast<const TrackClip*>(o);
       clip && trackOf(*clip).parent() == m_track.parent())
      return true;
  return LayerPresenter::edits(selected);
}

std::vector<TrackClip*> Presenter::selectedClips() const
{
  std::vector<TrackClip*> res;
  for(const auto& obj : m_context.context.selectionStack.currentSelection())
    if(auto clip = qobject_cast<const TrackClip*>(obj.data()))
      if(clip->parent()->parent() == m_track.parent())
        res.push_back(const_cast<TrackClip*>(clip));
  ossia::sort(
      res, [](auto* lhs, auto* rhs) { return lhs->start() < rhs->start(); });
  return res;
}

std::vector<std::pair<const Model*, ClipIds>> Presenter::selectedIds() const
{
  std::vector<std::pair<const Model*, ClipIds>> res;
  for(auto clip : selectedClips())
  {
    const auto track = &trackOf(*clip);
    auto it = ossia::find_if(res, [&](const auto& t) { return t.first == track; });
    if(it == res.end())
      it = res.insert(res.end(), {track, {}});
    it->second.push_back(clip->id());
  }
  return res;
}

void Presenter::select(const std::vector<TrackClip*>& clips)
{
  Selection s;
  for(auto clip : clips)
    s.append(*clip);
  // Not what was selected elsewhere: the next key is about the track.
  if(clips.empty())
    s.append(m_track);
  score::SelectionDispatcher{m_context.context.selectionStack}.select(s);
}

bool Presenter::hasKeys() const
{
  const auto scene = m_view->scene();
  return scene && scene->focusItem() == m_view;
}

void Presenter::select(const ClipRefs& refs)
{
  std::vector<TrackClip*> clips;
  clips.reserve(refs.size());
  for(const auto& [track, id] : refs)
    clips.push_back(&track->clips.at(id));
  select(clips);
}

bool Presenter::snaps() const
{
  return m_ctrlCopies || !(QApplication::keyboardModifiers() & Qt::ControlModifier);
}

double Presenter::pixelsBetween(TimeVal a, TimeVal b) const
{
  return std::abs((a - b).toPixelsRaw(m_view->zoomRatio()));
}

std::optional<TimeVal> Presenter::clipEdge(TimeVal date) const
{
  std::optional<TimeVal> best;
  double distance = snap_distance;
  const auto moves = [&](const TrackClip& clip) {
    return m_gesture != Gesture::Copy
           && ossia::any_of(m_grabbed, [&](const auto& g) { return g.clip == &clip; });
  };
  for(const auto& clip : m_track.clips)
    for(const TimeVal candidate : {clip.start(), clip.end()})
      if(const double d = pixelsBetween(candidate, date); d < distance && !moves(clip))
      {
        distance = d;
        best = candidate;
      }
  return best;
}

TimeVal Presenter::onGrid(TimeVal date) const
{
  auto& magnetism = (Process::MagnetismAdjuster&)
                        m_context.context.app.interfaces<Process::MagnetismAdjuster>();
  const auto to = magnetism.closestPosition(&m_track, date);
  magnetism.showLine(&m_track, to);
  return to.time;
}

TimeVal Presenter::onEdge(TimeVal date) const
{
  auto& magnetism = (Process::MagnetismAdjuster&)
                        m_context.context.app.interfaces<Process::MagnetismAdjuster>();
  magnetism.showLine(&m_track, {date, true});
  return date;
}

TimeVal Presenter::nearFade(TimeVal date) const
{
  if(!snaps())
    return date;
  constexpr double reach = 4.;
  auto best = date;
  double distance = reach;
  for(const auto& clip : m_track.clips)
  {
    if(ossia::any_of(m_grabbed, [&](const auto& g) { return g.clip == &clip; }))
      continue;
    const auto& s = clip.clip().settings();
    for(const TimeVal candidate :
        {clip.start(), clip.start() + s.fadeIn, clip.end() - s.fadeOut, clip.end()})
      if(const double d = pixelsBetween(candidate, date); d < distance)
      {
        distance = d;
        best = candidate;
      }
  }
  return best;
}

TimeVal Presenter::snap(TimeVal date) const
{
  return snaps() ? snapped(date) : date;
}

TimeVal Presenter::snapped(TimeVal date) const
{
  const auto edge = clipEdge(date);
  return edge ? onEdge(*edge) : onGrid(date);
}

TimeVal Presenter::barAt(TimeVal date) const
{
  const auto metrics = Scenario::closestParentWithMusicalMetrics(
      qobject_cast<const Scenario::IntervalModel*>(m_track.parent()));
  ossia::time_signature sig{4, 4};
  if(metrics.parent)
    sig = Scenario::musicalPosition(
              metrics.parent->timeSignatureMap(), date + metrics.delta)
              .signature;
  return Scenario::barLength(sig);
}

TimeVal Presenter::snap(const std::vector<TimeVal>& dates, TimeVal delta) const
{
  if(!snaps())
    return delta;
  std::optional<TimeVal> best;
  TimeVal to;
  for(const auto& d : dates)
    if(const auto edge = clipEdge(d + delta))
      if(!best || std::abs((*edge - d - delta).impl) < std::abs((*best - delta).impl))
      {
        best = *edge - d;
        to = *edge;
      }
  if(best)
    onEdge(to);
  return best ? *best : onGrid(dates.front() + delta) - dates.front();
}

void Presenter::toggle(TrackClip& clip)
{
  auto clips = selectedClips();
  if(auto it = ossia::find(clips, &clip); it != clips.end())
    clips.erase(it);
  else
    clips.push_back(&clip);
  select(clips);
}

void Presenter::begin(Gesture gesture)
{
  m_gesture = gesture;
  m_grabbed.clear();
  m_stacks.clear();
  m_shift = 0;
  m_refused = false;
  m_shown = shown();
  m_rows = rows(*m_view, m_shown.tracks);
  if(gesture == Gesture::Area)
    return;
  const auto grab = [&](TrackClip& clip) {
    m_grabbed.push_back({&clip, clip.placement()});
    const auto track = &trackOf(clip);
    if(ossia::none_of(m_stacks, [&](const auto& s) { return s.first == track; }))
      m_stacks.emplace_back(track, itemsOf(*track));
  };
  // Two clips, whatever else is selected
  if(m_other)
    grab(*m_other);
  else if(m_main->selection.get())
    for(auto clip : selectedClips())
      if(clip != m_main)
        grab(*clip);
  grab(*m_main);
}

void Presenter::on_pressed(QPointF pos)
{
  if(editing())
    cancel();
  m_origin = m_last = pos;
  m_dragging = false;
  m_toggled = false;
  m_ctrlPressed = false;
  m_selectedBefore.reset();

  const auto modifiers = QApplication::keyboardModifiers();
  const auto [clip, part, other] = m_view->hit(pos, modifiers & Qt::ShiftModifier);
  m_main = clip;
  m_part = part;
  m_other = other;
  m_shiftBends = false;
  m_view->setPicked({clip, clip ? fadePoint(part) : FadePoint::None});
  if(clip && splitsOnClick())
  {
    m_view->setPicked({});
    m_main = nullptr;
    if(!clip->selection.get())
      select(std::vector{clip});
    splitUnderMouse(clip);
    return;
  }
  if(!clip)
  {
    if(!(modifiers & Qt::ShiftModifier) || selectedClips().empty())
      select(std::vector<TrackClip*>{});
    begin(Gesture::Area);
    return;
  }

  if((modifiers & Qt::ShiftModifier) && fadePoint(part) != FadePoint::None)
    m_shiftBends = true;
  else if(modifiers & Qt::ShiftModifier)
  {
    toggle(*clip);
    m_toggled = true;
    if(!clip->selection.get())
      return;
  }
  else if(modifiers & Qt::ControlModifier)
    m_ctrlPressed = true;
  else if(!clip->selection.get())
    select(std::vector{clip});

  switch(part)
  {
    case Part::Loop:
      m_main = nullptr;
      return toggleLoop(*clip);
    case Part::Start:
      return begin(Gesture::TrimStart);
    case Part::End:
      return begin(Gesture::TrimEnd);
    case Part::FadeIn:
    case Part::FadeOut:
    case Part::FadeInBend:
    case Part::FadeOutBend:
    case Part::Volume:
    case Part::CrossStart:
    case Part::Cross:
    case Part::CrossEnd:
      return begin(Gesture::Fade);
    case Part::Body:
      if(modifiers & Qt::AltModifier)
        return begin(Gesture::Slip);
      m_ctrlCopies = modifiers & Qt::ControlModifier;
      m_delta = TimeVal::zero();
      return begin(m_ctrlCopies ? Gesture::Copy : Gesture::Move);
    case Part::Nothing:
      return;
  }
}

void Presenter::on_moved(QPointF pos)
{
  m_last = pos;
  if(!editing())
    return;
  if(!m_dragging && (pos - m_origin).manhattanLength() < drag_distance)
    return;
  const bool begins = !std::exchange(m_dragging, true);
  if(m_gesture == Gesture::Area)
  {
    const auto area = QRectF{m_origin, pos}.normalized();
    for(const auto& row : m_rows)
      if(row)
        row->setSelectionArea(
            m_view->mapRectToItem(row, area) & row->boundingRect());
    return;
  }
  // It may have been removed meanwhile, by a script for instance
  if(!m_main || ossia::any_of(m_grabbed, [](const auto& g) { return !g.clip; }))
    return cancel();
  if(begins && !m_main->selection.get())
    select(std::vector{m_main.data()});
  if(begins && m_gesture == Gesture::Move)
    for(const auto& row : m_rows)
      if(row)
      {
        ClipIds moving;
        for(const auto& g : m_grabbed)
          if(&trackOf(*g.clip) == &row->track())
            moving.push_back(g.clip->id());
        row->setMoving(moving);
      }
  apply(pos);
}

void Presenter::showGhosts(QPointF pos, TimeVal delta)
{
  auto launcher = leaves() ? nullptr : launcherUnder(pos);
  if(m_launcher && m_launcher != launcher)
    m_launcher->setGhosts({});
  m_launcher = launcher;
  if(launcher)
  {
    const auto at = launcherCell(*launcher, m_view->mapToItem(launcher, pos));
    const auto tracks = grabbedByRow().second;
    std::vector<Launcher::CellIndex> cells;
    cells.reserve(tracks.size());
    for(std::size_t i = 0, first = 0; i < tracks.size(); i++)
    {
      if(tracks[i] != tracks[first])
        first = i;
      cells.push_back({at.lane + tracks[i], at.row + int(i - first)});
    }
    launcher->setGhosts(std::move(cells));
  }
  m_refused = leaves() && ossia::any_of(m_grabbed, [&](const auto& g) {
    const auto row = target(*g.clip);
    return !row
           || (m_gesture == Gesture::Move && !EditBuilder::canMove(*g.clip, row->track()));
  });
  const bool shown = !m_refused && !launcher
                     && (leaves() || m_gesture == Gesture::Copy);
  const auto show = [&](View* row) {
    if(!row)
      return;
    std::vector<Placement> ghosts;
    if(shown)
      for(const auto& g : m_grabbed)
        if(target(*g.clip) == row)
        {
          ghosts.push_back(g.placement);
          ghosts.back().start = g.placement.start + delta;
        }
    row->setGhosts(std::move(ghosts), row == m_landing ? m_place : DropPlace{});
  };
  for(const auto& row : m_rows)
    show(row);
  for(const auto& row : m_away)
    show(row);
  for(const auto* rows : {&m_away, &m_rows})
    for(const auto& row : *rows)
      if(row)
        row->setLanding(row == m_landing && !launcher && !m_refused);
  if(m_refused)
    m_view->setCursor(Qt::ForbiddenCursor);
  else
    m_view->unsetCursor();
}

void Presenter::apply(QPointF pos)
{
  TimeVal raw = m_view->date(pos.x()) - m_view->date(m_origin.x());
  const auto& main = m_grabbed.back().placement;
  EditBuilder edit{m_context.context};
  const auto placeAll = [&](auto&& change) {
    for(const auto& [clip, before] : m_grabbed)
    {
      auto p = before;
      change(p, *clip);
      edit.place(*clip, p);
    }
  };

  if(m_gesture == Gesture::Move || m_gesture == Gesture::Copy)
    locate(pos);
  // Straight up or down: at the same date, even off the grid
  const double across = std::abs(pos.x() - m_origin.x());
  const bool straight
      = across < drag_distance
        && (leaves() || std::abs(pos.y() - m_origin.y()) > across);
  if(straight)
    raw = TimeVal::zero();
  // It stays in sight, for the mouse to take it again
  const auto moved = [&] {
    if(straight)
      return raw;
    const auto by = snap({main.start, main.end()}, raw);
    if(!m_away.empty())
      return by;
    const auto last = m_view->date(m_view->boundingRect().width() - drag_distance);
    return std::min(by, std::max(last - main.start, TimeVal::zero()));
  };
  const auto notBeforeZero = [&](TimeVal delta) {
    for(const auto& g : m_grabbed)
      delta = std::max(delta, TimeVal::zero() - g.placement.start);
    return delta;
  };
  // The other interval may start at another date
  const auto thereFrom = [&](TimeVal delta) {
    if(!m_away.empty() && m_away.front())
      delta = delta + m_view->date(m_view->mapToItem(m_away.front(), QPointF{}).x());
    return notBeforeZero(delta);
  };

  switch(m_gesture)
  {
    case Gesture::Move: {
      const TimeVal by = moved();
      const TimeVal delta = notBeforeZero(by);
      placeAll([&](Placement& p, const TrackClip&) { p.start = p.start + delta; });

      m_delta = thereFrom(by);
      land(pos);
      showGhosts(pos, m_delta);
      const auto rows = leaves() ? std::nullopt : rowsUp(pos);
      const int up = rows.value_or(0);
      auto place = leaves() ? DropPlace{} : m_place;
      if(rows && place.clip != Id<TrackClip>{})
        place = {};
      // The rows are only made at the end
      if(m_ending)
        restackGrabbed(edit, place, up);
      else
        for(const auto& row : m_rows)
          if(row)
            row->setMovingTo(place, row == m_view ? up : 0);
      m_edit.update<Command::MoveClips>(edit);
      break;
    }
    case Gesture::Copy: {
      m_ctrlCopies = m_ctrlCopies
                     && QApplication::keyboardModifiers() & Qt::ControlModifier;
      m_delta = thereFrom(moved());
      land(pos);
      showGhosts(pos, m_delta);
      break;
    }
    case Gesture::Slip:
      if(!(QApplication::keyboardModifiers() & Qt::ControlModifier))
        for(const auto& [clip, before] : m_grabbed)
          raw = withinContent(clip->clip(), before.settings, raw);
      placeAll([&](Placement& p, const TrackClip& clip) {
        p.settings = slipped(p.settings, raw, clip.clip());
      });
      m_edit.update<Command::SlipClips>(edit);
      break;
    case Gesture::TrimStart: {
      TimeVal delta = snap({main.start}, raw);
      if(delta >= main.settings.length)
        delta = raw;
      placeAll([&](Placement& p, const TrackClip& clip) {
        p = trimmedStart(p, p.start + delta, clip.clip());
      });
      restackGrabbed(edit, {}, 0);
      m_edit.update<Command::TrimClips>(edit);
      break;
    }
    case Gesture::TrimEnd: {
      TimeVal delta = snap({main.end()}, raw);
      if(delta + main.settings.length <= TimeVal::zero())
        delta = raw;
      placeAll([&](Placement& p, const TrackClip&) {
        p = trimmedEnd(p, p.end() + delta);
      });
      restackGrabbed(edit, {}, 0);
      m_edit.update<Command::TrimClips>(edit);
      break;
    }
    case Gesture::Fade:
      applyFade(edit, pos, raw);
      break;
    case Gesture::None:
    case Gesture::Area:
      break;
  }
}

void Presenter::applyFade(EditBuilder& edit, QPointF pos, TimeVal raw)
{
  const auto& main = m_grabbed.back().placement;
  const auto& s = main.settings;
  const auto line = m_view->fadeLine(*m_main, s);
  if(!line)
    return;
  const double down = pos.y() - m_origin.y();
  const auto show = [&](const QString& value) {
    for(const auto& row : m_rows)
      if(row)
        row->setFading(View::Fading{m_part, m_main.data(), value});
  };
  const auto by = [&](TimeVal from) { return nearFade(from + raw) - from; };

  if(m_other)
  {
    const auto& before = m_grabbed.front().placement;
    auto out = before, in = main;
    switch(m_part)
    {
      case Part::CrossStart:
        moveCrossfade(out, in, m_main->clip(), by(main.start), TimeVal::zero());
        break;
      case Part::CrossEnd:
        moveCrossfade(out, in, m_main->clip(), TimeVal::zero(), by(before.end()));
        break;
      default: {
        const double bend = line->bend(FadePoint::InBend, down);
        in.settings = dragged(in.settings, {.point = FadePoint::InBend, .bend = bend});
        out.settings
            = dragged(out.settings, {.point = FadePoint::OutBend, .bend = bend});
        if(std::abs(pos.x() - m_origin.x()) >= drag_distance)
        {
          const auto delta = by(main.start);
          moveCrossfade(out, in, m_main->clip(), delta, delta);
        }
        break;
      }
    }
    edit.place(*m_other, out);
    edit.place(*m_main, in);
    m_edit.update<Command::FadeClips>(edit);
    show(
        m_part == Part::Cross ? QString{} : in.settings.fadeIn.toString());
    return;
  }

  FadeDrag drag{.point = fadePoint(m_part)};
  switch(drag.point)
  {
    case FadePoint::None:
      return;
    case FadePoint::In:
      drag.time = by(main.start + s.fadeIn);
      break;
    case FadePoint::Out:
      drag.time = by(main.end() - s.fadeOut);
      break;
    case FadePoint::InBend:
    case FadePoint::OutBend:
      drag.bend = line->bend(drag.point, down);
      break;
    case FadePoint::Volume:
      drag.gain = -down / line->area().height();
      break;
  }
  for(const auto& [clip, before] : m_grabbed)
  {
    if(!clip->clip().canFade())
      continue;
    auto p = before;
    p.settings = dragged(p.settings, drag);
    edit.place(*clip, p);
  }
  const auto now = dragged(s, drag);
  switch(drag.point)
  {
    case FadePoint::Volume:
      m_edit.update<Command::SetClipsGain>(edit);
      show(score::gainToText(now.gain));
      break;
    case FadePoint::In:
      m_edit.update<Command::FadeClips>(edit);
      show(now.fadeIn.toString());
      break;
    case FadePoint::Out:
      m_edit.update<Command::FadeClips>(edit);
      show(now.fadeOut.toString());
      break;
    default:
      m_edit.update<Command::FadeClips>(edit);
      show({});
      break;
  }
}

void Presenter::resetFade(const Hit& hit)
{
  EditBuilder edit{m_context.context};
  if(hit.other)
  {
    auto out = hit.other->placement(), in = hit.clip->placement();
    const bool bends = hit.part == Part::Cross;
    out.settings
        = withFirstValue(out.settings, bends ? FadePoint::OutBend : FadePoint::Out);
    in.settings = withFirstValue(in.settings, bends ? FadePoint::InBend : FadePoint::In);
    edit.place(*hit.other, out);
    edit.place(*hit.clip, in);
  }
  else
  {
    const auto point = fadePoint(hit.part);
    auto clips = selectedClips();
    if(!hit.clip->selection.get())
      clips = {hit.clip};
    for(const auto clip : clips)
    {
      if(!clip->clip().canFade())
        continue;
      auto p = clip->placement();
      p.settings = withFirstValue(p.settings, point);
      edit.place(*clip, p);
    }
  }
  auto res = edit.finish();
  if(res.empty() || res.changesNothing())
    return;
  const CommandDispatcher<> disp{m_context.context.commandStack};
  if(hit.part == Part::Volume)
    disp.submit(new Command::SetClipsGain{std::move(res)});
  else
    disp.submit(new Command::FadeClips{std::move(res)});
}

void Presenter::on_released(QPointF pos)
{
  const auto gesture = std::exchange(m_gesture, Gesture::None);
  if(gesture == Gesture::Area)
  {
    if(m_dragging)
    {
      const auto area = QRectF{m_origin, pos}.normalized();
      std::vector<TrackClip*> clips;
      for(const auto& row : m_rows)
      {
        if(!row)
          continue;
        const auto part = m_view->mapRectToItem(row, area);
        if(part.top() < row->height() && part.bottom() > 0.)
          for(auto clip : row->clipsIn(part))
            clips.push_back(clip);
      }
      if(QApplication::keyboardModifiers() & Qt::ShiftModifier)
        for(auto clip : selectedClips())
          if(!ossia::contains(clips, clip))
            clips.push_back(clip);
      select(clips);
    }
    cancel();
    return;
  }

  if(!m_dragging && (m_ctrlPressed || m_shiftBends) && m_main)
    toggle(*m_main);
  else if(!m_dragging && !m_toggled && m_main && gesture == Gesture::Move)
    select(std::vector{m_main.data()});

  if(const QPointer<Launcher::View> launcher = m_launcher; launcher && m_dragging)
  {
    const auto [clips, rows] = grabbedByRow();
    cancel();
    if(launcher && !clips.empty())
      copyTo(*launcher, pos, clips, rows);
    return;
  }

  if(gesture == Gesture::Copy)
  {
    const bool copies = m_dragging && !m_refused
                        && (leaves() || m_delta != TimeVal::zero());
    if(copies)
      copyGrabbed(m_delta);
    cancel();
    return;
  }

  if(gesture == Gesture::Move && m_dragging && !leaves())
  {
    m_gesture = gesture;
    m_ending = true;
    apply(pos);
    m_ending = false;
  }
  if(gesture == Gesture::Move && leaves())
  {
    m_edit.revert();
    if(!m_refused)
      moveGrabbed(m_delta);
  }
  m_edit.commit();
  cancel();
}

void Presenter::cancel()
{
  m_gesture = Gesture::None;
  m_ctrlCopies = false;
  if(m_launcher)
    m_launcher->setGhosts({});
  m_launcher = nullptr;
  for(const auto& row : m_rows)
  {
    if(!row)
      continue;
    row->setSelectionArea({});
    row->setGhosts({});
    row->setMoving({});
    row->setLanding(false);
    row->setFading({});
  }
  m_rows.clear();
  m_shown = {};
  for(const auto& row : m_away)
    if(row)
    {
      row->setGhosts({});
      row->setLanding(false);
    }
  m_away.clear();
  if(std::exchange(m_refused, false))
    m_view->unsetCursor();
  m_shift = 0;
  m_edit.revert();
}

Presenter::Shown Presenter::shown() const
{
  Shown res;
  auto scene = m_view->scene();
  if(!scene)
  {
    res.tracks.push_back(m_view);
    return res;
  }
  for(auto item : scene->items())
  {
    if(auto track = dynamic_cast<View*>(item))
      res.tracks.push_back(track);
    else if(auto launcher = dynamic_cast<Launcher::View*>(item))
      res.launchers.push_back(launcher);
  }
  return res;
}

std::vector<QPointer<View>>
Presenter::rows(View& from, const std::vector<QPointer<View>>& tracks)
{
  std::vector<QPointer<View>> res;
  for(const auto& view : tracks)
  {
    if(view && isUsable(*view, from)
       && view->track().parent() == from.track().parent()
       && (&view->track() != &from.track() || view == &from)
       && rowOf(res, view->track()) < 0)
      res.push_back(view);
  }
  ossia::sort(res, [](const auto& lhs, const auto& rhs) {
    return lhs->scenePos().y() < rhs->scenePos().y();
  });
  return res;
}

Launcher::View* Presenter::launcherUnder(QPointF pos) const
{
  if(m_view->boundingRect().contains(pos))
    return nullptr;
  const auto at = m_view->mapToScene(pos);
  for(const auto& view : m_shown.launchers)
    if(view && isUsable(*view, *m_view) && isAt(*view, at))
      return view;
  return nullptr;
}

void Presenter::copyTo(
    Launcher::View& view, QPointF pos, const std::vector<TrackClip*>& clips,
    const std::vector<int>& rows)
{
  const auto& launcher = view.launcher();
  JSONReader r;
  copyClips(r, clips, clips.front()->start(), rows);

  Scenario::Command::Macro macro{
      new Command::DropInLauncher, m_context.context};
  const auto ids = Launcher::pasteAt(
      macro, launcher, readJson(r.toByteArray()),
      launcherCell(view, m_view->mapToItem(&view, pos)));
  if(ids.empty())
    return;
  macro.commit();
  Selection s;
  for(const auto& id : ids)
    s.append(launcher.clips.at(id));
  score::SelectionDispatcher{m_context.context.selectionStack}.select(s);
}

std::pair<std::vector<TrackClip*>, std::vector<int>> Presenter::grabbedByRow() const
{
  std::vector<std::pair<int, TrackClip*>> clips;
  clips.reserve(m_grabbed.size());
  for(const auto& g : m_grabbed)
    if(g.clip)
      clips.emplace_back(std::max(rowOf(m_rows, trackOf(*g.clip)), 0), g.clip);
  ossia::sort(clips, [](const auto& lhs, const auto& rhs) {
    return std::pair{lhs.first, lhs.second->start()}
           < std::pair{rhs.first, rhs.second->start()};
  });
  std::pair<std::vector<TrackClip*>, std::vector<int>> res;
  for(const auto& [row, clip] : clips)
  {
    res.first.push_back(clip);
    res.second.push_back(row - clips.front().first);
  }
  return res;
}

int Presenter::rowOf(
    const std::vector<QPointer<View>>& rows, const Model& track) noexcept
{
  for(std::size_t i = 0; i < rows.size(); i++)
    if(rows[i] && &rows[i]->track() == &track)
      return int(i);
  return -1;
}

int Presenter::rowsTo(QPointF pos) const
{
  const int from = rowOf(m_rows, m_track);
  if(from < 0)
    return 0;
  for(std::size_t i = 0; i < m_rows.size(); i++)
    if(m_rows[i])
      if(const auto y = m_view->mapToItem(m_rows[i], pos).y();
         y >= 0. && y < m_rows[i]->height())
        return int(i) - from;
  return 0;
}

View* Presenter::elsewhere(QPointF pos) const
{
  if(m_view->boundingRect().contains(pos))
    return nullptr;
  const auto at = m_view->mapToScene(pos);
  for(const auto& view : m_shown.tracks)
    if(view && isUsable(*view, *m_view) && isAt(*view, at))
      return view->track().parent() == m_track.parent() ? nullptr : view.data();
  return nullptr;
}

void Presenter::locate(QPointF pos)
{
  const auto view = elsewhere(pos);
  if(view && rowOf(m_away, view->track()) >= 0)
  {
    m_shift = rowOf(m_away, view->track()) - rowOf(m_rows, m_track);
    return;
  }
  const auto away = std::exchange(
      m_away, view ? rows(*view, m_shown.tracks) : std::vector<QPointer<View>>{});
  m_shift = view ? rowOf(m_away, view->track()) - rowOf(m_rows, m_track) : rowsTo(pos);
  for(const auto& row : away)
    if(row && !ossia::contains(m_away, row))
    {
      row->setGhosts({});
      row->setLanding(false);
    }
}

View* Presenter::target(const TrackClip& clip) const
{
  const auto& to = m_away.empty() ? m_rows : m_away;
  const int from = rowOf(m_rows, trackOf(clip));
  return from >= 0 && ossia::valid_index(from + m_shift, to) ? to[from + m_shift].data()
                                                             : nullptr;
}

void Presenter::land(QPointF pos)
{
  m_landing = m_view;
  if(leaves())
    for(const auto* rows : {&m_away, &m_rows})
      for(const auto& row : *rows)
        if(row && row->boundingRect().contains(m_view->mapToItem(row, pos)))
          m_landing = row;
  m_place = m_landing->dropPlace(m_view->mapToItem(m_landing, pos));
  // Nothing is replaced, nor cut
  if(m_place.mode > DropMode::Below)
    m_place = {};
}

std::optional<int> Presenter::rowsUp(QPointF pos) const
{
  // Among those which it was with
  const auto stack
      = ossia::find_if(m_stacks, [&](const auto& s) { return s.first == &m_track; });
  if(stack == m_stacks.end() || m_view->height() <= 0.)
    return std::nullopt;
  auto items = stack->second;
  RowLayout{}(items);
  const auto it = ossia::find_if(
      items, [&](const auto& item) { return item.id == m_main->id().val(); });
  if(it == items.end() || it->rows < 2)
    return std::nullopt;
  return int(std::lround((m_origin.y() - pos.y()) * it->rows / m_view->height()));
}

void Presenter::restackGrabbed(EditBuilder& edit, const DropPlace& place, int rowsUp)
{
  std::vector<Restacked> moved;
  for(const auto& [track, before] : m_stacks)
  {
    auto items = before;
    moved.clear();
    for(const auto& g : m_grabbed)
      if(&trackOf(*g.clip) == track)
      {
        const auto from = rowItem(g.placement, g.clip->id().val());
        moved.push_back({from.id, from.start, from.end});
        const auto it = ossia::find_if(
            items, [&](const auto& item) { return item.id == from.id; });
        if(it == items.end())
          return;
        const auto layer = it->layer;
        *it = rowItem(edit.placement(*g.clip), from.id, g.clip);
        it->layer = layer;
      }

    int up = track == &m_track ? rowsUp : 0;
    if(place.mode != DropMode::Free && place.clip == Id<TrackClip>{})
      up = place.mode == DropMode::Above ? int(items.size()) : -int(items.size());
    restack(items, moved, up);

    for(const auto& item : items)
    {
      const auto it = track->clips.find(Id<TrackClip>{item.id});
      if(it == track->clips.end())
        continue;
      if(auto p = edit.placement(*it); p.layer != item.layer)
      {
        p.layer = item.layer;
        edit.place(*it, p);
      }
    }
    // Between two rows of others
    if(track == &m_track && place.clip != Id<TrackClip>{})
    {
      ClipIds ids;
      for(const auto& m : moved)
        ids.emplace_back(m.id);
      placeDropped(edit, *track, ids, place);
    }
  }
}

bool Presenter::restackSelected(EditBuilder& edit, int up) const
{
  bool passes = false;
  std::vector<Restacked> moved;
  for(const auto& [track, ids] : selectedIds())
  {
    auto items = itemsOf(*track);
    moved.clear();
    for(const auto& item : items)
      if(ossia::contains(ids, item.clip->id()))
        moved.push_back({item.id, item.start, item.end});
    if(!restack(items, moved, up))
      continue;
    passes = true;
    for(const auto& item : items)
      if(item.layer != item.clip->layer())
      {
        auto p = item.clip->placement();
        p.layer = item.layer;
        edit.place(*item.clip, p);
      }
  }
  return passes;
}

void Presenter::moveGrabbed(TimeVal delta)
{
  EditBuilder edit{m_context.context};
  ClipRefs moved;
  moved.reserve(m_grabbed.size());
  for(const auto& [clip, before] : m_grabbed)
  {
    const auto row = clip ? target(*clip) : nullptr;
    if(!row || !EditBuilder::canMove(*clip, row->track()))
      return;
    auto p = before;
    p.start = p.start + delta;
    moved.emplace_back(&row->track(), edit.move(*clip, row->track(), p));
  }
  placeLanded(edit, moved);
  CommandDispatcher<>{m_context.context.commandStack}.submit(
      new Command::MoveClips{edit.finish()});
  select(moved);
}

void Presenter::copyGrabbed(TimeVal delta)
{
  EditBuilder edit{m_context.context};
  ClipRefs copies;
  copies.reserve(m_grabbed.size());
  for(const auto& [clip, before] : m_grabbed)
  {
    if(!clip)
      continue;
    auto p = before;
    p.start = p.start + delta;
    const auto row = leaves() ? target(*clip) : nullptr;
    const auto& to = row ? row->track() : trackOf(*clip);
    copies.emplace_back(&to, edit.copy(*clip, to, p));
  }
  if(copies.empty())
    return;
  placeLanded(edit, copies);
  CommandDispatcher<>{m_context.context.commandStack}.submit(
      new Command::DuplicateClips{edit.finish()});
  select(copies);
}

void Presenter::placeLanded(EditBuilder& edit, const ClipRefs& clips) const
{
  placeAbove(edit, clips);
  if(!m_landing || m_place.mode == DropMode::Free)
    return;
  ClipIds there;
  for(const auto& [track, id] : clips)
    if(track == &m_landing->track())
      there.push_back(id);
  placeDropped(edit, m_landing->track(), there, m_place);
}

void Presenter::open(const TrackClip& clip)
{
  select(std::vector{const_cast<TrackClip*>(&clip)});
  if(auto doc = score::IDocument::try_get<Scenario::ScenarioDocumentPresenter>(
         m_context.context.document))
    doc->setDisplayedInterval(&clip.content());
}

void Presenter::on_doubleClicked(QPointF pos)
{
  if(splitsOnClick())
    return on_pressed(pos);
  const auto hit = m_view->hit(pos);
  const auto clip = hit.clip;
  if(clip && hit.part == Part::Loop)
  {
    cancel();
    toggleLoop(*clip);
  }
  else if(clip && (hit.other || fadePoint(hit.part) != FadePoint::None))
  {
    cancel();
    resetFade(hit);
  }
  else if(clip && !m_view->isOnTitle(*clip, pos))
  {
    on_pressed(pos);
  }
  else if(clip)
  {
    cancel();
    // The view is deleted while the interval is shown: not in its own event.
    QTimer::singleShot(0, clip, [ctx = QPointer{this}, clip = clip] {
      if(ctx)
        ctx->open(*clip);
    });
  }
  else
  {
    cancel();
    addEmptyClip(std::max(snap(m_view->date(pos.x())), TimeVal::zero()));
  }
}

void Presenter::renameTrack()
{
  if(const auto scene = m_view->scene())
    for(auto* item : scene->items())
      if(auto header = dynamic_cast<HeaderDelegate*>(item);
         header && &header->model() == &m_track && header->isVisible())
        return header->editName();
}

void Presenter::rename(const TrackClip& clip)
{
  m_view->rename(
      clip, [clip = QPointer{&clip},
             &stack = m_context.context.commandStack](const QString& name) {
    if(clip && !name.isEmpty() && name != clip->metadata().getName())
      CommandDispatcher<>{stack}.submit(
          new Scenario::Command::ChangeElementName<Scenario::IntervalModel>{
              clip->content(), name});
  });
}

void Presenter::splitAt(TimeVal date, const TrackClip* under)
{
  EditBuilder edit{m_context.context};
  auto selected = selectedIds();
  if(selected.empty() && under)
    selected.push_back({&m_track, {under->id()}});
  bool cut = false;
  for(const auto& [track, ids] : selected)
    for(const auto& id : ids)
      cut |= split(edit, *track, id, date).has_value();
  if(cut)
    CommandDispatcher<>{m_context.context.commandStack}.submit(
        new Command::SplitClips{edit.finish()});
}

void Presenter::splitUnderMouse(const TrackClip* clip)
{
  splitAt(cutDate(QApplication::keyboardModifiers() & Qt::ShiftModifier), clip);
}

TimeVal Presenter::cutDate(bool freely) const
{
  const auto date = m_view->date(m_last.x());
  return freely ? date : snapped(date);
}

void Presenter::showCut(bool freely)
{
  const auto clip = m_view->mouse() && !editing() && splitsOnClick()
                        ? m_view->hit(*m_view->mouse()).clip
                        : nullptr;
  if(!clip)
    return hideCut();

  View::Cut cut{.date = cutDate(freely)};
  std::vector<QPointer<View>> views{m_view};
  if(!clip->selection.get())
    cut.clip = clip->id();
  else if(selectedIds().size() > 1)
    views = rows();
  for(const auto& view : m_cut)
    if(view && !ossia::contains(views, view))
      view->setCut({});
  for(const auto& view : views)
    view->setCut(cut);
  m_cut = std::move(views);
}

void Presenter::hideCut()
{
  for(const auto& view : std::exchange(m_cut, {}))
    if(view)
      view->setCut({});
}

bool Presenter::splitsOnClick() const
{
  return m_context.context.app.guiApplicationPlugin<Scenario::ScenarioApplicationPlugin>()
             .editionSettings()
             .tool()
         == Scenario::Tool::Split;
}

void Presenter::duplicateSelected()
{
  ClipRefs from;
  for(auto clip : selectedClips())
    from.emplace_back(&trackOf(*clip), clip->id());
  if(from.empty())
    return;
  EditBuilder edit{m_context.context};
  const auto copies = duplicate(edit, from);
  placeAbove(edit, copies);
  CommandDispatcher<>{m_context.context.commandStack}.submit(
      new Command::DuplicateClips{edit.finish()});
  select(copies);
}

void Presenter::selectAlong(int by)
{
  const auto selected = selectedClips();
  const auto from
      = selected.empty() ? nullptr : by < 0 ? selected.front() : selected.back();
  std::vector<const TrackClip*> clips;
  const auto& track = from ? trackOf(*from) : m_track;
  clips.reserve(track.clips.size());
  for(const auto& clip : track.clips)
    clips.push_back(&clip);
  if(clips.empty())
    return;
  std::ranges::sort(clips, {}, [](const TrackClip* clip) {
    return std::pair{clip->start(), clip->id().val()};
  });
  const int last = int(clips.size()) - 1;
  const int to = from ? int(ossia::find(clips, from) - clips.begin()) + by
                      : (by < 0 ? last : 0);
  selectOnly(*clips[std::clamp(to, 0, last)], rows());
}

void Presenter::selectAcross(int by)
{
  const auto selected = selectedClips();
  const auto tracks = rows();
  const auto date = selected.empty() ? TimeVal::zero() : selected.front()->start();
  int row = rowOf(tracks, selected.empty() ? m_track : trackOf(*selected.front()));
  if(row < 0)
    return;
  while(ossia::valid_index(row += by, tracks))
  {
    const TrackClip* closest{};
    TimeVal away;
    for(const auto& clip : tracks[row]->track().clips)
    {
      const auto distance = std::max(
          {TimeVal::zero(), clip.start() - date, date - clip.end()});
      if(!closest || std::pair{distance, clip.start()} < std::pair{away, closest->start()})
      {
        closest = &clip;
        away = distance;
      }
    }
    if(closest)
      return selectOnly(*closest, tracks);
  }
}

void Presenter::selectOnly(
    const TrackClip& clip, const std::vector<QPointer<View>>& rows)
{
  select(std::vector{const_cast<TrackClip*>(&clip)});
  const int row = rowOf(rows, trackOf(clip));
  if(row < 0)
    return;
  const auto r = rows[row]->rect(clip);
  rows[row]->ensureVisible(QRectF{r.topLeft(), QSizeF{1., r.height()}}, 30, 0);
}

void Presenter::addEmptyClip(TimeVal date)
{
  EditBuilder edit{m_context.context};
  // A bar, or up to the next one
  auto length = barAt(date);
  for(const auto& clip : m_track.clips)
    if(clip.start() > date)
      length = std::min(length, clip.start() - date);
  const auto id = edit.create(m_track, date, length);
  placeAbove(edit, m_track, ClipIds{id});
  CommandDispatcher<>{m_context.context.commandStack}.submit(
      new Command::AddClips{edit.finish()});
  select(ClipRefs{{&m_track, id}});
}

void Presenter::on_key(int key)
{
  if(editing())
  {
    if(key == Qt::Key_Escape)
      cancel();
    return;
  }
  switch(key)
  {
    case Qt::Key_S:
      splitUnderMouse(m_view->hit(m_last).clip);
      break;
    case Qt::Key_D:
      duplicateSelected();
      break;
    case Qt::Key_Left:
      selectAlong(-1);
      break;
    case Qt::Key_Right:
      selectAlong(1);
      break;
    case Qt::Key_Up:
      selectAcross(-1);
      break;
    case Qt::Key_Down:
      selectAcross(1);
      break;
    case Qt::Key_F2:
      if(const auto clips = selectedClips(); !clips.empty())
        rename(*clips.front());
      else
        renameTrack();
      break;
    case Qt::Key_M:
      setMuted(!ossia::all_of(
          selectedClips(), [](const TrackClip* clip) { return clip->muted(); }));
      break;
    case Qt::Key_L:
    {
      const auto clips = selectedClips();
      setLoop(clips, !ossia::all_of(clips, [](const TrackClip* clip) {
        return clip->clip().settings().end == EndMode::Loop;
      }));
      break;
    }
  }
}

void Presenter::changeSelected(void (*change)(Placement&), auto command)
{
  EditBuilder edit{m_context.context};
  for(auto clip : selectedClips())
  {
    auto p = clip->placement();
    change(p);
    edit.place(*clip, p);
  }
  if(auto res = edit.finish(); !res.empty())
    CommandDispatcher<>{m_context.context.commandStack}.submit(
        new std::remove_pointer_t<decltype(command)>{std::move(res)});
}

void Presenter::setMuted(bool muted)
{
  if(muted)
    changeSelected(
        [](Placement& p) { p.muted = true; }, (Command::MuteClips*)nullptr);
  else
    changeSelected(
        [](Placement& p) { p.muted = false; }, (Command::MuteClips*)nullptr);
}

void Presenter::setLoop(const std::vector<TrackClip*>& clips, bool loop)
{
  std::vector<TrackClip*> changed;
  changed.reserve(clips.size());
  for(auto clip : clips)
    if(loop != (clip->clip().settings().end == EndMode::Loop))
      changed.push_back(clip);
  setEnd(changed, loop ? EndMode::Loop : EndMode::Stop);
}

void Presenter::setEnd(const std::vector<TrackClip*>& clips, EndMode end)
{
  EditBuilder edit{m_context.context};
  for(auto clip : clips)
  {
    auto p = clip->placement();
    if(end == EndMode::Loop)
      clip->clip().startLooping(p.settings);
    else
      p.settings.end = end;
    edit.place(*clip, p);
  }
  if(auto res = edit.finish(); !res.empty())
    CommandDispatcher<>{m_context.context.commandStack}.submit(
        new Command::SetClipsEnd{std::move(res)});
}

void Presenter::toggleLoop(TrackClip& clip)
{
  const bool loops = clip.clip().settings().end == EndMode::Loop;
  setLoop(clip.selection.get() ? selectedClips() : std::vector{&clip}, !loops);
}

void Presenter::crossfadeSelected(EditBuilder& edit) const
{
  for(auto& [track, ids] : selectedIds())
  {
    // With one clip selected, with those it overlaps
    auto clips = ids;
    if(ids.size() == 1)
    {
      const auto& one = track->clips.at(ids[0]);
      for(const auto& other : track->clips)
        if(&other != &one && other.start() < one.end() && one.start() < other.end())
          clips.push_back(other.id());
    }
    crossfade(edit, *track, clips);
  }
}

bool Presenter::coversSome() const
{
  for(const auto& [track, ids] : selectedIds())
  {
    const auto items = itemsOf(*track);
    for(const auto& above : items)
      if(ossia::contains(ids, above.clip->id()))
        for(const auto& below : items)
          if(isBelow(below, above) && overlap(below, above)
             && !ossia::contains(ids, below.clip->id()))
            return true;
  }
  return false;
}

bool Presenter::copy()
{
  const auto clips = selectedClips();
  if(clips.empty())
    return hasKeys();
  // Those of a track which is not shown go with the first.
  const auto views = rows();
  std::vector<int> below;
  below.reserve(clips.size());
  for(auto clip : clips)
    below.push_back(std::max(0, rowOf(views, trackOf(*clip))));
  const int first = *std::min_element(below.begin(), below.end());
  for(int& row : below)
    row -= first;

  JSONReader r;
  copyClips(r, clips, clips.front()->start(), below);
  auto mime = std::make_unique<QMimeData>();
  mime->setText(r.toString());
  score::copyToClipboard(std::move(mime), m_context.context);
  return true;
}

bool Presenter::cut()
{
  if(editing() || selectedClips().empty())
    return editing() || hasKeys();
  return copy() && remove();
}

bool Presenter::paste()
{
  if(editing())
    return true;
  const auto copy = clipboard(m_context.context);
  if(!isCopy(copy))
    return false;
  const View* on = m_view;
  auto pos = m_last;
  for(const auto& row : rows())
    if(const auto mouse = row->mouse())
    {
      on = row;
      pos = *mouse;
    }
  // Without the modifiers: Ctrl is held for the shortcut
  pasteAt(copy, *on, snapped(m_view->date(pos.x())), PasteOver);
  return true;
}

void Presenter::pasteAt(
    const rapidjson::Value& copy, const View& on, TimeVal date, PasteMode mode,
    const DropPlace& place)
{
  if(!isCopy(copy))
    return;
  date = std::max(date, TimeVal::zero());
  auto tracks = tracksFrom(on);
  std::optional<Scenario::Command::Macro> macro;
  if(std::size_t(copiedRows(copy)) > tracks.size())
  {
    const auto interval = qobject_cast<const Scenario::IntervalModel*>(m_track.parent());
    if(!interval)
      return;
    macro.emplace(new Command::PasteInNewTracks, m_context.context);
    Launcher::addMissingTracks(*macro, *interval, copy, tracks);
  }

  EditBuilder edit{m_context.context};
  const auto pasted = loadCopy(edit, tracks, copy, date);
  if(pasted.empty())
    return;
  std::vector<std::pair<const Model*, ClipIds>> onTracks;
  for(const auto& [track, id] : pasted)
  {
    auto it = ossia::find_if(onTracks, [&](const auto& t) { return t.first == track; });
    if(it == onTracks.end())
      it = onTracks.insert(onTracks.end(), {track, {}});
    it->second.push_back(id);
  }

  if(mode != PasteInsert)
    placeAbove(edit, pasted);
  score::Command* cmd{};
  if(mode == PasteOverwrite)
  {
    for(const auto& [track, ids] : onTracks)
      trimBelow(edit, *track, ids);
    cmd = new Command::OverwriteClips{edit.finish()};
  }
  else if(mode == PasteInsert)
  {
    TimeVal end = date;
    for(const auto& [track, id] : pasted)
      end = std::max(end, edit.placementOf(*track, id).end());
    for(const auto& [track, ids] : onTracks)
      makeRoom(edit, *track, date, end - date, ids);
    placeAbove(edit, pasted);
    cmd = new Command::InsertClips{edit.finish()};
  }
  else
  {
    // Clips of several tracks go above, as they do not fall on a single clip
    if(onTracks.size() == 1)
      placeDropped(edit, *onTracks.front().first, onTracks.front().second, place);
    cmd = new Command::PasteClips{edit.finish()};
  }
  if(macro)
  {
    macro->submit(cmd);
    macro->commit();
  }
  else
  {
    CommandDispatcher<>{m_context.context.commandStack}.submit(cmd);
  }
  select(pasted);
}

std::vector<const Model*> Presenter::tracksFrom(const View& view) const
{
  const auto views = rows();
  std::vector<const Model*> res;
  for(std::size_t i = std::max(0, rowOf(views, view.track())); i < views.size(); i++)
    res.push_back(&views[i]->track());
  return res;
}

bool Presenter::remove()
{
  return editing() || removePicked() || removeClips();
}

bool Presenter::removePicked()
{
  const auto picked = m_view->picked();
  m_view->setPicked({});
  if(!picked.clip || !picked.clip->selection.get())
    return false;
  auto p = picked.clip->placement();
  const auto point = removedWith(picked.point);
  p.settings = withFirstValue(p.settings, point);
  if(p == picked.clip->placement())
    return false;
  EditBuilder edit{m_context.context};
  edit.place(*picked.clip, p);
  const CommandDispatcher<> disp{m_context.context.commandStack};
  if(point == FadePoint::Volume)
    disp.submit(new Command::SetClipsGain{edit.finish()});
  else
    disp.submit(new Command::FadeClips{edit.finish()});
  return true;
}

bool Presenter::removeClips()
{
  const auto clips = selectedClips();
  // Selected by a click where it is empty, the track is not what the key removes.
  if(clips.empty())
    return hasKeys();
  EditBuilder edit{m_context.context};
  for(auto clip : clips)
    edit.remove(*clip);
  CommandDispatcher<>{m_context.context.commandStack}.submit(
      new Command::RemoveClips{edit.finish()});
  return true;
}

bool Presenter::selectAll()
{
  if(editing())
    return true;
  std::vector<TrackClip*> clips;
  for(auto& clip : m_track.clips)
    clips.push_back(const_cast<TrackClip*>(&clip));
  if(clips.empty())
    return false;
  select(clips);
  return true;
}

bool Presenter::deselectAll()
{
  if(!editing())
    return false;
  cancel();
  return true;
}

std::pair<DropPlace, TimeVal> Presenter::dropAt(QPointF pos) const
{
  const auto place = m_view->dropPlace(pos);
  if(place.mode == DropMode::Replace)
    return {place, m_track.clips.at(place.clip).start()};
  return {place, std::max(snap(m_view->date(pos.x())), TimeVal::zero())};
}

void Presenter::on_drag(QPointF pos, const QMimeData& mime)
{
  const auto [place, date] = dropAt(pos);
  m_droppedAt = pos;
  m_view->setDrop(View::Drop{.place = place, .start = date, .length = m_dropLength});
}

void Presenter::on_drop(QPointF pos, const QMimeData& mime)
{
  m_readDropped.stop();
  const auto [place, date] = dropAt(pos);
  std::vector<TrackClip*> clips;
  if(mime.hasFormat(clipsMimeType))
  {
    pasteAt(readJson(mime.data(clipsMimeType)), *m_view, date, PasteOver, place);
    requestFocus();
    m_view->setFocus(Qt::OtherFocusReason);
    return;
  }
  if(const auto dropped = askDropped(mime, *this, m_context.context); !dropped.empty())
  {
    Scenario::Command::Macro macro{new Command::DropInTrack, m_context.context};
    clips = drop(macro, m_track, date, dropped, place);
    if(!clips.empty())
      macro.commit();
  }
  if(!clips.empty())
  {
    select(clips);
    requestFocus();
    m_view->setFocus(Qt::OtherFocusReason);
  }
}

void Presenter::fillContextMenu(
    QMenu& menu, QPoint, QPointF scenepos, const Process::LayerContextMenuManager&)
{
  auto& ctx = m_context.context;
  const auto pos = m_view->mapFromScene(scenepos);
  const auto date = std::max(snap(m_view->date(pos.x())), TimeVal::zero());
  const auto submit = [this](score::Command* cmd) {
    CommandDispatcher<>{m_context.context.commandStack}.submit(cmd);
  };

  const auto paste = [&] {
    const bool can = isCopy(clipboard(ctx));
    menu.addAction(tr("Paste here"), QKeySequence::Paste, this, [=, this] {
      pasteAt(clipboard(m_context.context), *m_view, date, PasteOver);
    })->setEnabled(can);
    menu.addAction(tr("Paste, and trim what is below"), this, [=, this] {
      pasteAt(clipboard(m_context.context), *m_view, date, PasteOverwrite);
    })->setEnabled(can);
    menu.addAction(tr("Paste, and move what follows"), this, [=, this] {
      pasteAt(clipboard(m_context.context), *m_view, date, PasteInsert);
    })->setEnabled(can);
  };

  if(const QPointer<TrackClip> clip = m_view->hit(pos).clip)
  {
    menu.addAction(tr("Open"), this, [this, clip] {
      if(clip)
        open(*clip);
    });
    menu.addAction(tr("Rename"), QKeySequence{Qt::Key_F2}, this, [this, clip] {
      if(clip)
        rename(*clip);
    });
    auto colors = menu.addMenu(tr("Color"));
    for(const auto& [color, name] : score::Skin::instance().getDefaultPaletteColors())
    {
      QPixmap swatch{14, 14};
      swatch.fill(color);
      colors->addAction(swatch, name, this, [this, name = name] {
        const auto c = score::ColorRef::ColorFromString(name);
        if(!c)
          return;
        Scenario::Command::Macro macro{new Command::SetClipsColor, m_context.context};
        for(auto clip : selectedClips())
          macro.submit(new Scenario::Command::ChangeElementColor<Scenario::IntervalModel>{
              clip->content(), *c});
        macro.commit();
      });
    }
    menu.addSeparator();

    menu.addAction(tr("Split here"), QKeySequence{Qt::Key_S}, this, [=, this] {
      splitAt(date, clip);
    });
    auto muted = menu.addAction(tr("Mute"), QKeySequence{Qt::Key_M});
    muted->setCheckable(true);
    muted->setChecked(clip->muted());
    connect(muted, &QAction::triggered, this, &Presenter::setMuted);

    const bool loops = clip->clip().settings().end == EndMode::Loop;
    auto loop = menu.addAction(tr("Loop"), QKeySequence{Qt::Key_L});
    loop->setCheckable(true);
    loop->setChecked(loops);
    connect(loop, &QAction::triggered, this, [this](bool b) {
      setLoop(selectedClips(), b);
    });

    auto end = menu.addMenu(tr("At the end of the content"));
    auto group = new QActionGroup{end};
    const auto addMode = [&](const QString& name, EndMode mode) {
      auto act = end->addAction(name);
      act->setCheckable(true);
      act->setChecked(clip->clip().settings().end == mode);
      group->addAction(act);
      connect(act, &QAction::triggered, this, [this, mode] {
        setEnd(selectedClips(), mode);
      });
    };
    addMode(tr("Stop"), EndMode::Stop);
    addMode(tr("Loop"), EndMode::Loop);
    addMode(tr("Hold"), EndMode::Hold);

    menu.addSeparator();
    const auto restacks = [&](const QString& name, int up) {
      EditBuilder edit{ctx};
      const bool can = restackSelected(edit, up);
      menu.addAction(name, this, [=, this, &ctx] {
        EditBuilder edit{ctx};
        if(restackSelected(edit, up))
          submit(new Command::SetClipsLayer{edit.finish()});
      })->setEnabled(can);
    };
    restacks(tr("Bring forward"), 1);
    restacks(tr("Send backward"), -1);
    menu.addAction(tr("Trim what is below"), this, [=, this, &ctx] {
      EditBuilder edit{ctx};
      for(const auto& [track, ids] : selectedIds())
        trimBelow(edit, *track, ids);
      if(auto res = edit.finish(); !res.empty())
        submit(new Command::TrimBelowClips{std::move(res)});
    })->setEnabled(coversSome());
    const auto crossfades = [this, &ctx] {
      EditBuilder edit{ctx};
      crossfadeSelected(edit);
      return edit.finish();
    };
    menu.addAction(tr("Crossfade the overlap"), this, [=] {
      if(auto res = crossfades(); !res.empty())
        submit(new Command::CrossfadeClips{std::move(res)});
    })->setEnabled(!crossfades().empty());
    addFadeAction(menu, clip->clip(), ctx);
    menu.addSeparator();
    menu.addAction(tr("Duplicate"), QKeySequence{Qt::CTRL | Qt::Key_D}, this, [this] {
      duplicateSelected();
    });
    menu.addSeparator();
    menu.addAction(tr("Cut"), QKeySequence::Cut, this, [this] { cut(); });
    menu.addAction(tr("Copy"), QKeySequence::Copy, this, [this] { copy(); });
    paste();
    menu.addAction(
        tr("Remove clips"), QKeySequence::Delete, this, [this] { removeClips(); });
  }
  else
  {
    paste();
    menu.addAction(tr("Add an empty clip"), this, [=, this] { addEmptyClip(date); });
    menu.addAction(
        tr("Rename the track"), QKeySequence{Qt::Key_F2}, this, [this] { renameTrack(); });
  }
  if(const auto itv = qobject_cast<Scenario::IntervalModel*>(m_track.parent()))
  {
    menu.addSeparator();
    Scenario::addPlayFromHereActions(menu, *itv, date);
  }
  menu.addSeparator();
  const auto before = std::exchange(m_selectedBefore, std::nullopt);
  for(auto& record : ctx.app.interfaces<Scenario::TakeHostMenuList>())
    record.setupMenu(menu, m_track, date, before, m_context.context);
  menu.addSeparator();
}
}
