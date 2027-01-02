#include "LauncherPresenter.hpp"

#include <Process/Commands/EditPort.hpp>
#include <Process/Dataflow/NodeItem.hpp>
#include <Process/Process.hpp>
#include <State/MessageListSerialization.hpp>

#include <Process/ProcessMimeSerialization.hpp>
#include <Process/Style/ScenarioStyle.hpp>

#include <Scenario/Application/TakeHost.hpp>
#include <Scenario/Application/Drops/DropAddress.hpp>
#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/Interval/AddProcessToInterval.hpp>
#include <Scenario/Commands/Metadata/ChangeElementColor.hpp>
#include <Scenario/Commands/Metadata/ChangeElementName.hpp>
#include <Scenario/Commands/Scene/SceneCommands.hpp>
#include <Scenario/DialogWidget/PickProcess.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>
#include <Scenario/Document/ScenarioDocument/ProcessCreation.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentPresenter.hpp>
#include <Scenario/Inspector/Scene/SceneSettingsWidget.hpp>

#include <Clips/ClipPorts.hpp>
#include <Clips/Commands/ClipCommands.hpp>
#include <Clips/Commands/DropContent.hpp>
#include <Clips/Launcher/LauncherCopy.hpp>
#include <Clips/Launcher/Performance.hpp>
#include <Clips/Track/Copy.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/selection/SelectionStack.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/QuantificationWidget.hpp>
#include <score/tools/Bind.hpp>
#include <score/tools/ProjectClipboard.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/math.hpp>

#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QCursor>
#include <QDrag>
#include <QGraphicsScene>
#include <QKeyEvent>
#include <QMainWindow>
#include <QMenu>
#include <QMimeData>
#include <QTimer>

#include <wobjectimpl.h>

#include <algorithm>
#include <cmath>
#include <ranges>
W_OBJECT_IMPL(Clips::Launcher::Presenter)

namespace Clips::Launcher
{
namespace
{
constexpr double drag_distance = 4.;

//! What a drag which left a launcher carries, for when it comes back.
struct Dragged
{
  struct Clip
  {
    QPointer<const LauncherClip> clip;
    CellIndex at;
  };
  QPointer<const Model> launcher;
  std::vector<Clip> clips;
  CellIndex from;
  bool copies{};

  //! None of them if one is not there any more, or not where it was: what was
  //! made meanwhile under its id is another clip.
  CellClips current() const
  {
    CellClips res;
    res.reserve(clips.size());
    for(const auto& [clip, at] : clips)
    {
      if(!clip || clip->parent() != launcher || indexOf(*launcher, *clip) != at)
        return {};
      res.push_back(clip);
    }
    return res;
  }
};
Dragged& dragged()
{
  static Dragged d;
  return d;
}

rapidjson::Document clipboard(const score::DocumentContext& ctx)
{
  return readJson(score::CopiedObjects{ctx}->text().toUtf8());
}

std::vector<LauncherClip*> copied(const CellClips& clips)
{
  std::vector<LauncherClip*> res;
  res.reserve(clips.size());
  for(auto clip : clips)
    res.push_back(const_cast<LauncherClip*>(clip));
  return res;
}

bool copies()
{
  return QApplication::keyboardModifiers() & (Qt::ControlModifier | Qt::AltModifier);
}

QPixmap swatch(const QColor& c)
{
  QPixmap p{14, 14};
  p.fill(c);
  return p;
}
}

Presenter::Presenter(
    const Model& launcher, View* view, const Process::Context& ctx, QObject* parent)
    : LayerPresenter{launcher, view, ctx, parent}
    , m_launcher{launcher}
    , m_view{view}
    , m_edit{ctx, [this] {
  if(editing())
  {
    m_edit.commit();
    cancel();
  }
}}
    , m_named{ctx.commandStack}
{
  view->setFitted(qobject_cast<Process::NodeItem*>(parent));
  connect(view, &View::pressed, this, &Presenter::on_pressed);
  connect(view, &View::moved, this, &Presenter::on_moved);
  connect(view, &View::released, this, &Presenter::on_released);
  connect(view, &View::doubleClicked, this, &Presenter::on_doubleClicked);
  connect(view, &View::dragEnter, this, [this](QPointF pos, const QMimeData& mime) {
    m_dragged = kindsOf(mime);
    on_drag(pos, mime);
  });
  connect(view, &View::dragMove, this, &Presenter::on_drag);
  connect(view, &View::dropReceived, this, &Presenter::on_drop);
  connect(view, &View::ungrabbed, this, [this] {
    if(m_gesture != Gesture::None)
      cancel();
  });
  connect(view, &View::unfocused, this, &Presenter::release);
  view->onKey = [this](QKeyEvent& ev) { return on_key(ev); };
  view->onAddProcess = [this] { return pickForLane(); };
  connect(view, &View::rightPressed, this, [this](QPointF pos) {
    if(m_gesture != Gesture::None)
      cancel();
    requestFocus();
    m_selectedBefore = m_context.context.selectionStack.currentSelection();
    const auto h = m_view->hit(pos);
    switch(h.spot)
    {
      case Spot::Scene:
      case Spot::LaunchScene:
        if(m_cursor != h.at)
          setCursor(h.at, false);
        return;
      case Spot::Lane:
      case Spot::LanePort:
      case Spot::IgnoreScenes:
      case Spot::StopLane:
      case Spot::Volume:
        if(m_cursor != h.at)
          enterLane(h.at.lane);
        return;
      default:
        break;
    }
    leaveLane();
    if(h.spot == Spot::Nothing)
      return;
    m_cursor = h.at;
    m_view->setCursorCell(m_cursor);
    if(h.clip && !h.clip->selection.get())
      select(CellClips{h.clip});
    else if(!h.clip)
      select(CellClips{});
  });

  con(launcher, &Model::clipsChanged, this, [this] {
    m_view->refresh();
    keepCursor();
    minimumAloneHeightChanged();
  });
  con(launcher, &Model::statusChanged, view, [view] { view->showStatus(); });
  con(launcher, &Model::triggerStatesChanged, view, [view] { view->showTriggers(); });
  Scenario::onTriggerAddressesChanged(
      ctx, *view, [this, view](const QObject* holder) {
    if(!holder || holder->parent() == &m_launcher
       || qobject_cast<const Scenario::IntervalModel*>(holder))
      view->showTriggers();
  });
  con(launcher, &Model::contentsChanged, view, [view] { view->showContents(); });
  con(launcher, &Model::recordingChanged, view, [view] { view->showRecording(); });
  con(launcher, &Model::followsScenesChanged, view, [view] { view->showSceneStatus(); });
  con(launcher, &Model::inletsChanged, view, [view] { view->update(); });
  con(launcher, &Model::outletsChanged, view, [view] { view->update(); });
  con(ctx.selectionStack, &score::SelectionStack::currentSelectionChanged, this,
      [this] {
    followSelection();
    keepCursor();
    m_view->update();
  });
  followSelection();
  keepCursor();
  for(auto p = launcher.parent(); p; p = p->parent())
    if(auto itv = qobject_cast<Scenario::IntervalModel*>(p))
    {
      connect(itv, &Scenario::IntervalModel::scenesChanged, this, [this] {
        m_view->refresh();
        keepCursor();
        minimumAloneHeightChanged();
        m_view->showQuantization();
      });
      connect(
          itv, &Scenario::IntervalModel::quantizationRateChanged, view,
          [view] { view->showQuantization(); });
      connect(
          itv, &Scenario::IntervalModel::sceneStatusChanged, view,
          [view] { view->showSceneStatus(); });
      connect(itv, &Scenario::IntervalModel::sceneWaitChanged, view, [view] {
        view->showSceneWait();
      });
      connect(
          itv, &Scenario::IntervalModel::triggerStatesChanged, view,
          [view] { view->showTriggers(); });
    }
}

Presenter::~Presenter()
{
  m_edit.commit();
  cancel();
  if(m_shownWith)
    m_launcher.setShownScene({});
  m_view->onKey = {};
  m_view->onAddProcess = {};
}

void Presenter::setWidth(qreal width, qreal)
{
  m_view->setWidth(width);
  m_view->scrollBy({});
}

void Presenter::setHeight(qreal height)
{
  m_view->setHeight(height);
  m_view->scrollBy({});
}

void Presenter::putToFront()
{
  m_view->setOpacity(1.);
}

void Presenter::putBehind()
{
  m_view->setOpacity(0.2);
}

void Presenter::on_zoomRatioChanged(ZoomRatio)
{
  m_view->update();
}

void Presenter::parentGeometryChanged()
{
  m_view->update();
}

double Presenter::minimumAloneHeight() const
{
  return m_view->contentHeight();
}

template <typename F>
void Presenter::inMacro(F&& f)
{
  Scenario::Command::Macro macro{new Command::EditLauncher, m_context.context};
  if constexpr(std::is_void_v<decltype(f(macro))>)
  {
    f(macro);
    macro.commit();
  }
  else
  {
    const CellIds ids = f(macro);
    macro.commit();
    select(ids);
  }
}

template <typename Cmd, typename F>
void Presenter::changeSelected(F&& change)
{
  EditBuilder edit{m_context.context};
  for(auto clip : selectedClips())
  {
    auto p = clip->placement();
    change(p);
    edit.place(*clip, p);
  }
  if(auto res = edit.finish(); !res.empty())
    CommandDispatcher<>{m_context.context.commandStack}.submit(new Cmd{std::move(res)});
}

void Presenter::setLoop(bool loop)
{
  changeSelected<Command::SetClipsEnd>([loop](CellPlacement& p) {
    if(loop != (p.settings.end == EndMode::Loop))
      p.settings.end = loop ? EndMode::Loop : EndMode::Stop;
  });
}

void Presenter::setMuted(bool muted)
{
  changeSelected<Command::MuteClips>([muted](CellPlacement& p) { p.muted = muted; });
}

template <typename F>
void Presenter::editLanes(F&& f)
{
  EditBuilder edit{m_context.context};
  f(edit);
  if(auto res = edit.finish(); !res.empty())
    CommandDispatcher<>{m_context.context.commandStack}.submit(
        new Command::EditLanes{std::move(res)});
}

CellClips Presenter::selectedClips() const
{
  CellClips res;
  for(const auto& obj : m_context.context.selectionStack.currentSelection())
    if(auto clip = qobject_cast<const LauncherClip*>(obj.data()))
      if(clip->parent() == &m_launcher)
        res.push_back(clip);
  std::ranges::sort(res, {}, [&cells = m_view->cells()](const LauncherClip* clip) {
    const auto i = cells.indexOf(clip->id());
    return std::pair{i.row, i.lane};
  });
  return res;
}

CellClips Presenter::clipsOf(int row) const
{
  CellClips res;
  const auto& cells = m_view->cells();
  for(int i = 0; i < std::ssize(m_launcher.lanes()); i++)
    if(auto clip = cells.at({i, row}))
      res.push_back(clip);
  return res;
}

void Presenter::select(const CellClips& clips)
{
  Selection s;
  for(auto clip : clips)
    s.append(*clip);
  // Not what was selected elsewhere: the next key is about the launcher.
  if(clips.empty())
    s.append(m_launcher);

  std::optional<Id<Process::Scene>> scene;
  if(isScene(m_cursor) && clips == clipsOf(m_cursor.row))
    if(const auto row = m_launcher.rows()[m_cursor.row]; row.known)
      scene = row.scene;
  auto& stack = m_context.context.selectionStack;
  const bool same = stack.currentSelection() == s;
  const bool changed = m_launcher.shownScene() != scene;
  m_launcher.setShownScene(std::move(scene));
  m_shownWith = s;
  if(!same)
    score::SelectionDispatcher{stack}.select(s);
  else if(changed)
    stack.currentSelectionChanged(s, s);
}

void Presenter::toggle(const LauncherClip& clip)
{
  auto clips = selectedClips();
  if(auto it = ossia::find(clips, &clip); it != clips.end())
    clips.erase(it);
  else
    clips.push_back(&clip);
  select(clips);
}

void Presenter::select(const CellIds& ids)
{
  CellClips clips;
  for(const auto& id : ids)
    if(auto it = m_launcher.clips.find(id); it != m_launcher.clips.end())
      clips.push_back(&*it);
  if(clips.empty())
    return;
  m_cursor = indexOf(m_launcher, *clips.front());
  select(clips);
  m_view->setCursorCell(m_cursor);
  m_view->showCell(m_cursor);
}

void Presenter::setCursor(CellIndex cell, bool extend)
{
  m_cursor = cell;
  m_view->setCursorCell(cell);
  m_view->showCell(cell);

  CellClips clips = extend ? selectedClips() : CellClips{};
  if(cell.lane < 0)
  {
    for(auto clip : clipsOf(cell.row))
      if(!ossia::contains(clips, clip))
        clips.push_back(clip);
  }
  else if(auto clip = m_view->cells().at(cell); clip && !ossia::contains(clips, clip))
    clips.push_back(clip);
  select(clips);
}

void Presenter::keepCursor()
{
  const auto& cells = m_view->cells();
  const CellIndex now{int(m_launcher.lanes().size()), int(cells.rows().size())};
  const auto before = std::exchange(m_size, now);
  if(const auto& shown = m_launcher.shownScene();
     shown && m_shownWith
     && ossia::none_of(cells.rows(), [&](const Row& row) { return row.scene == *shown; }))
  {
    m_launcher.setShownScene({});
    const auto s = m_context.context.selectionStack.currentSelection();
    m_context.context.selectionStack.currentSelectionChanged(s, s);
  }
  if(editing())
    return;

  auto to = m_cursor;
  if(before.row > now.row && to.row >= now.row)
    to.row = now.row - 1;
  if(before.lane > now.lane && to.lane >= now.lane)
    to.lane = now.lane - 1;
  // The row, or the lane, was the last one
  if((m_cursor.row >= 0 && to.row < 0) || (m_cursor.lane >= 0 && to.lane < 0))
    to = {};

  const auto clips = selectedClips();
  const auto first = clips.empty() ? CellIndex{} : cells.indexOf(clips.front()->id());
  if(first.row >= 0)
  {
    if(to.lane < 0 && to.row >= 0)
    {
      if(!ossia::valid_index(to.row, cells.rows()))
        to.row = first.row;
    }
    else if(clips.size() == 1 && !cells.at(to))
      to = first;
  }
  if(to == m_cursor)
    return;
  m_cursor = to;
  m_view->setCursorCell(m_cursor);
}

void Presenter::followSelection()
{
  if(m_shownWith && *m_shownWith != m_context.context.selectionStack.currentSelection())
  {
    m_shownWith.reset();
    m_launcher.setShownScene({});
  }
  const auto here = ossia::any_of(
      m_context.context.selectionStack.currentSelection(), [this](const auto& obj) {
    return obj == &m_launcher || (obj && obj->parent() == &m_launcher);
  });
  m_view->setHeaderSelected(here);
  if(here || editing() || (m_cursor.row >= 0 && m_cursor.lane >= 0))
    return;
  m_cursor = {};
  m_view->setCursorCell({});
}

void Presenter::enterLane(int lane)
{
  m_cursor = {lane, -1};
  m_view->setCursorCell(m_cursor);
  select(CellClips{});
}

void Presenter::leaveLane()
{
  if(m_cursor.row < 0)
  {
    m_cursor = {};
    m_view->setCursorCell({});
  }
  if(selectedClips().empty())
    select(CellClips{});
}

bool Presenter::hasKeys() const
{
  const auto scene = m_view->scene();
  return scene && scene->focusItem() == m_view;
}

void Presenter::press(const LauncherClip& clip)
{
  release();
  m_held = clip.id();
  m_heldCell = {clip.lane(), clip.scene()};
  launch(m_launcher, {.clip = clip.id(), .kind = Request::Press});
}

void Presenter::release()
{
  const auto held = std::exchange(m_held, std::nullopt);
  if(!held)
    return;
  const auto it = m_launcher.clips.find(*held);
  if(it != m_launcher.clips.end() && it->lane() == m_heldCell.first)
    launch(m_launcher, {.clip = *held, .kind = Request::Release});
  else if(const auto now = m_launcher.at(m_heldCell.first, m_heldCell.second))
    launch(m_launcher, {.clip = now->id(), .kind = Request::Release});
}

void Presenter::launchRow(int row)
{
  const auto rows = m_launcher.rows();
  if(!ossia::valid_index(row, rows))
    return;
  if(rows[row].known)
    launchScene(m_launcher, rows[row].scene);
  else
    inMacro([&](auto& macro) { addUnknownScenes(macro, m_launcher); });
}

void Presenter::stopLane(int lane)
{
  if(ossia::valid_index(lane, m_launcher.lanes()))
    launch(m_launcher, {.lane = m_launcher.lanes()[lane].id, .kind = Request::StopLane});
}

void Presenter::stopAll()
{
  launch(m_launcher, {.kind = Request::StopAll});
}

void Presenter::dragVolume(QPointF pos)
{
  const auto& lanes = m_launcher.lanes();
  if(!ossia::valid_index(m_from.lane, lanes))
    return;
  const double gain = m_volume.move(pos.x());
  EditBuilder edit{m_context.context};
  changeLane(edit, m_launcher, lanes[m_from.lane].id, [&](Lane& l) { l.gain = gain; });
  m_edit.update<Command::EditLanes>(edit);
}

void Presenter::enterVolume(const Id<Lane>& id, double gain)
{
  if(const auto lane = m_launcher.lane(id); lane && lane->gain != gain)
    editLanes([&](EditBuilder& e) {
      changeLane(e, m_launcher, id, [&](Lane& l) { l.gain = gain; });
    });
}

void Presenter::on_pressed(QPointF pos)
{
  cancel();
  if(const auto bar = m_view->hit(pos).spot;
     bar == Spot::ScrollLanes || bar == Spot::ScrollScenes)
  {
    m_gesture
        = bar == Spot::ScrollLanes ? Gesture::ScrollLanes : Gesture::ScrollScenes;
    return m_view->holdScrollBar(bar, pos);
  }
  requestFocus();
  m_origin = pos;
  m_dragging = false;
  m_toggled = false;
  m_ctrlPressed = false;
  m_copies = false;

  leaveLane();
  const auto h = m_view->hit(pos);
  m_from = h.at;
  const bool shift = QApplication::keyboardModifiers() & Qt::ShiftModifier;
  switch(h.spot)
  {
    case Spot::ScrollLanes:
    case Spot::ScrollScenes:
      break;
    case Spot::Nothing:
      select(CellClips{});
      break;
    case Spot::LaunchClip:
      m_cursor = h.at;
      m_view->setCursorCell(m_cursor);
      select(CellClips{h.clip});
      press(*h.clip);
      m_gesture = Gesture::Hold;
      break;
    case Spot::StopClip:
      m_cursor = h.at;
      m_view->setCursorCell(m_cursor);
      select(CellClips{h.clip});
      stopLane(h.at.lane);
      break;
    case Spot::StopHere:
      m_cursor = h.at;
      m_view->setCursorCell(m_cursor);
      stopLane(h.at.lane);
      break;
    case Spot::StopLane:
      stopLane(h.at.lane);
      break;
    case Spot::StopAll:
      stopAll();
      break;
    case Spot::Quantization: {
      auto menu = new QMenu{m_context.context.app.mainWindow};
      menu->setAttribute(Qt::WA_DeleteOnClose);
      Scenario::fillSceneQuantizationMenu(*menu, m_launcher, m_context.context);
      // Not in the event of the item, which would keep the mouse.
      QTimer::singleShot(0, menu, [menu, at = QCursor::pos()] { menu->popup(at); });
      break;
    }
    case Spot::Record:
      const_cast<Model&>(m_launcher).setRecording(false);
      break;
    case Spot::FollowScenes:
      CommandDispatcher<>{m_context.context.commandStack}.submit(
          new SetFollowsScenes{m_launcher, !m_launcher.followsScenes()});
      break;
    case Spot::LaunchScene:
      launchRow(h.at.row);
      break;
    case Spot::AddScene:
      afterName([this] { addScene(-1); });
      break;
    case Spot::AddLane:
      afterName([this] { addLane(-1); });
      break;
    case Spot::Volume:
      enterLane(h.at.lane);
      m_gesture = Gesture::Volume;
      m_view->setVolumeShown(h.at.lane);
      m_volume.start(
          Process::Level::Volume, pos.x(), m_view->rect(Spot::Volume, h.at).width(),
          m_launcher.lanes()[h.at.lane].gain);
      break;
    case Spot::IgnoreScenes:
      toggleIgnoresScenes(Id<Lane>{m_launcher.lanes()[h.at.lane].id});
      break;
    case Spot::LanePort: {
      Selection s;
      s.append(*h.port);
      score::SelectionDispatcher{m_context.context.selectionStack}.select(s);
      break;
    }
    case Spot::Lane:
      enterLane(h.at.lane);
      m_gesture = Gesture::MoveLane;
      break;
    case Spot::Scene:
      setCursor(h.at, shift);
      m_gesture = Gesture::MoveScene;
      break;
    case Spot::Cell: {
      m_cursor = h.at;
      m_view->setCursorCell(m_cursor);
      if(!h.clip)
      {
        if(!shift)
          select(CellClips{});
        m_gesture = Gesture::Area;
        break;
      }
      if(shift)
      {
        toggle(*h.clip);
        m_toggled = true;
        if(!h.clip->selection.get())
          break;
      }
      else if(QApplication::keyboardModifiers() & Qt::ControlModifier)
        m_ctrlPressed = true;
      else if(!h.clip->selection.get())
        select(CellClips{h.clip});
      m_gesture = Gesture::Move;
      break;
    }
  }
}

void Presenter::on_moved(QPointF pos)
{
  if(!editing())
    return;
  if(m_gesture == Gesture::Volume)
    return dragVolume(pos);
  if(m_gesture == Gesture::ScrollLanes)
    return m_view->dragScrollBar(Spot::ScrollLanes, pos);
  if(m_gesture == Gesture::ScrollScenes)
    return m_view->dragScrollBar(Spot::ScrollScenes, pos);
  if(!m_dragging)
  {
    if((pos - m_origin).manhattanLength() < drag_distance)
      return;
    m_dragging = true;
    if(m_gesture == Gesture::Move)
    {
      m_copies = copies();
      if(const auto clip = m_view->cells().at(m_from); clip && !clip->selection.get())
        select(CellClips{clip});
      for(auto clip : selectedClips())
        m_moved.push_back(m_view->cells().indexOf(clip->id()));
    }
  }

  const auto to = m_view->nearest(pos);
  const int lanes = int(m_launcher.lanes().size());
  const int rows = int(m_view->cells().rows().size());
  const bool inside = m_view->boundingRect().contains(pos);
  std::vector<CellIndex> ghosts, replaced;
  switch(m_gesture)
  {
    case Gesture::Area:
      m_view->setArea(QRectF{m_origin, pos}.normalized() & m_view->boundingRect());
      return;
    case Gesture::Move: {
      if(m_moved.empty())
        return cancel();
      if(!inside)
        return dragOut(selectedClips(), m_from);
      ghosts.reserve(m_moved.size());
      for(const auto& i : m_moved)
        ghosts.push_back(
            {std::max(0, i.lane + to.lane - m_from.lane),
             std::max(0, i.row + to.row - m_from.row)});
      replaced = replacedBy(ghosts, m_copies ? std::vector<CellIndex>{} : m_moved);
      break;
    }
    case Gesture::MoveLane: {
      const int lane = std::clamp(to.lane, 0, lanes - 1);
      for(int j = 0; j < std::max(rows, 1); j++)
        ghosts.push_back({lane, j});
      break;
    }
    case Gesture::MoveScene: {
      if(!inside)
      {
        const auto rows = m_launcher.rows();
        if(!ossia::valid_index(m_from.row, rows))
          return cancel();
        const auto& scene = rows[m_from.row];
        return dragOut(
            clipsOf(m_from.row), {0, m_from.row},
            scene.known ? std::optional{scene.scene} : std::nullopt);
      }
      const int row = std::clamp(to.row, 0, rows - 1);
      for(int i = 0; i < std::max(lanes, 1); i++)
        ghosts.push_back({i, row});
      break;
    }
    default:
      return;
  }
  m_view->setGhosts(std::move(ghosts), std::move(replaced));
}

std::vector<CellIndex> Presenter::replacedBy(
    std::span<const CellIndex> landing, std::span<const CellIndex> leaving) const
{
  std::vector<CellIndex> res;
  for(const auto& i : landing)
    if(m_view->cells().at(i) && !ossia::contains(leaving, i))
      res.push_back(i);
  return res;
}

void Presenter::on_released(QPointF pos)
{
  const auto gesture = m_gesture;
  if(gesture == Gesture::Volume)
  {
    const QPointer self{this};
    dragVolume(pos);
    if(!self)
      return;
    m_edit.commit();
  }
  cancel();
  if(gesture == Gesture::Volume || gesture == Gesture::ScrollLanes
     || gesture == Gesture::ScrollScenes)
    return;

  const auto to = m_view->nearest(pos);
  if(!m_dragging)
  {
    if(gesture == Gesture::Move && !m_toggled)
      if(auto h = m_view->hit(pos); h.clip)
        m_ctrlPressed ? toggle(*h.clip) : select(CellClips{h.clip});
    return;
  }

  switch(gesture)
  {
    case Gesture::Area: {
      auto clips = m_view->clipsIn(QRectF{m_origin, pos}.normalized());
      if(QApplication::keyboardModifiers() & Qt::ShiftModifier)
        for(auto clip : selectedClips())
          if(!ossia::contains(clips, clip))
            clips.push_back(clip);
      select(clips);
      break;
    }
    case Gesture::Move: {
      const CellIndex by{to.lane - m_from.lane, to.row - m_from.row};
      if(by != CellIndex{0, 0})
        inMacro([&](auto& macro) {
          return moveClips(macro, m_launcher, selectedClips(), by, m_copies);
        });
      break;
    }
    case Gesture::MoveLane: {
      const auto& lanes = m_launcher.lanes();
      const int lane = std::clamp(to.lane, 0, int(lanes.size()) - 1);
      if(lane != m_from.lane && ossia::valid_index(m_from.lane, lanes))
      {
        editLanes([&](EditBuilder& e) {
          moveLane(e, m_launcher, lanes[m_from.lane].id, lane);
        });
        enterLane(lane);
      }
      break;
    }
    case Gesture::MoveScene: {
      const auto rows = m_launcher.rows();
      const auto src = Scenario::closestParentWithScenes(m_launcher);
      if(!src || !ossia::valid_index(m_from.row, rows) || !rows[m_from.row].known)
        break;
      const int row
          = std::clamp(to.row, 0, int(src.settings->scenes.size()) - 1);
      if(row != m_from.row)
      {
        CommandDispatcher<>{m_context.context.commandStack}.submit(
            new Scenario::Command::MoveScene{
                *src.interval, rows[m_from.row].scene, row});
        m_cursor = {-1, row};
        m_view->setCursorCell(m_cursor);
      }
      break;
    }
    default:
      break;
  }
}

void Presenter::cancel()
{
  release();
  m_gesture = Gesture::None;
  m_moved.clear();
  m_view->setGhosts({});
  m_view->setArea({});
  m_view->setVolumeShown({});
  m_edit.revert();
}

void Presenter::dragOut(
    const CellClips& clips, CellIndex from,
    const std::optional<Id<Process::Scene>>& scene)
{
  cancel();
  const auto src = Scenario::closestParentWithScenes(m_launcher);
  const auto launch = src && scene ? Scenario::launchMessages(*src.interval, *scene)
                                   : State::MessageList{};
  if(clips.empty() && launch.empty())
    return;
  std::vector<LauncherClip*> copied;
  dragged() = {&m_launcher, {}, from, m_copies};
  for(auto c : clips)
  {
    copied.push_back(const_cast<LauncherClip*>(c));
    dragged().clips.push_back({c, indexOf(m_launcher, *c)});
  }
  auto mime = std::make_unique<QMimeData>();
  if(!clips.empty())
  {
    JSONReader r;
    copyCells(r, copied);
    mime->setData(clipsMimeType, r.toByteArray());
  }
  if(!launch.empty())
    Mime<State::MessageList>::Serializer{*mime}.serialize(launch);
  mime->setText(
      clips.empty() ? src.settings->find(*scene)->name
                    : clips.front()->metadata().getName());

  // Not in the event of the item: what it goes to may delete it.
  QTimer::singleShot(0, this, [mime = std::move(mime)]() mutable {
    auto drag = new QDrag{qApp->activeWindow() ? (QObject*)qApp->activeWindow() : qApp};
    drag->setMimeData(mime.release());
    drag->exec(Qt::CopyAction | Qt::MoveAction, Qt::CopyAction);
    dragged() = {};
  });
}

Presenter::DraggedKinds Presenter::kindsOf(const QMimeData& mime) const
{
  return {
      .trigger = Scenario::draggedTrigger(mime),
      // Processes make a clip, clips are copied.
      .state = !mime.hasFormat(score::mime::layerdata())
               && !mime.hasFormat(clipsMimeType) && dragged().launcher != &m_launcher
               && Scenario::canDropInSceneState(mime),
      .content = canDrop(mime, m_context.context),
      .clips = mime.hasFormat(clipsMimeType)};
}

Presenter::DropOn Presenter::dropOn(const Hit& h, const DraggedKinds& kinds) const
{
  if(h.spot == Spot::Scene || h.spot == Spot::LaunchScene)
  {
    const auto src = Scenario::closestParentWithScenes(m_launcher);
    const auto rows = m_launcher.rows();
    if(src && ossia::valid_index(h.at.row, rows) && rows[h.at.row].known)
    {
      if(kinds.trigger)
        return DropOn::SceneTrigger;
      if(kinds.state)
        return DropOn::SceneState;
    }
  }
  else if(h.clip && kinds.trigger)
  {
    return DropOn::ClipTrigger;
  }
  else if(
      kinds.content && !kinds.clips && h.at.row < 0 && ossia::valid_index(h.at.lane, m_launcher.lanes()))
  {
    return DropOn::Lane;
  }
  return kinds.content ? DropOn::Cell : DropOn::Nothing;
}

void Presenter::setTrigger(const LauncherClip& clip, const State::Expression& e)
{
  const auto before = clip.launch().trigger.expression;
  if(State::identical(before, e))
    return;
  EditBuilder edit{m_context.context};
  auto p = clip.placement();
  p.launch.trigger.expression = e;
  edit.place(clip, p);
  if(auto res = edit.finish(); !res.empty())
    CommandDispatcher<>{m_context.context.commandStack}.submit(
        new Command::SetClipsLaunch{std::move(res)});
  Scenario::showTriggerSet(
      clip.metadata().getName(), before, clip.launch().trigger.expression,
      m_context.context);
}

namespace
{
using Scenario::Command::Macro;

Process::ProcessModel* createBeside(
    Macro& m, const Scenario::IntervalModel& itv, const Model& launcher, const Dropped& d)
{
  const auto pos = Scenario::newProcessPositionAfter(itv, launcher);
  if(d.preset)
    return m.loadProcessFromPreset(itv, *d.preset, pos);
  if(d.processes.size() != 1)
    return nullptr;
  const auto& made = d.processes.front();
  const auto proc = m.createProcessInNewSlot(itv, made.creation, pos);
  score::Dispatcher_T dispatcher{m};
  if(proc && made.setup)
    made.setup(*proc, dispatcher);
  return proc;
}

//! It changes what it hears, or sees: it is not a source.
bool isEffect(const Process::ProcessModel& proc)
{
  return ossia::any_of(LanePorts::types, [&](Process::PortType type) {
    return Scenario::firstInletOfType(proc, type)
           && Scenario::firstOutletOfType(proc, type);
  });
}

struct Beside
{
  const Dropped* what{};
  //! Null if it is only next to the launcher
  const Process::Outlet* after{};
};

//! Where something goes that is dropped on the header of a lane. Nothing if it makes
//! a clip.
std::optional<Beside> besideLauncher(
    const Scenario::IntervalModel& itv, const Model& launcher, const Id<Lane>& lane,
    const Dropped& d, bool library)
{
  // What it hears is only known once it exists: all of it is undone
  Macro trial{
      new Scenario::Command::DropProcessInIntervalMacro, launcher.context()};
  const auto proc = createBeside(trial, itv, launcher, d);
  if(!proc)
    return std::nullopt;
  // The first thing that it hears, or sees, that the lane gives
  for(const auto* inlet : proc->inlets())
    if(const auto outlet = launcher.lanePorts().find(lane, inlet->type());
       outlet && ossia::contains(LanePorts::types, inlet->type()))
      return Beside{&d, outlet};
  return library || isEffect(*proc) ? std::optional{Beside{&d}} : std::nullopt;
}

Process::ProcessModel* putBeside(
    Macro& m, const Scenario::IntervalModel& itv, const Model& launcher, const Beside& b)
{
  const auto& ctx = launcher.context();
  const auto proc = createBeside(m, itv, launcher, *b.what);
  if(!proc || !b.after)
    return proc;

  auto& model = ctx.model<Scenario::ScenarioDocumentModel>();
  const auto routing = Scenario::outletRouting(*b.after);
  Scenario::cableNewProcessToPort(m, ctx, itv, *proc, *b.after, std::nullopt);
  // Those which it did not take itself
  std::vector<const Process::Cable*> cables;
  for(const auto& path : b.after->cables())
    if(const auto& cable = path.find(ctx);
       Process::parentProcess(cable.sink().try_find(ctx)) != proc)
      cables.push_back(&cable);
  const auto out = Scenario::firstOutletOfType(*proc, b.after->type());
  if(!out || cables.empty())
    return proc;
  const auto ids = getStrongIdRange<Process::Cable>(cables.size(), model.cables);
  Dataflow::SerializedCables moved;
  moved.reserve(cables.size());
  for(std::size_t i = 0; i < cables.size(); i++)
  {
    auto data = cables[i]->toCableData();
    data.source = Path<Process::Port>{*out};
    moved.emplace_back(ids[i], std::move(data));
  }
  for(const auto* cable : cables)
    m.removeCable(model, *cable);
  m.loadCables({}, moved);
  Scenario::applyOutletRouting(m, *out, routing);
  if(routing.address != State::AddressAccessor{})
    m.setProperty<Process::Port::p_address>(*b.after, State::AddressAccessor{});
  return proc;
}
}

void Presenter::dropOnLane(const Id<Lane>& lane, const QMimeData& mime)
{
  const auto dropped = askDropped(mime, *this, m_context.context);
  addToLane(
      lane, dropped,
      mime.hasFormat(score::mime::processdata())
          || mime.hasFormat(score::mime::processpreset()));
}

bool Presenter::pickForLane()
{
  if(!ossia::valid_index(m_cursor.lane, m_launcher.lanes()) || m_cursor.row >= 0
     || !qobject_cast<const Scenario::IntervalModel*>(m_launcher.parent()))
    return false;
  Scenario::pickProcess(
      m_context.context.app, Process::ProcessFlags::SupportsTemporal,
      [self = QPointer{this},
       lane = m_launcher.lanes()[m_cursor.lane].id](const Library::PickedProcess& p) {
    if(!self || !self->m_launcher.lane(lane))
      return;
    Dropped d;
    d.name = p.name;
    d.preset = p.preset;
    if(!d.preset)
    {
      Process::ProcessDropHandler::ProcessDrop made;
      made.creation = Process::ProcessData{p.key, {}, p.customData};
      made.setup = [name = p.name, &app = self->m_context.context.app](
                       Process::ProcessModel& proc, score::Dispatcher& disp) {
        Scenario::keepPickedName(proc, name, app, disp);
      };
      d.processes.push_back(std::move(made));
    }
    self->addToLane(lane, {d}, true);
  });
  return true;
}

void Presenter::addToLane(
    const Id<Lane>& lane, const std::vector<Dropped>& dropped, bool library)
{
  const auto& ctx = m_context.context;
  const auto itv = qobject_cast<const Scenario::IntervalModel*>(m_launcher.parent());
  std::vector<Beside> beside;
  std::vector<const Dropped*> clips;
  for(const auto& d : dropped)
    if(const auto b = itv ? besideLauncher(*itv, m_launcher, lane, d, library)
                          : std::nullopt)
      beside.push_back(*b);
    else
      clips.push_back(&d);

  Macro m{new Command::DropInLauncher, ctx};
  // Each goes right after the lane: the first one is then the first
  Process::ProcessModel* first{};
  for(const auto& b : beside | std::views::reverse)
    if(const auto proc = putBeside(m, *itv, m_launcher, b))
      first = proc;

  CellIds ids;
  int row = 0;
  for(const auto* d : clips)
  {
    // The scenes that it adds are not in the view yet
    for(const auto rows = m_launcher.rows();
        row < std::ssize(rows) && m_launcher.at(lane, rows[row].scene);)
      row++;
    const auto& lanes = m_launcher.lanes();
    const int at = int(
        ossia::find_if(lanes, [&](const Lane& l) { return l.id == lane; })
        - lanes.begin());
    const auto made = drop(m, m_launcher, {at, row}, {*d});
    ids.insert(ids.end(), made.begin(), made.end());
  }
  if(!first && ids.empty())
    return;
  if(first)
    m.showRack(*itv);
  m.commit();
  if(!ids.empty())
    select(ids);
  else
    ctx.selectionStack.pushNewSelection({first});
}

bool Presenter::dropOnTarget(QPointF pos, const QMimeData& mime)
{
  const auto h = m_view->hit(pos);
  const auto kinds = kindsOf(mime);
  const auto on = dropOn(h, kinds);
  switch(on)
  {
    case DropOn::Cell:
      return false;
    case DropOn::Nothing:
      return true;
    case DropOn::Lane:
      dropOnLane(Id<Lane>{m_launcher.lanes()[h.at.lane].id}, mime);
      return true;
    case DropOn::ClipTrigger:
      setTrigger(*h.clip, *kinds.trigger);
      select(CellClips{h.clip});
      return true;
    case DropOn::SceneTrigger:
    case DropOn::SceneState: {
      const auto src = Scenario::closestParentWithScenes(m_launcher);
      const auto id = m_launcher.rows()[h.at.row].scene;
      if(on == DropOn::SceneTrigger)
        Scenario::setSceneTrigger(*src.interval, id, *kinds.trigger);
      else
        Scenario::dropInSceneState(*src.interval, id, mime, m_context.context);
      return true;
    }
  }
  return false;
}

void Presenter::on_drag(QPointF pos, const QMimeData&)
{
  const auto h = m_view->hit(pos);
  switch(dropOn(h, m_dragged))
  {
    case DropOn::Nothing:
      return m_view->setGhosts({});
    case DropOn::ClipTrigger:
    case DropOn::SceneTrigger:
    case DropOn::SceneState:
    case DropOn::Lane:
      return m_view->setGhosts({h.at});
    case DropOn::Cell:
      break;
  }
  auto at = m_view->nearest(pos);
  if(h.spot == Spot::Nothing)
    return m_view->setGhosts({});
  at.lane = std::clamp(at.lane, 0, int(m_launcher.lanes().size()));
  at.row = std::clamp(at.row, 0, int(m_view->cells().rows().size()));

  std::vector<CellIndex> ghosts, leaving;
  const auto& d = dragged();
  if(d.launcher == &m_launcher)
  {
    const auto clips = d.current();
    ghosts.reserve(clips.size());
    for(const auto* clip : clips)
    {
      const auto i = indexOf(m_launcher, *clip);
      if(!d.copies)
        leaving.push_back(i);
      ghosts.push_back(
          {std::max(0, i.lane + at.lane - d.from.lane),
           std::max(0, i.row + at.row - d.from.row)});
    }
  }
  else
    ghosts.push_back(at);
  auto replaced = replacedBy(ghosts, leaving);
  m_view->setGhosts(std::move(ghosts), std::move(replaced));
}

void Presenter::on_drop(QPointF pos, const QMimeData& mime)
{
  if(dropOnTarget(pos, mime))
    return;
  auto at = m_view->nearest(pos);
  at.lane = std::clamp(at.lane, 0, int(m_launcher.lanes().size()));
  at.row = std::clamp(at.row, 0, int(m_view->cells().rows().size()));

  const auto& d = dragged();
  if(d.launcher == &m_launcher && mime.hasFormat(clipsMimeType))
  {
    const auto clips = d.current();
    const CellIndex by{at.lane - d.from.lane, at.row - d.from.row};
    if(!clips.empty() && by != CellIndex{0, 0})
      inMacro([&](auto& macro) {
        return moveClips(macro, m_launcher, clips, by, d.copies);
      });
    return;
  }

  std::vector<Dropped> dropped;
  if(!mime.hasFormat(clipsMimeType))
    if(dropped = askDropped(mime, *this, m_context.context); dropped.empty())
      return;
  Scenario::Command::Macro macro{new Command::DropInLauncher, m_context.context};
  const auto ids = dropped.empty() ? drop(macro, m_launcher, at, mime)
                                   : drop(macro, m_launcher, at, dropped);
  if(ids.empty())
    return;
  macro.commit();
  select(ids);
  requestFocus();
  m_view->setFocus(Qt::OtherFocusReason);
}

void Presenter::open(const LauncherClip& clip)
{
  select(CellClips{&clip});
  if(auto doc = score::IDocument::try_get<Scenario::ScenarioDocumentPresenter>(
         m_context.context.document))
    doc->setDisplayedInterval(&clip.content());
}

void Presenter::on_doubleClicked(QPointF pos)
{
  cancel();
  const auto h = m_view->hit(pos);
  switch(h.spot)
  {
    case Spot::Cell:
      if(const QPointer<const LauncherClip> clip = h.clip)
      {
        // The view is deleted while the interval is shown: not in its own event.
        QTimer::singleShot(0, this, [this, clip] {
          if(clip)
            open(*clip);
        });
      }
      else
        inMacro([&](auto& macro) { return addEmptyClip(macro, m_launcher, h.at); });
      break;
    case Spot::Volume:
      enterVolume(
          m_launcher.lanes()[h.at.lane].id,
          Process::defaultLevel(Process::Level::Volume));
      break;
    case Spot::Scene:
    case Spot::Lane:
      rename(h.at);
      break;
    default:
      break;
  }
}

bool Presenter::on_key(QKeyEvent& ev)
{
  const auto mods = ev.modifiers() & ~Qt::KeypadModifier;
  if(editing())
  {
    if(ev.key() == Qt::Key_Escape)
      cancel();
    return true;
  }

  const auto& lanes = m_launcher.lanes();
  const auto rows = m_launcher.rows();

  CellIndex by{0, 0};
  switch(ev.key())
  {
    case Qt::Key_Left:
      by.row = -1;
      break;
    case Qt::Key_Right:
      by.row = 1;
      break;
    case Qt::Key_Up:
      by.lane = -1;
      break;
    case Qt::Key_Down:
      by.lane = 1;
      break;
    case Qt::Key_F2:
      if(m_cursor.row >= 0 || m_cursor.lane >= 0)
        rename(m_cursor);
      return true;
    case Qt::Key_D:
      if(mods != Qt::ControlModifier)
        return false;
      duplicateSelected();
      return true;
    case Qt::Key_M:
      if(mods != Qt::NoModifier)
        return false;
      setMuted(!ossia::all_of(
          selectedClips(), [](const LauncherClip* clip) { return clip->muted(); }));
      return true;
    case Qt::Key_L:
      if(mods != Qt::NoModifier)
        return false;
      setLoop(!ossia::all_of(selectedClips(), [](const LauncherClip* clip) {
        return clip->clip().settings().end == EndMode::Loop;
      }));
      return true;
    case Qt::Key_Escape:
      if(m_gesture == Gesture::None)
        return false;
      cancel();
      return true;
    default:
      return false;
  }
  if(mods & ~Qt::ShiftModifier)
    return false;

  CellIndex to = m_cursor;
  if(to.row < 0)
    to = {std::max(to.lane, 0), 0};
  else
  {
    to.lane = std::clamp(to.lane + by.lane, -1, int(lanes.size()));
    to.row = std::clamp(to.row + by.row, 0, int(rows.size()));
  }
  setCursor(to, mods == Qt::ShiftModifier);
  return true;
}

void Presenter::addScene(int row)
{
  auto cmd = Launcher::newScene(m_launcher, row);
  const auto id = cmd->scene();
  m_named.add(std::move(cmd));
  const auto rows = m_launcher.rows();
  const auto it = ossia::find_if(rows, [&](const Row& r) { return r.scene == id; });
  if(it == rows.end())
    return m_named.finish();
  setCursor({-1, int(it - rows.begin())}, false);
  askName(m_cursor);
}

void Presenter::afterName(std::function<void()> f)
{
  // The press that ends the edit of a name applies it once it is handled
  if(m_view->editor())
    QTimer::singleShot(0, this, std::move(f));
  else
    f();
}

void Presenter::askName(CellIndex cell)
{
  rename(cell);
  if(const auto editor = m_view->editor())
    m_named.finishWith(*editor);
  else
    m_named.finish();
}

bool Presenter::isScene(CellIndex i) const
{
  return i.lane < 0 && ossia::valid_index(i.row, m_launcher.rows());
}

void Presenter::duplicateSelected()
{
  const auto clips = selectedClips();
  const auto rows = m_launcher.rows();
  if(clips.empty() && m_cursor.row < 0
     && ossia::valid_index(m_cursor.lane, m_launcher.lanes()))
  {
    const auto id = m_launcher.lanes()[m_cursor.lane].id;
    editLanes([&](EditBuilder& e) { duplicateLane(e, m_launcher, id); });
    return;
  }
  if(!isScene(m_cursor) || clips != clipsOf(m_cursor.row))
  {
    if(!clips.empty())
      inMacro([&](auto& macro) { return duplicateClips(macro, m_launcher, clips); });
    return;
  }

  duplicateAndSelect(rows[m_cursor.row].scene);
}

void Presenter::duplicateAndSelect(const Id<Process::Scene>& scene)
{
  std::optional<Id<Process::Scene>> id;
  inMacro([&](auto& macro) { id = duplicateScene(macro, m_launcher, scene); });
  const auto now = m_launcher.rows();
  if(const auto it = ossia::find_if(now, [&](const Row& r) { return r.scene == *id; });
     it != now.end())
    setCursor({-1, int(it - now.begin())}, false);
}

void Presenter::addLane(int index)
{
  EditBuilder edit{m_context.context};
  Launcher::addLane(edit, m_launcher, index);
  m_named.add(std::make_unique<Command::EditLanes>(edit.finish()));
  const int at = index < 0 ? int(m_launcher.lanes().size()) - 1 : index;
  enterLane(at);
  m_view->showCell({at, -1});
  askName({at, -1});
}

void Presenter::rename(CellIndex cell)
{
  auto& stack = m_context.context.commandStack;
  const auto rows = m_launcher.rows();
  const auto& lanes = m_launcher.lanes();
  if(cell.lane < 0)
  {
    const auto src = Scenario::closestParentWithScenes(m_launcher);
    if(!src || !ossia::valid_index(cell.row, rows) || !rows[cell.row].known)
      return;
    const auto id = rows[cell.row].scene;
    m_view->edit(cell, rows[cell.row].name, [this, id, added = m_named.current()](const QString& name) {
      const auto src = Scenario::closestParentWithScenes(m_launcher);
      const auto scene = src ? src.settings->find(id) : nullptr;
      if(scene && scene->name != name)
        m_named.name(
            added, std::make_unique<Scenario::Command::RenameScene>(*src.interval, id, name));
    });
  }
  else if(!ossia::valid_index(cell.lane, lanes))
  {
    return;
  }
  else if(cell.row < 0)
  {
    const auto id = lanes[cell.lane].id;
    m_view->edit(cell, lanes[cell.lane].name, [this, id, added = m_named.current()](const QString& name) {
      if(!m_launcher.lane(id))
        return;
      EditBuilder e{m_context.context};
      changeLane(e, m_launcher, id, [&](Lane& l) { l.name = name; });
      if(auto res = e.finish(); !res.empty())
        m_named.name(added, std::make_unique<Command::EditLanes>(std::move(res)));
    });
  }
  else if(ossia::valid_index(cell.row, rows))
  {
    const QPointer<const LauncherClip> clip
        = m_launcher.at(lanes[cell.lane].id, rows[cell.row].scene);
    if(!clip)
      return;
    m_view->edit(cell, clip->metadata().getName(), [clip, &stack](const QString& name) {
      if(clip && !name.isEmpty() && clip->metadata().getName() != name)
        CommandDispatcher<>{stack}.submit(
            new Scenario::Command::ChangeElementName<Scenario::IntervalModel>{
                clip->content(), name});
    });
  }
}

void Presenter::toggleIgnoresScenes(const Id<Lane>& lane)
{
  if(m_launcher.lane(lane))
    editLanes([&](EditBuilder& e) {
      changeLane(
          e, m_launcher, lane, [](Lane& l) { l.ignoresScenes = !l.ignoresScenes; });
    });
}

void Presenter::setColor(CellIndex cell, const score::ColorRef& color)
{
  const auto rows = m_launcher.rows();
  if(cell.row < 0)
  {
    if(!ossia::valid_index(cell.lane, m_launcher.lanes()))
      return;
    editLanes([&](EditBuilder& e) {
      changeLane(e, m_launcher, m_launcher.lanes()[cell.lane].id, [&](Lane& l) {
        l.color = color;
      });
    });
  }
  else if(cell.lane < 0)
  {
    if(!ossia::valid_index(cell.row, rows))
      return;
    if(const auto src = Scenario::closestParentWithScenes(m_launcher))
      CommandDispatcher<>{m_context.context.commandStack}.submit(
          new Scenario::Command::SetSceneColor{
              *src.interval, rows[cell.row].scene, color});
  }
  else
    inMacro([&](auto& macro) {
      for(auto clip : selectedClips())
        macro.submit(new Scenario::Command::ChangeElementColor<Scenario::IntervalModel>{
            clip->content(), color});
    });
}

bool Presenter::copy()
{
  const auto clips = selectedClips();
  const auto scene = selectedScene();
  const auto lane = selectedLane();
  if(clips.empty() && !scene && !lane)
    return hasKeys();
  auto mime = std::make_unique<QMimeData>();
  if(!clips.empty())
  {
    // In a cell or in a track, the clips are all that is pasted.
    JSONReader r;
    copyCells(r, copied(clips));
    mime->setText(r.toString());
  }
  if(scene)
  {
    JSONReader r;
    Scenario::Command::copyScene(r, *m_launcher.scenesInterval(), *scene);
    mime->setData(score::mime::scene(), r.toByteArray());
  }
  else if(lane)
  {
    JSONReader r;
    copyLane(r, m_launcher, *lane);
    mime->setData(laneMimeType, r.toByteArray());
  }
  score::copyToClipboard(std::move(mime), m_context.context);
  return true;
}

std::optional<Id<Process::Scene>> Presenter::selectedScene() const
{
  if(!hasKeys() || !isScene(m_cursor) || !m_launcher.scenesInterval()
     || selectedClips() != clipsOf(m_cursor.row))
    return std::nullopt;
  const auto row = m_launcher.rows()[m_cursor.row];
  return row.known ? std::optional{row.scene} : std::nullopt;
}

std::optional<Id<Lane>> Presenter::selectedLane() const
{
  if(!hasKeys() || m_cursor.row >= 0 || !selectedClips().empty()
     || !ossia::valid_index(m_cursor.lane, m_launcher.lanes()))
    return std::nullopt;
  return m_launcher.lanes()[m_cursor.lane].id;
}

bool Presenter::canPasteWhole() const
{
  const auto mime = QApplication::clipboard()->mimeData();
  return mime
         && ((mime->hasFormat(score::mime::scene()) && m_launcher.scenesInterval())
             || mime->hasFormat(laneMimeType));
}

bool Presenter::pasteWhole()
{
  if(!canPasteWhole())
    return false;
  const score::CopiedObjects copied{m_context.context};
  const auto& mime = *copied;
  if(mime.hasFormat(laneMimeType))
  {
    const auto json = readJson(mime.data(laneMimeType));
    const int after = isScene(m_cursor) ? -1 : m_cursor.lane;
    const int cut = std::exchange(m_cut, {}).lane;
    const int at = ossia::valid_index(after, m_launcher.lanes()) ? after + 1 : cut;
    std::optional<Id<Lane>> id;
    inMacro([&](auto& macro) -> void { id = pasteLane(macro, m_launcher, json, at); });
    if(!id)
      return false;
    const auto& lanes = m_launcher.lanes();
    enterLane(int(ossia::find_if(lanes, [&](const Lane& l) { return l.id == *id; })
                  - lanes.begin()));
    m_view->showCell(m_cursor);
    return true;
  }
  const auto json = readJson(mime.data(score::mime::scene()));
  const auto& itv = *m_launcher.scenesInterval();
  std::optional<Id<Process::Scene>> id;
  const int cut = std::exchange(m_cut, {}).row;
  const int at = isScene(m_cursor) ? m_cursor.row + 1 : cut;
  inMacro([&](auto& macro) -> void {
    id = Scenario::Command::pasteScene(macro, itv, json, at);
  });
  if(!id)
    return false;
  const auto rows = m_launcher.rows();
  if(const auto it = ossia::find_if(rows, [&](const Row& r) { return r.scene == *id; });
     it != rows.end())
    setCursor({-1, int(it - rows.begin())}, false);
  return true;
}

void Presenter::copyToTracks(const CellClips& clips)
{
  const auto itv = qobject_cast<const Scenario::IntervalModel*>(m_launcher.parent());
  if(!itv || clips.empty())
    return;
  JSONReader r;
  copyCells(r, copied(clips));
  const auto json = readJson(r.toByteArray());
  inMacro([&](auto& macro) -> void {
    toTracks(macro, *itv, json, TimeVal::zero(), &m_launcher);
  });
}

bool Presenter::cut()
{
  if(editing())
    return true;
  if(const auto scene = selectedScene())
  {
    copy();
    m_cut = {-1, m_cursor.row};
    cancel();
    m_cursor = {};
    m_view->setCursorCell({});
    inMacro([&](auto& macro) -> void {
      Scenario::Command::cutScene(macro, *m_launcher.scenesInterval(), *scene);
    });
    select(CellClips{});
    return true;
  }
  if(const auto lane = selectedLane())
  {
    copy();
    m_cut = {m_cursor.lane, -1};
    leaveLane();
    editLanes([&](EditBuilder& e) { removeLane(e, m_launcher, *lane); });
    return true;
  }
  if(selectedClips().empty())
    return hasKeys();
  return copy() && removeClips();
}

bool Presenter::paste()
{
  if(editing())
    return true;
  const bool inCell = m_cursor.row >= 0 && m_cursor.lane >= 0;
  if((!inCell || !isCopy(clipboard(m_context.context))) && pasteWhole())
    return true;
  if(!isCopy(clipboard(m_context.context)))
    return false;
  if(inCell)
    pasteIn(m_cursor);
  else
    pasteIn(std::nullopt);
  return true;
}

void Presenter::pasteIn(std::optional<CellIndex> cell)
{
  const auto json = clipboard(m_context.context);
  if(!isCopy(json))
    return;
  inMacro([&](auto& macro) {
    return cell ? pasteAt(macro, m_launcher, json, *cell)
                : pasteByName(macro, m_launcher, json);
  });
}

bool Presenter::remove()
{
  if(editing())
    return true;
  const auto clips = selectedClips();
  if(hasKeys() && isScene(m_cursor) && clips == clipsOf(m_cursor.row))
  {
    const auto id = m_launcher.rows()[m_cursor.row].scene;
    cancel();
    m_cursor = {};
    m_view->setCursorCell({});
    inMacro([&](auto& macro) { removeScene(macro, m_launcher, id); });
    select(CellClips{});
    return true;
  }
  if(clips.empty())
  {
    // Selected by a click in its grid, the launcher is not what the key removes.
    if(!hasKeys())
      return false;
    if(m_cursor.row < 0 && ossia::valid_index(m_cursor.lane, m_launcher.lanes()))
    {
      const auto id = m_launcher.lanes()[m_cursor.lane].id;
      leaveLane();
      editLanes([&](EditBuilder& e) { removeLane(e, m_launcher, id); });
    }
    return true;
  }
  return removeClips();
}

bool Presenter::removeClips()
{
  cancel();
  EditBuilder edit{m_context.context};
  for(auto clip : selectedClips())
    edit.remove(*clip);
  CommandDispatcher<>{m_context.context.commandStack}.submit(
      new Command::RemoveClips{edit.finish()});
  return true;
}

bool Presenter::selectAll()
{
  if(editing())
    return true;
  CellClips clips;
  for(const auto& clip : m_launcher.clips)
    clips.push_back(&clip);
  if(clips.empty())
    return false;
  select(clips);
  return true;
}

bool Presenter::deselectAll()
{
  if(m_gesture == Gesture::None)
  {
    if(m_cursor.row < 0)
    {
      m_cursor = {};
      m_view->setCursorCell({});
    }
    return false;
  }
  cancel();
  return true;
}

void Presenter::fillColorMenu(QMenu& menu, CellIndex cell)
{
  auto colors = menu.addMenu(tr("Color"));
  for(const auto& [color, name] : score::Skin::instance().getDefaultPaletteColors())
    colors->addAction(swatch(color), name, this, [this, cell, name = name] {
      if(const auto c = score::ColorRef::ColorFromString(name))
        setColor(cell, *c);
    });
}

void Presenter::fillClipMenu(QMenu& menu, const LauncherClip& c)
{
  const QPointer<const LauncherClip> clip = &c;
  const auto at = indexOf(m_launcher, c);
  const bool plays = m_launcher.status(c.lane()).playing == c.id();
  menu.addAction(plays ? tr("Stop") : tr("Launch"), this, [this, clip, plays] {
    if(clip)
      launch(
          m_launcher,
          {.clip = clip->id(), .kind = plays ? Request::Stop : Request::Start});
  });
  menu.addAction(tr("Open"), this, [this, clip] {
    if(clip)
      open(*clip);
  });
  menu.addAction(tr("Rename"), QKeySequence{Qt::Key_F2}, this, [this, at] {
    rename(at);
  });
  fillColorMenu(menu, at);
  menu.addSeparator();

  auto muted = menu.addAction(tr("Mute"), QKeySequence{Qt::Key_M});
  muted->setCheckable(true);
  muted->setChecked(c.muted());
  connect(muted, &QAction::triggered, this, &Presenter::setMuted);

  const auto choice = [&](const QString& title) {
    auto sub = menu.addMenu(title);
    return std::pair{sub, new QActionGroup{sub}};
  };
  const auto option = [&](auto& in, const QString& name, bool on, auto change) {
    auto act = in.first->addAction(name);
    act->setCheckable(true);
    act->setChecked(on);
    in.second->addAction(act);
    connect(act, &QAction::triggered, this, [this, change] {
      changeSelected<Command::SetClipsLaunch>(change);
    });
    return act;
  };

  auto mode = choice(tr("When pressed"));
  for(int i = 0; const auto& name : launchModes())
  {
    const auto m = LaunchMode(i++);
    auto act = option(
        mode, name, c.launch().mode == m, [m](CellPlacement& p) { p.launch.mode = m; });
    score::setHelp(act, launchModeHelp(m));
  }

  if(!c.launch().trigger.empty())
    menu.addAction(tr("Remove the trigger"), this, [this] {
      changeSelected<Command::SetClipsLaunch>(
          [](CellPlacement& p) { p.launch.trigger = {}; });
    });

  auto quant = choice(tr("Quantization"));
  option(
      quant, parentQuantization(c), !c.launch().quantization && !c.launch().atClipEnd,
      [](CellPlacement& p) {
    p.launch.quantization.reset();
    p.launch.atClipEnd = false;
  });
  option(
      quant, tr("End of the clip which plays"), c.launch().atClipEnd,
      [](CellPlacement& p) { p.launch.atClipEnd = true; });
  for(const auto& [name, q] : quantizations())
    option(
        quant, name, c.launch().quantization == q && !c.launch().atClipEnd,
        [q = q](CellPlacement& p) {
      p.launch.quantization = q;
      p.launch.atClipEnd = false;
    })->setIcon(score::quantizationIcon(q));

  auto follow = choice(tr("Follow action"));
  for(const auto& [name, k] : followKinds())
    // Which one is chosen in the inspector.
    if(k != FollowKind::Clip || c.launch().follow.kind == k)
      option(follow, name, c.launch().follow.kind == k, [k = k](CellPlacement& p) {
        p.launch.follow.kind = k;
      });

  auto loop = menu.addAction(tr("Loop"), QKeySequence{Qt::Key_L});
  loop->setCheckable(true);
  loop->setChecked(c.clip().settings().end == EndMode::Loop);
  connect(loop, &QAction::triggered, this, [this](bool b) { setLoop(b); });

  auto end = choice(tr("At the end of the content"));
  for(const auto& [name, e] :
      {std::pair{tr("Stop"), EndMode::Stop}, {tr("Loop"), EndMode::Loop},
       {tr("Hold"), EndMode::Hold}})
    option(end, name, c.clip().settings().end == e, [e = e](CellPlacement& p) {
      p.settings.end = e;
    });

  addFadeAction(menu, c.clip(), m_context.context);
  menu.addSeparator();
  menu.addAction(tr("Duplicate"), QKeySequence{Qt::CTRL | Qt::Key_D}, this, [this] {
    inMacro([&](auto& macro) {
      return duplicateClips(macro, m_launcher, selectedClips());
    });
  });
  menu.addAction(tr("Copy to tracks"), this, [this] {
    copyToTracks(selectedClips());
  });
  menu.addSeparator();
  menu.addAction(tr("Cut"), QKeySequence::Cut, this, [this] { cut(); });
  menu.addAction(tr("Copy"), QKeySequence::Copy, this, [this] { copy(); });
  auto paste = menu.addAction(
      tr("Paste here"), QKeySequence::Paste, this, [this, at] { pasteIn(at); });
  paste->setEnabled(isCopy(clipboard(m_context.context)));
  menu.addAction(
      tr("Remove clips"), QKeySequence::Delete, this, [this] { remove(); });

  menu.addSeparator();
  const auto before = std::exchange(m_selectedBefore, std::nullopt);
  for(const auto& record : m_context.context.app.interfaces<Scenario::TakeHostMenuList>())
    record.setupIntervalMenu(menu, c.clip().content(), before, m_context.context);
}

void Presenter::fillCellMenu(QMenu& menu, CellIndex cell)
{
  auto paste = menu.addAction(tr("Paste here"), this, [this, cell] { pasteIn(cell); });
  auto names = menu.addAction(
      tr("Paste in the scenes of the same names"), this, [this] { pasteIn({}); });
  const auto json = clipboard(m_context.context);
  paste->setEnabled(isCopy(json));
  names->setEnabled(isCopy(json) && json.HasMember("Scenes"));
  menu.addAction(tr("Add an empty clip"), this, [this, cell] {
    inMacro([&](auto& macro) { return addEmptyClip(macro, m_launcher, cell); });
  });

  const auto rows = m_launcher.rows();
  const auto& lanes = m_launcher.lanes();
  if(!ossia::valid_index(cell.lane, lanes) || !ossia::valid_index(cell.row, rows))
    return;
  menu.addSeparator();
  const auto lane = lanes[cell.lane].id;
  const auto scene = rows[cell.row].scene;
  auto stops = menu.addAction(tr("The scene stops the lane"));
  stops->setCheckable(true);
  stops->setChecked(!ossia::contains(lanes[cell.lane].kept, scene));
  stops->setEnabled(!lanes[cell.lane].ignoresScenes);
  connect(stops, &QAction::triggered, this, [this, lane, scene](bool b) {
    if(m_launcher.lane(lane))
      editLanes([&](EditBuilder& e) { keepPlaying(e, m_launcher, lane, scene, !b); });
  });
}

void Presenter::fillSceneMenu(QMenu& menu, int row)
{
  const auto rows = m_launcher.rows();
  if(!ossia::valid_index(row, rows))
    return;
  const auto id = rows[row].scene;
  const bool known = rows[row].known;
  if(known)
  {
    menu.addAction(tr("Launch the scene"), this, [this, id] {
      launchScene(m_launcher, id);
    });
    const auto src = Scenario::closestParentWithScenes(m_launcher);
    const auto scene = src ? src.settings->find(id) : nullptr;
    if(src)
      Scenario::addLaunchAndMove(menu, *src.interval, id);
    menu.addAction(tr("Play (Messages)"), this, [this, id] {
      const auto src = Scenario::closestParentWithScenes(m_launcher);
      if(const auto scene = src ? src.settings->find(id) : nullptr)
        m_context.context.app
            .guiApplicationPlugin<Scenario::ScenarioApplicationPlugin>()
            .execution()
            .playMessages(scene->messages);
    })->setEnabled(scene && !scene->messages.empty());
    menu.addAction(tr("Rename"), QKeySequence{Qt::Key_F2}, this, [this, row] {
      rename({-1, row});
    });
    fillColorMenu(menu, {-1, row});
    if(scene && scene->trigger.hasChildren())
    {
      menu.addAction(
          scene->triggerActive ? tr("Disable trigger") : tr("Enable trigger"), this,
          [this, id, enable = !scene->triggerActive] {
        if(const auto src = Scenario::closestParentWithScenes(m_launcher))
          CommandDispatcher<>{m_context.context.commandStack}.submit(
              new Scenario::Command::SetSceneTriggerActive{*src.interval, id, enable});
      });
      menu.addAction(tr("Remove the trigger"), this, [this, id] {
        if(const auto src = Scenario::closestParentWithScenes(m_launcher))
          Scenario::setSceneTrigger(*src.interval, id, {});
      });
    }
  }
  else
  {
    menu.addAction(tr("Add the missing scenes to the interval"), this, [this] {
      inMacro([&](auto& macro) { addUnknownScenes(macro, m_launcher); });
    });
  }
  menu.addSeparator();
  if(known)
  {
    menu.addAction(tr("Insert a scene before"), this, [this, row] { addScene(row); });
    menu.addAction(tr("Insert a scene after"), this, [this, row] { addScene(row + 1); });
  }
  menu.addAction(tr("Duplicate"), QKeySequence{Qt::CTRL | Qt::Key_D}, this, [this, id] {
    duplicateAndSelect(id);
  });
  menu.addAction(tr("Copy to tracks"), this, [this, row] {
    copyToTracks(clipsOf(row));
  })->setEnabled(!clipsOf(row).empty());
  menu.addSeparator();
  if(known)
    Scenario::fillSceneQuantizationMenu(
        *menu.addMenu(tr("Start on")), m_launcher, m_context.context, id);
  menu.addSeparator();
  if(known)
    addCopyActions(menu, {-1, row});
  menu.addAction(
      tr("Remove the scene and its clips"), QKeySequence::Delete, this, [this, id] {
    inMacro([&](auto& macro) { removeScene(macro, m_launcher, id); });
  });
}

void Presenter::addCopyActions(QMenu& menu, CellIndex at)
{
  // The one of the menu is the one that is selected.
  const auto on = [this, at](auto f) {
    return [this, at, f] {
      m_view->setFocus();
      if(m_cursor != at)
        setCursor(at, false);
      (this->*f)();
    };
  };
  menu.addAction(tr("Cut"), QKeySequence::Cut, this, on(&Presenter::cut));
  menu.addAction(tr("Copy"), QKeySequence::Copy, this, on(&Presenter::copy));
  menu.addAction(tr("Paste"), QKeySequence::Paste, this, on(&Presenter::paste))
      ->setEnabled(canPasteWhole() || isCopy(clipboard(m_context.context)));
  menu.addSeparator();
}

void Presenter::fillLaneMenu(QMenu& menu, int lane)
{
  const auto& lanes = m_launcher.lanes();
  if(!ossia::valid_index(lane, lanes))
    return;
  const auto id = lanes[lane].id;
  const auto edit = [this, id](auto f) {
    return [this, id, f] {
      if(m_launcher.lane(id))
        editLanes([&](EditBuilder& e) { f(e, m_launcher, id); });
    };
  };
  menu.addAction(tr("Rename"), QKeySequence{Qt::Key_F2}, this, [this, lane] {
    rename({lane, -1});
  });
  fillColorMenu(menu, {lane, -1});
  auto ignores = menu.addAction(tr("Ignore the scenes"));
  ignores->setIcon(score::glyphIcon([](QPainter& p, const QColor& color) {
    paintIgnoresScenes(p, {}, color);
  }));
  ignores->setCheckable(true);
  ignores->setChecked(lanes[lane].ignoresScenes);
  connect(
      ignores, &QAction::triggered, this, [this, id] { toggleIgnoresScenes(id); });
  menu.addSeparator();
  menu.addAction(tr("Insert a lane"), this, [this, lane] { addLane(lane + 1); });
  menu.addAction(
      tr("Duplicate"), QKeySequence{Qt::CTRL | Qt::Key_D}, this,
      edit([](EditBuilder& e, const Model& l, const Id<Lane>& id) {
    duplicateLane(e, l, id);
  }));
  menu.addSeparator();
  addCopyActions(menu, {lane, -1});
  menu.addAction(
      tr("Remove the lane and its clips"), QKeySequence::Delete, this,
      edit([](EditBuilder& e, const Model& l, const Id<Lane>& id) {
    removeLane(e, l, id);
  }));
}

void Presenter::fillContextMenu(
    QMenu& menu, QPoint, QPointF scenepos, const Process::LayerContextMenuManager&)
{
  const auto h = m_view->hit(m_view->mapFromScene(scenepos));
  if(h.clip)
    return fillClipMenu(menu, *h.clip);
  switch(h.spot)
  {
    case Spot::Cell:
    case Spot::StopHere:
      return fillCellMenu(menu, h.at);
    case Spot::Scene:
    case Spot::LaunchScene:
      return fillSceneMenu(menu, h.at.row);
    case Spot::Volume: {
      const auto& lane = m_launcher.lanes()[h.at.lane];
      Process::addLevelAction(
          menu, *m_view, m_view->rect(Spot::Volume, h.at), Process::Level::Volume,
          lane.gain,
          [this, id = lane.id](double gain) { enterVolume(id, gain); });
      menu.addSeparator();
      return fillLaneMenu(menu, h.at.lane);
    }
    case Spot::Lane:
    case Spot::LanePort:
    case Spot::IgnoreScenes:
    case Spot::StopLane:
      return fillLaneMenu(menu, h.at.lane);
    default:
      break;
  }

  menu.addAction(tr("Add a lane"), this, [this] { addLane(-1); });
  menu.addAction(tr("Add a scene"), this, [this] { addScene(-1); });
  auto capture = menu.addAction(tr("Add a scene with what plays"), this, [this] {
    inMacro([&](auto& macro) { captureScene(macro, m_launcher); });
  });
  capture->setEnabled(ossia::any_of(m_launcher.lanes(), [this](const Lane& l) {
    return m_launcher.status(l.id).playing.has_value();
  }));
  auto paste = menu.addAction(tr("Paste"), this, [this] { this->paste(); });
  paste->setEnabled(canPasteWhole() || isCopy(clipboard(m_context.context)));
  menu.addSeparator();
  Scenario::addSceneQuantizationMenu(menu, m_launcher, m_context.context);
  menu.addAction(tr("Stop all the lanes"), this, [this] { stopAll(); });
  auto record = menu.addAction(tr("Write to tracks"));
  record->setCheckable(true);
  record->setChecked(m_launcher.recording());
  record->setEnabled(m_launcher.canRecord());
  score::setHelp(
      record,
      m_launcher.canRecord()
          ? tr("Record what is launched, and write it in tracks when it stops")
          : tr("Only a launcher that is directly in an interval records: what is "
               "played is written in tracks next to it"));
  connect(record, &QAction::toggled, this, [this](bool b) {
    const_cast<Model&>(m_launcher).setRecording(b);
  });
}
}
