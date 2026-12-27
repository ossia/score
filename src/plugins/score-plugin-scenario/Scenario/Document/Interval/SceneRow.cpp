#include "SceneRow.hpp"

#include <State/MessageListSerialization.hpp>

#include <Scenario/Inspector/Scene/SceneInspector.hpp>
#include <Scenario/Application/ScenarioApplicationPlugin.hpp>
#include <Scenario/Commands/Scene/SceneCommands.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/SceneButton.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>
#include <Scenario/Document/ScenarioDocument/MusicalGrid.hpp>
#include <Scenario/Execution/ScenarioExecution.hpp>
#include <Scenario/Inspector/Scene/SceneSettingsWidget.hpp>

#include <Magnetism/MagnetismAdjuster.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/graphics/GraphicsItem.hpp>
#include <score/graphics/widgets/PixmapIconItem.hpp>
#include <score/model/Skin.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/serialization/JSONVisitor.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/ApplicationStyle.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QApplication>
#include <QClipboard>
#include <QDrag>
#include <QGraphicsScene>
#include <QGraphicsSceneDragDropEvent>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsView>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QScopedValueRollback>
#include <QStyleOptionGraphicsItem>

#include <algorithm>
#include <cmath>
#include <functional>

namespace Scenario
{
namespace
{
constexpr double grab_width = 5.;
constexpr double power_width = 14.;
//! Of the signs, as of the texts
constexpr double row_middle = SceneRow::Height / 2.;
constexpr double add_width = 14.;
constexpr double least_square = 14.;
const QString scene_mime = QStringLiteral("application/x-score-scene");

double squareWidth(int scene)
{
  return std::max(least_square, Process::NumberedLabel::numberWidth(scene) + 5.);
}

const IntervalModel* marker_interval{};

//! What is at the latest end of the interval is never reached: it does not attract
Process::MagneticInfo magnetic(const IntervalModel& interval, TimeVal date)
{
  auto& magnetism = const_cast<Process::MagnetismAdjuster&>(
      interval.context().app.interfaces<Process::MagnetismAdjuster>());
  const QScopedValueRollback placed{marker_interval, &interval};
  auto to = magnetism.getPosition(&interval, date);
  to.time = std::max(TimeVal::zero(), to.time);
  return interval.reaches(to.time) ? to : Process::MagneticInfo{date, false};
}

void submit(const IntervalModel& interval, score::Command* command)
{
  CommandDispatcher<>{interval.context().commandStack}.submit(command);
}

//! f(id) for the scene chosen
template <typename F>
void addSceneActions(QMenu& menu, const IntervalModel& interval, F f)
{
  const auto s = interval.scenes();
  if(!s)
    return;
  for(int i = 0; i < std::ssize(s->scenes); i++)
  {
    const auto& scene = s->scenes[i];
    auto act = menu.addAction(
        sceneIcon(scene.color.getBrush().color()),
        Process::sceneText(i, scene.name).replace('&', QStringLiteral("&&")));
    QObject::connect(act, &QAction::triggered, &interval, [f, id = scene.id] { f(id); });
  }
}

void askName(
    const IntervalModel& interval, const QString& title, const QString& name,
    std::function<void(QString)> f)
{
  auto dialog = new QInputDialog{QApplication::activeWindow()};
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  dialog->setObjectName(QStringLiteral("SceneNameDialog"));
  dialog->setWindowTitle(title);
  dialog->setLabelText(QObject::tr("Name"));
  dialog->setTextValue(name);
  QObject::connect(
      dialog, &QInputDialog::textValueSelected, &interval,
      [f = std::move(f)](const QString& name) { f(name.trimmed()); });
  dialog->open();
}

void addMarkerActions(QMenu& menu, const IntervalModel& interval, TimeVal date)
{
  addSceneActions(menu, interval, [&interval, date](const Id<Process::Scene>& id) {
    submit(interval, new Command::AddSceneMarker{interval, date, id});
  });
  if(!menu.isEmpty())
    menu.addSeparator();
  QObject::connect(
      menu.addAction(QObject::tr("New scene...")), &QAction::triggered, &interval,
      [&interval, date] { askNewScene(interval, date); });
}

void select(const IntervalModel& interval)
{
  score::SelectionDispatcher{interval.context().selectionStack}.select(interval);
}
}

void addSceneMarkerMenu(QMenu& menu, const IntervalModel& interval, TimeVal date)
{
  auto& scenes = *menu.addMenu(QObject::tr("Add scene marker"));
  // Of the interval whose scenes these are
  const auto& level = sceneLevel(interval);
  const auto time = magnetic(interval, date).time;
  const auto at = dateInParent(interval, time, level);
  scenes.setEnabled(interval.reaches(date) && at && level.reaches(*at));
  if(at)
    addMarkerActions(scenes, level, *at);
}

void askNewScene(const IntervalModel& interval, std::optional<TimeVal> date)
{
  const auto s = interval.scenes();
  askName(
      interval, QObject::tr("New scene"),
      Process::newSceneName(s ? *s : Process::SceneSettings{}),
      [&interval, date](const QString& name) {
    if(date)
      submit(interval, new Command::AddSceneAndMarker{interval, *date, name});
    else
      submit(interval, Command::AddScene::inTime(interval, name).release());
  });
}

bool dropSceneMarker(
    const IntervalModel& interval, TimeVal date, const QMimeData& mime)
{
  if(!mime.hasFormat(score::mime::messagelist()) || !interval.scenes()
     || !interval.reaches(date))
    return false;
  const auto messages = Mime<State::MessageList>::Deserializer{mime}.deserialize();
  if(messages.size() != 1
     || launchedInterval(messages[0].address.address, interval.context()) != &interval)
    return false;
  const auto scene = interval.scenes()->find(messages[0].value);
  if(!scene)
    return false;
  submit(
      interval,
      new Command::AddSceneMarker{
          interval, magnetic(interval, date).time, scene->id});
  return true;
}

struct SceneRow::Squares
{
  std::pair<double, double> visible;
  QRectF rect;
  std::vector<std::pair<int, QRectF>> scenes;
  //! Among them
  std::optional<SceneTag> open;
  QRectF more;
  QRectF add;
  QRectF power;
};

SceneRow::SceneRow(const IntervalModel& interval, QGraphicsItem* parent)
    : QGraphicsItem{parent}
    , m_interval{interval}
{
  setZValue(200);
  setFlags(ItemUsesExtendedStyleOption | ItemIsFocusable);
  setAcceptHoverEvents(true);
  setAcceptedMouseButtons(Qt::LeftButton | Qt::RightButton);
  setAcceptDrops(true);
  interval.context().dispatcher.beforeOtherEdits(*this, [this] { finishDrag(); });

  m_waitingMarker = interval.waitingMarker();
  m_blinking.setInterval(scene_blink_period);
  connect(&m_blinking, &QTimer::timeout, this, [this] {
    const auto s = m_interval.scenes();
    if(s && m_waiting)
      repaint(squareRect(s->indexOf(*m_waiting)));
    for(int i = 0; s && i < std::ssize(s->markers); i++)
      if(look(i) == SceneLook::Waiting)
        repaint(bandRect(i));
  });

  con(interval, &IntervalModel::scenesChanged, this, [this] { on_scenesChanged(); });
  con(interval, &IntervalModel::sceneStatusChanged, this, [this] { on_statusChanged(); });
  con(interval, &IntervalModel::followsMarkersChanged, this, [this] { update(); });
  con(interval, &IntervalModel::waitingMarkerChanged, this, [this] {
    changeLooks([&] { m_waitingMarker = m_interval.waitingMarker(); });
    updateBlinking();
  });
  con(score::Skin::instance(), &score::Skin::changed, this, [this] {
    m_layout.reset();
    update();
  });
  con(interval, &IntervalModel::quantizationRateChanged, this, [this] {
    m_layout.reset();
    update();
  });
  con(interval, &IntervalModel::triggerStatesChanged, this, [this] { refreshTriggers(); });
  con(interval.duration, &IntervalDurations::playPercentageChanged, this,
      [this] { on_positionChanged(); });
  onTriggerAddressesChanged(
      interval.context(), *this, [this](const QObject* holder) {
    if(!holder || holder == &m_interval)
      refreshTriggers();
  });
  con(interval.duration, &IntervalDurations::maxDurationChanged, this,
      [this] { update(); });
  on_scenesChanged();
  on_statusChanged();
}

void SceneRow::repaint(const QRectF& r)
{
  if(auto s = scene(); s && isVisible() && !r.isEmpty())
    s->update(mapRectToScene(r));
}

bool SceneRow::shownInBox(const IntervalModel& interval) noexcept
{
  return interval.scenes();
}

SceneRow::~SceneRow()
{
  finishDrag();
  delete m_snapLine;
}

bool SceneRow::placesMarkerIn(const IntervalModel& interval) noexcept
{
  return marker_interval == &interval;
}

void SceneRow::setZoomRatio(ZoomRatio ratio)
{
  m_layout.reset();
  m_ratio = ratio;
  update();
}

void SceneRow::setWidth(double w, double room)
{
  room = std::max(w, room);
  if(w == m_width && room == m_room)
    return;
  prepareGeometryChange();
  m_layout.reset();
  m_width = w;
  m_room = room;
}

double SceneRow::reach() const
{
  const auto end = m_interval.latestEnd();
  return end.infinite() ? m_room : std::min(end.toPixels(m_ratio), m_room);
}

bool SceneRow::isOut(int marker) const
{
  return !m_interval.reaches(m_interval.sceneMarkers()[marker].date);
}

bool SceneRow::isBeyond(const Process::SceneMarker& marker) const
{
  return m_room <= m_width && marker.date > m_interval.duration.defaultDuration();
}

TimeVal SceneRow::within(TimeVal date) const
{
  const auto end = m_interval.latestEnd();
  if(!end.infinite() && date >= end)
    date = end - TimeVal::fromPixels(1., m_ratio);
  return std::max(TimeVal::zero(), date);
}

Process::MagneticInfo SceneRow::attracted(TimeVal date) const
{
  date = within(date);
  const auto to = magnetic(m_interval, date);
  return within(to.time) == to.time ? to : Process::MagneticInfo{date, false};
}

void SceneRow::setSnapLine(const Process::MagneticInfo& at)
{
  if(!at.snapLine)
  {
    if(m_snapLine)
      m_snapLine->setVisible(false);
    return;
  }
  const auto view = parentItem();
  if(!view)
    return;
  if(!m_snapLine)
  {
    m_snapLine = new QGraphicsLineItem{view};
    m_snapLine->setZValue(zValue());
    m_snapLine->setAcceptedMouseButtons(Qt::NoButton);
  }
  m_snapLine->setPen(
      QPen{score::Skin::instance().Gray.color(), 1., Qt::DashLine});
  const double x = this->x() + std::round(at.time.toPixels(m_ratio)) + 0.5;
  m_snapLine->setLine(x, y() + Height, x, view->boundingRect().bottom());
  m_snapLine->setVisible(true);
}

Process::MagneticInfo SceneRow::dateAt(double x) const
{
  return attracted(TimeVal::fromPixels(x, m_ratio));
}

void SceneRow::on_scenesChanged()
{
  m_layout.reset();
  m_pressed = {};
  refreshTriggers();
  on_positionChanged();
  update();
}

void SceneRow::refreshTriggers()
{
  const auto s = m_interval.scenes();
  std::vector<TriggerLook> now;
  if(s)
  {
    now.reserve(s->scenes.size());
    for(const auto& scene : s->scenes)
      now.push_back(triggerLook(m_interval, scene));
  }
  if(now == m_triggers)
    return;
  m_triggers = std::move(now);
  update();
}

TriggerLook SceneRow::trigger(int i) const
{
  return ossia::valid_index(i, m_triggers) ? m_triggers[i] : TriggerLook::None;
}

SceneLook SceneRow::sceneLook(const Id<Process::Scene>& scene) const
{
  return m_waiting == scene   ? SceneLook::Waiting
         : m_playing == scene ? SceneLook::Playing
                              : SceneLook::None;
}

SceneLook SceneRow::look(int i) const
{
  if(i < 0)
    return SceneLook::None;
  const auto& marker = m_interval.sceneMarkers()[i];
  // What waits for the interval to play is shown on its first marker too
  return m_waitingMarker == marker.date ? SceneLook::Waiting
         : i == m_lit          ? SceneLook::Playing
                               : SceneLook::None;
}

template <typename F>
void SceneRow::changeLooks(F f)
{
  const auto s = m_interval.scenes();
  if(!s)
    return f();
  const auto looks = [&] {
    std::vector<SceneLook> res;
    res.reserve(s->markers.size() + s->scenes.size());
    for(int i = 0; i < std::ssize(s->markers); i++)
      res.push_back(look(i));
    for(const auto& scene : s->scenes)
      res.push_back(sceneLook(scene.id));
    return res;
  };
  const auto before = looks();
  f();
  const auto after = looks();
  const int markers = int(s->markers.size());
  for(int i = 0; i < std::ssize(after); i++)
    if(before[i] != after[i])
      repaint(i < markers ? bandRect(i) : squareRect(i - markers));
}

void SceneRow::on_statusChanged()
{
  const auto& status = m_interval.sceneStatus();
  const auto playing = status.running ? status.current : std::nullopt;
  changeLooks([&] {
    m_playing = playing;
    m_waiting = status.pending;
    m_lit = litMarker();
  });
  updateBlinking();
}

void SceneRow::updateBlinking()
{
  const bool blinks = m_waiting || m_waitingMarker;
  if(blinks != m_blinking.isActive())
    blinks ? m_blinking.start() : m_blinking.stop();
}

int SceneRow::litMarker() const
{
  const auto& status = m_interval.sceneStatus();
  if(!status.running || status.asker != Process::SceneAsker::Marker)
    return -1;
  const auto& markers = m_interval.sceneMarkers();
  int i = int(
              std::ranges::upper_bound(
                  markers, playDate(m_interval), {}, &Process::SceneMarker::date)
              - markers.begin())
          - 1;
  // Those that were held back have started nothing
  while(i >= 0 && status.current != markers[i].scene)
    i--;
  return i;
}

void SceneRow::on_positionChanged()
{
  if(const int lit = litMarker(); lit != m_lit)
    changeLooks([&] { m_lit = lit; });
}

QRectF SceneRow::boundingRect() const
{
  return {-grab_width, 0., m_room + 2. * grab_width, Height};
}

QPainterPath SceneRow::shape() const
{
  QPainterPath res;
  res.setFillRule(Qt::WindingFill);
  res.addRect({-grab_width, 0., reach() + 2. * grab_width, Height});
  if(const auto s = m_interval.scenes())
    for(int i = int(std::ssize(s->markers)) - 1; i >= 0 && isOut(i); i--)
      if(const auto t = tag(i); t.rect.x() < m_room)
        res.addRect(t.rect.adjusted(-grab_width, 0., 0., 0.));
  if(const auto& u = squares(); !u.rect.isEmpty())
    res.addRect(u.rect);
  return res;
}

double SceneRow::leftOf(int i) const
{
  const auto& markers = m_interval.sceneMarkers();
  const double x = std::round(markers[i].date.toPixels(m_ratio));
  const bool last = i + 1 == std::ssize(markers) || isOut(i + 1) || isBeyond(markers[i + 1]);
  // An interval without an end is shown further
  if(!last || isOut(i) || isBeyond(markers[i])
     || (m_interval.latestEnd().infinite() && m_room > m_width))
    return x;
  const auto& style = SceneTag::row;
  const int scene = m_interval.scenes()->indexOf(markers[i].scene);
  const double whole = style.lead + style.launch + style.margin
                       + Process::NumberedLabel::numberWidth(scene);
  const double least
      = i > 0 ? std::round(markers[i - 1].date.toPixels(m_ratio)) + 2. * grab_width : 0.;
  return std::min(x, std::max(std::floor(reach() - whole - 1.), least));
}

double SceneRow::endOf(int i) const
{
  const auto& markers = m_interval.sceneMarkers();
  double end = isOut(i) ? m_room : reach();
  if(i + 1 < std::ssize(markers))
    end = std::min(end, leftOf(i + 1));
  const double x = leftOf(i);
  if(const auto& u = squares(); u.rect.left() > x && u.rect.left() - 3. < end)
    end = u.rect.left() - 3.;
  return end;
}

SceneTag SceneRow::tag(int i) const
{
  const auto& s = *m_interval.scenes();
  const int index = s.indexOf(s.markers[i].scene);
  const auto& scene = s.scenes[index];
  const double x = leftOf(i);
  // What starts before the left of the view stays readable there
  const double covered = std::max(0., visible().first - x);
  SceneTag t{
      .index = index,
      .color = scene.color.getBrush().color(),
      .look = look(i),
      .trigger = trigger(index),
      .selected = i == selectedMarker(),
      .muted = isOut(i) || !m_interval.followsMarkers(),
      .editor = typedIn(scene.id, s.markers[i].date)};
  t.layOut(
      SceneTag::row, {x, 0.}, endOf(i) - x - 1., scene.name, covered,
      t.selected ? sceneQuantizationName(m_interval, scene.id) : QString{});
  return t;
}

QRectF SceneRow::flagRect(int i) const
{
  return tag(i).rect;
}

QRectF SceneRow::bandRect(int i) const
{
  const double x = leftOf(i);
  return {x, 0., std::max(2., endOf(i) - x - 1.), Height};
}

QRectF SceneRow::launchRect(int i) const
{
  return tag(i).launchRect;
}

std::pair<double, double> SceneRow::visible() const
{
  double left = 0., right = m_room;
  if(scene() && !scene()->views().empty())
  {
    const auto view = getView(*this);
    const auto x = [&](int px) { return mapFromScene(view->mapToScene(px, 0)).x(); };
    left = std::max(left, x(0));
    right = std::min(right, x(view->viewport()->width()));
  }
  return {std::round(left), right};
}

QRectF SceneRow::powerRect() const
{
  return squares().power;
}

const SceneRow::Squares& SceneRow::squares() const
{
  auto [left, right] = visible();
  if(m_layout && m_layout->visible == std::pair{left, right})
    return *m_layout;
  m_layout = std::make_unique<Squares>();
  auto& res = *m_layout;
  res.visible = {left, right};
  const auto s = m_interval.scenes();
  if(!s)
    return res;

  left += (right - left) / 2.;

  if(const auto scene = m_open ? s->find(*m_open) : nullptr)
  {
    SceneTag t{
        .index = s->indexOf(scene->id),
        .color = scene->color.getBrush().color(),
        .trigger = trigger(s->indexOf(scene->id)),
        .selected = true,
        .editor = typedIn(scene->id, std::nullopt)};
    t.layOut(
        SceneTag::row, {}, right - left - power_width - 1., scene->name, 0.,
        sceneQuantizationName(m_interval, scene->id));
    res.open = std::move(t);
  }
  std::vector<std::pair<int, double>> all;
  all.reserve(s->scenes.size());
  double width = add_width + power_width, closed = width;
  for(int i = 0; i < std::ssize(s->scenes); i++)
  {
    all.emplace_back(
        i, res.open && res.open->index == i ? res.open->rect.width() : squareWidth(i));
    width += all.back().second + 1.;
    closed += squareWidth(i) + 1.;
  }

  // At the end, or else between two markers: where all have the room, or the most of it.
  // The same place for one that opens
  double room = 0.;
  double end = right;
  for(int i = int(std::ssize(s->markers)) - 1; i >= -1 && room < closed && end > left; i--)
  {
    const double x = i >= 0 ? leftOf(i) : left - grab_width;
    if(x - grab_width >= end)
      continue;
    const auto& style = SceneTag::row;
    const double after
        = i >= 0 ? x + style.lead + style.launch + style.margin
                       + Process::NumberedLabel::numberWidth(
                           s->indexOf(s->markers[i].scene))
                 : left;
    if(const double here = std::floor(end - std::max(left, after)); here > room)
    {
      room = here;
      right = end;
    }
    end = x - grab_width;
  }
  if(room < least_square + power_width)
  {
    res.open.reset();
    return res;
  }

  const auto isOpen = [&](const auto& square) {
    return res.open && res.open->index == square.first;
  };
  double left_for_signs = room - power_width;
  if(width > room && res.open)
  {
    const auto& scene = s->scenes[res.open->index];
    const auto shorten = [&](double to) {
      width -= res.open->rect.width();
      res.open->layOut(
          SceneTag::row, {}, to, scene.name, 0.,
          sceneQuantizationName(m_interval, scene.id));
      width += res.open->rect.width();
      all[res.open->index].second = res.open->rect.width();
    };
    // The others stay where they are if it is still usable: a second click is for it
    const auto& style = SceneTag::row;
    const double beside = std::floor(room - (width - res.open->rect.width()));
    if(beside >= style.lead + style.launch + style.margin + 3.
                     + Process::NumberedLabel::numberWidth(res.open->index))
      shorten(beside);
    else if(res.open->rect.width() + 1. > left_for_signs)
      shorten(left_for_signs - 1.);
  }
  const bool more = width > room;
  if(more && res.open)
    left_for_signs -= res.open->rect.width() + 1.;
  const bool adds = !more || left_for_signs >= 2. * least_square;
  if(more)
  {
    // The one that is open comes first
    width = power_width + (left_for_signs >= least_square ? least_square : 0.)
            + (adds ? add_width : 0.) + (res.open ? res.open->rect.width() + 1. : 0.);
    bool full = false;
    ossia::remove_erase_if(all, [&](const auto& square) {
      if(isOpen(square))
        return false;
      full = full || width + square.second + 1. > room;
      if(!full)
        width += square.second + 1.;
      return full;
    });
  }

  double x = std::floor(right - width);
  res.rect = {x, 0., width, Height};
  res.scenes.reserve(all.size());
  for(const auto& [scene, w] : all)
  {
    const QRectF place{x, 0., w, Height};
    res.scenes.emplace_back(scene, place);
    if(res.open && res.open->index == scene)
      res.open->layOut(
          SceneTag::row, place.topLeft(), w, s->scenes[scene].name, 0.,
          sceneQuantizationName(m_interval, s->scenes[scene].id));
    x += w + 1.;
  }
  if(more && left_for_signs >= least_square)
  {
    res.more = {x, 0., least_square, Height};
    x += least_square;
  }
  if(adds)
  {
    res.add = {x, 0., add_width, Height};
    x += add_width;
  }
  res.power = {x, 0., power_width, Height};
  return res;
}

QRectF SceneRow::squareRect(int scene) const
{
  const auto& u = squares();
  const auto it = ossia::find_if(u.scenes, [&](const auto& s) { return s.first == scene; });
  return it != u.scenes.end() ? it->second : QRectF{};
}

QRectF SceneRow::newSceneRect() const
{
  return squares().add;
}

SceneRow::Hit SceneRow::hit(QPointF pos) const
{
  if(!m_interval.scenes() || pos.y() < 0. || pos.y() > Height)
    return {};
  const auto& u = squares();
  if(u.rect.contains(pos))
  {
    for(const auto& [scene, rect] : u.scenes)
      if(pos.x() <= rect.right())
        return {
            Part::Square, scene,
            u.open && u.open->index == scene ? u.open->hit(pos) : SceneTag::Part::None};
    if(u.power.contains(pos))
      return {Part::Power};
    return {!u.more.isEmpty() && pos.x() < u.more.right() ? Part::More : Part::New};
  }
  const auto& markers = m_interval.sceneMarkers();
  int next = int(
      std::ranges::upper_bound(
          markers, TimeVal::fromPixels(pos.x(), m_ratio), {},
          &Process::SceneMarker::date)
      - markers.begin());
  if(next < std::ssize(markers) && leftOf(next) <= pos.x())
    next++;
  const int here = next - 1;
  const bool any = here >= 0;
  if(any)
  {
    switch(tag(here).hit(pos))
    {
      case SceneTag::Part::Launch:
        return {Part::Launch, here};
      case SceneTag::Part::Name:
        return {Part::Name, here};
      case SceneTag::Part::Quantization:
        return {Part::Quantization, here};
      case SceneTag::Part::Remove:
        return {Part::Remove, here};
      case SceneTag::Part::None:
        break;
    }
  }
  const auto distance = [&](int i) {
    const double left = leftOf(i);
    const double date = std::round(markers[i].date.toPixels(m_ratio));
    return std::max({0., left - pos.x(), pos.x() - date});
  };
  if(next < std::ssize(markers) && distance(next) < grab_width)
    return {Part::Name, next};
  if(any && distance(here) < grab_width)
    return {Part::Name, here};
  if(pos.x() < 0. || pos.x() > reach())
    return {};
  return {Part::Band, here};
}

void SceneRow::paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget*)
{
  const auto s = m_interval.scenes();
  if(!s)
    return;
  const auto& skin = score::Skin::instance();
  const auto palette = QApplication::palette();
  const auto& exposed = option->exposedRect;
  const auto back = sceneBackground();
  painter->setRenderHint(QPainter::Antialiasing, false);
  painter->fillRect(QRectF{0., 0., m_width, Height}, back);
  if(const double last = reach(); last > m_width)
  {
    // The interval may end there, or go on
    auto fading = back;
    fading.setAlphaF(0.5);
    painter->fillRect(QRectF{m_width, 0., last - m_width, Height}, fading);
  }

  const auto first = std::ranges::upper_bound(
      s->markers, TimeVal::fromPixels(exposed.left() - 1., m_ratio), {},
      &Process::SceneMarker::date);
  const auto hovered = [&](int i) {
    if(m_hovered.index != i)
      return SceneTag::Part::None;
    return m_hovered.part == Part::Launch         ? SceneTag::Part::Launch
           : m_hovered.part == Part::Quantization ? SceneTag::Part::Quantization
           : m_hovered.part == Part::Remove       ? SceneTag::Part::Remove
                                                  : SceneTag::Part::None;
  };
  std::optional<SceneTag> typed;
  for(int i = std::max(0, int(first - s->markers.begin()) - 1);
      i < std::ssize(s->markers); i++)
  {
    const auto t = tag(i);
    if(t.rect.x() > exposed.right() || (i > 0 && t.rect.x() >= m_room))
      break;
    if(t.editor)
      typed = t;
    else
      t.paint(*painter, back, hovered(i), score::buttonTile(*this, true));
  }
  if(m_offered)
    paintSceneAdd(
        *painter, {std::round(m_offered->toPixels(m_ratio)) + 0.5, row_middle}, back,
        score::ButtonTile::None);

  const auto& u = squares();
  if(u.rect != m_squares)
  {
    // The name beside them changes too
    update();
    m_squares = u.rect;
  }
  if(!u.rect.isEmpty())
    painter->fillRect(u.rect, back);
  for(const auto& [i, rect] : u.scenes)
  {
    const auto& scene = s->scenes[i];
    if(u.open && u.open->index == i)
    {
      auto t = *u.open;
      t.look = sceneLook(scene.id);
      t.trigger = trigger(i);
      t.muted = !m_interval.followsMarkers();
      const bool over = m_hovered.part == Part::Square && m_hovered.index == i
                        && m_hovered.of != SceneTag::Part::Name;
      t.paint(
          *painter, back, over ? m_hovered.of : SceneTag::Part::None,
          score::buttonTile(*this, true));
      continue;
    }
    SceneTag t{
        .index = i,
        .color = scene.color.getBrush().color(),
        .look = sceneLook(scene.id),
        .trigger = trigger(i),
        .muted = !m_interval.followsMarkers()};
    t.layOutPlain(SceneTag::row, rect, Process::NumberedLabel{i, {}});
    t.paint(*painter, back);
  }
  if(!u.more.isEmpty())
  {
    painter->setFont(skin.Medium8Pt);
    painter->setPen(score::inkOn(palette, back));
    painter->drawText(
        u.more, Qt::AlignCenter, QStringLiteral("\u2026"));
  }
  if(!u.add.isEmpty())
    paintSceneAdd(
        *painter, {std::floor(u.add.center().x()) + 0.5, row_middle}, back,
        score::buttonTile(*this, m_hovered.part == Part::New));
  if(!u.power.isEmpty())
    paintSceneMarkers(
        *painter, {u.power.x() + 7.5, row_middle}, m_interval.followsMarkers(), back,
        score::buttonTile(*this, m_hovered.part == Part::Power));
  // Over all the others
  if(typed)
  {
    painter->fillRect(typed->rect, back);
    typed->paint(*painter, back);
  }
}

void SceneRow::setOffered(std::optional<TimeVal> date)
{
  if(date == m_offered)
    return;
  const auto where = [&] {
    return m_offered ? QRectF{m_offered->toPixels(m_ratio) - 6., 0., 13., Height}
                     : QRectF{};
  };
  repaint(where());
  m_offered = date;
  repaint(where());
}

QString SceneRow::help(const Hit& at) const
{
  const auto s = m_interval.scenes();
  if(!s)
    return {};
  const auto status = QLatin1Char('\n') + sceneStatusHelp(m_interval);
  const auto of = [&](int i) {
    const auto& scene = s->scenes[i];
    const auto text = triggerHelp(scene.trigger, trigger(i), m_interval.context());
    return (text.isEmpty() ? text : QLatin1Char('\n') + text) + status;
  };
  const auto marker = [&] {
    const auto text = sceneMarkerText(m_interval, s->markers[at.index].date);
    return isOut(at.index)
               ? tr("%1, after the maximum duration: it does not play").arg(text)
               : text;
  };
  switch(at.part)
  {
    case Part::Power:
      return m_interval.followsMarkers()
                 ? tr("The markers are followed\nClick to turn them off.")
                 : tr("The markers are off\nWhat is launched plays as ever. Click to "
                      "follow the markers again.");
    case Part::Quantization:
      return tr("What a launch of this scene waits for");
    case Part::Remove:
      return tr("Remove marker");
    case Part::Launch:
      return tr("%1\nClick to play from there.").arg(marker())
             + of(s->indexOf(s->markers[at.index].scene));
    case Part::Name:
      return tr("%1\nStarts there by itself, without waiting. Drag to move it, "
                "double-click to rename it, right-click to change it.")
                 .arg(marker())
             + of(s->indexOf(s->markers[at.index].scene));
    case Part::Square: {
      if(at.of == SceneTag::Part::Quantization)
        return tr("What a launch of this scene waits for");
      if(at.of == SceneTag::Part::Remove)
        return tr("Remove the scene");
      const auto name = Process::sceneText(at.index, s->scenes[at.index].name);
      const auto what
          = at.of == SceneTag::Part::Launch ? tr("%1\nClick to launch it.")
            : tr("%1\nClick to open it, double-click to launch it, drag it to where it has "
                 "to start by itself.");
      return what.arg(name) + of(at.index);
    }
    case Part::More:
      return tr("Scenes\nClick to launch one.") + status;
    case Part::New:
      return tr("New scene\nClick to add one, without a date.") + status;
    default:
      return tr("Scenes\nClick to choose one that starts here by itself.") + status;
  }
}

void SceneRow::hover(QPointF pos)
{
  m_mouse = pos.x();
  if(m_openedAt && (pos - *m_openedAt).manhattanLength() > grab_width)
    m_openedAt.reset();
  const auto now = hit(pos);
  const auto& skin = score::Skin::instance();
  const bool moves = m_dragged ? m_dragged->moved : now.part == Part::Name;
  setCursor(moves ? skin.CursorScaleH : skin.CursorPointingHand);
  setToolTip(help(now));
  setOffered(
      now.part == Part::Band && !m_dragged
          ? std::optional{dateAt(pos.x()).time}
          : std::nullopt);
  // What the mouse goes over while a marker is moved does nothing
  const auto lit = m_dragged && m_dragged->moved ? Hit{} : now;
  if(lit == m_hovered)
    return;
  const auto redraw = [this] {
    using enum Part;
    const auto part = m_hovered.part;
    if((part == Launch || part == Quantization || part == Remove)
       && ossia::valid_index(m_hovered.index, m_interval.sceneMarkers()))
      repaint(flagRect(m_hovered.index));
    else if(part == Square)
      repaint(squareRect(m_hovered.index));
    else if(part == New)
      repaint(newSceneRect());
    else if(part == Power)
      repaint(powerRect());
  };
  redraw();
  m_hovered = lit;
  redraw();
}

void SceneRow::hoverMoveEvent(QGraphicsSceneHoverEvent* event)
{
  hover(event->pos());
}

void SceneRow::hoverLeaveEvent(QGraphicsSceneHoverEvent*)
{
  m_hovered = {};
  setOffered({});
  update();
}

void SceneRow::launch(int scene)
{
  launchOrStartScene(m_interval, scene);
}

void SceneRow::playFrom(const Process::SceneMarker& marker)
{
  playFromMarker(m_interval, marker);
}

void SceneRow::removeMarker(TimeVal date)
{
  submit(m_interval, new Command::RemoveSceneMarker{m_interval, date});
}

void SceneRow::copySelected()
{
  const auto id = selectedScene();
  if(!id)
    return;
  JSONReader r;
  r.read(*m_interval.scenes()->find(*id));
  auto mime = new QMimeData;
  mime->setData(scene_mime, r.toByteArray());
  QApplication::clipboard()->setMimeData(mime);
}

void SceneRow::paste()
{
  const auto mime = QApplication::clipboard()->mimeData();
  if(!mime || !mime->hasFormat(scene_mime))
    return;
  const auto json = readJson(mime->data(scene_mime));
  if(!json.IsObject() || !json.HasMember("id") || !json.HasMember("Name")
     || !json["Name"].IsString())
    return;
  Process::Scene scene;
  JSONWriter{json}.write(scene);
  auto at = hit({m_mouse, Height / 2.});
  double x = m_mouse;
  const int selected = selectedMarker();
  if(at.part != Part::Band && selected >= 0)
    x = flagRect(selected).right() + 2. * grab_width;
  const auto date = dateAt(x).time;
  setOffered({});
  submit(m_interval, new Command::PasteSceneMarker{m_interval, date, scene});
  selectMarker(date);
}

void SceneRow::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
  if(event->button() != Qt::LeftButton)
    return;
  m_pressed = hit(event->pos());
  update();
  const auto& markers = m_interval.sceneMarkers();
  if(m_pressed.part == Part::Quantization || m_pressed.part == Part::Remove)
    return;
  if(m_pressed.part == Part::Square)
    return setFocus(Qt::MouseFocusReason);
  selectMarker(
      m_pressed.part == Part::Name ? std::optional{markers[m_pressed.index].date}
                                   : std::nullopt);
  setFocus(Qt::MouseFocusReason);
  if(m_pressed.part == Part::Launch)
    return playFrom(markers[m_pressed.index]);
  if(m_pressed.part != Part::Name)
    return;

  const int i = m_pressed.index;
  const auto date = markers[i].date;
  m_dragged = Dragged{
      .from = date, .to = date, .offset = date.toPixels(m_ratio) - event->pos().x()};
  if(i > 0)
    m_dragged->before = markers[i - 1].date;
  if(i + 1 < std::ssize(markers))
    m_dragged->after = markers[i + 1].date;
  scene()->installEventFilter(this);
}

void SceneRow::selectMarker(std::optional<TimeVal> date)
{
  if(date)
    setFocus(Qt::MouseFocusReason);
  if(std::exchange(m_selected, date) != date)
    update();
  selectSquare({});
}

void SceneRow::selectSquare(std::optional<Id<Process::Scene>> scene)
{
  if(scene)
  {
    setFocus(Qt::MouseFocusReason);
    m_selected.reset();
  }
  m_openedAt.reset();
  if(std::exchange(m_open, scene) == scene)
    return;
  m_layout.reset();
  prepareGeometryChange();
  update();
}

std::optional<Id<Process::Scene>> SceneRow::selectedScene() const
{
  if(const int i = selectedMarker(); i >= 0)
    return m_interval.sceneMarkers()[i].scene;
  const auto s = m_interval.scenes();
  return s && m_open && s->find(*m_open) ? m_open : std::nullopt;
}

void SceneRow::removeSelected()
{
  if(selectedMarker() >= 0)
    removeMarker(*m_selected);
  else if(const auto id = selectedScene())
    submit(m_interval, new Command::RemoveScene{m_interval, *id});
}

void SceneRow::openQuantizationMenu(
    const Id<Process::Scene>& scene, QPoint screenPos, QWidget* widget)
{
  auto menu = new QMenu{widget};
  menu->setAttribute(Qt::WA_DeleteOnClose);
  menu->setObjectName(QStringLiteral("SceneQuantizationMenu"));
  fillSceneQuantizationMenu(*menu, m_interval, m_interval.context(), scene);
  menu->popup(screenPos);
}

void SceneRow::clickSquare(
    const Hit& at, QPointF pos, QPoint screenPos, QWidget* widget)
{
  const auto id = m_interval.scenes()->scenes[at.index].id;
  const bool again
      = m_openedAt && (pos - *m_openedAt).manhattanLength() <= grab_width;
  switch(at.of)
  {
    case SceneTag::Part::Launch:
      m_openedAt.reset();
      launch(at.index);
      break;
    case SceneTag::Part::Quantization:
      if(!again)
        openQuantizationMenu(id, screenPos, widget);
      break;
    case SceneTag::Part::Remove:
      if(!again)
        submit(m_interval, new Command::RemoveScene{m_interval, id});
      break;
    default:
      if(m_open == id)
        break;
      selectSquare(id);
      selectScene(m_interval, id);
      m_openedAt = pos;
      hover(pos);
      break;
  }
}

int SceneRow::selectedMarker() const
{
  const auto& markers = m_interval.sceneMarkers();
  const auto it = m_selected ? ossia::find_if(
                                   markers, [&](const auto& m) { return m.date == *m_selected; })
                             : markers.end();
  return it != markers.end() ? int(it - markers.begin()) : -1;
}

static bool canPaste()
{
  const auto mime = QApplication::clipboard()->mimeData();
  return mime && mime->hasFormat(scene_mime);
}

static bool isRename(const QKeyEvent& event) noexcept
{
  return !event.modifiers() && event.key() == Qt::Key_F2;
}

static bool isDelete(const QKeyEvent& event) noexcept
{
  return !(event.modifiers() & ~Qt::KeypadModifier)
         && (event.key() == Qt::Key_Delete || event.key() == Qt::Key_Backspace);
}

bool SceneRow::takes(const QKeyEvent& event) const
{
  if(event.matches(QKeySequence::Paste))
    return canPaste();
  // Also once it is gone: a key held down is not for what holds it
  return (m_selected || m_open)
         && (isDelete(event) || isRename(event) || event.matches(QKeySequence::Copy)
             || event.matches(QKeySequence::Cut));
}

void SceneRow::keyPressEvent(QKeyEvent* event)
{
  event->setAccepted(takes(*event));
  if(!event->isAccepted() || m_dragged)
    return;
  if(event->matches(QKeySequence::Paste))
    return paste();
  const auto scene = selectedScene();
  if(!scene)
    return;
  if(isRename(*event))
    return typeName(*scene, selectedMarker() >= 0 ? m_selected : std::nullopt);
  if(!isDelete(*event))
    copySelected();
  if(!event->matches(QKeySequence::Copy))
    removeSelected();
}

Process::TextEditor* SceneRow::typedIn(
    const Id<Process::Scene>& scene, const std::optional<TimeVal>& date) const
{
  return m_typed && m_editor && m_editor->isVisible() && m_typed->first == scene
                 && m_typed->second == date
             ? m_editor.data()
             : nullptr;
}

void SceneRow::typeName(const Id<Process::Scene>& id, std::optional<TimeVal> date)
{
  const auto s = m_interval.scenes();
  const auto scene = s ? s->find(id) : nullptr;
  if(!scene)
    return;
  if(date)
    selectMarker(date);
  else
    selectSquare(id);
  if(m_editor)
    m_editor->finish(true);

  m_typed = {id, date};
  Process::EditedText look;
  look.drawnByItem = true;
  m_editor = Process::editText(
      *this, {}, scene->name,
      [&itv = m_interval, id](const QString& text) {
    const auto s = itv.scenes();
    const auto scene = s ? s->find(id) : nullptr;
    if(const auto name = text.trimmed(); scene && scene->name != name)
      submit(itv, new Command::RenameScene{itv, id, name});
      },
      look);
  const auto follow = [this] {
    m_layout.reset();
    prepareGeometryChange();
    update();
  };
  connect(&m_editor->line(), &QLineEdit::textChanged, this, follow);
  connect(m_editor, &QObject::destroyed, this, [this, follow] {
    if(!m_editor)
      m_typed.reset();
    follow();
  });
  follow();
}

void SceneRow::focusOutEvent(QFocusEvent* event)
{
  if(event->reason() != Qt::PopupFocusReason
     && event->reason() != Qt::ActiveWindowFocusReason && !m_typed)
    selectMarker({});
}

void SceneRow::drag(double x)
{
  auto& d = *m_dragged;
  const auto free = [&](const TimeVal& t) {
    return (!d.before || t > *d.before) && (!d.after || t < *d.after);
  };
  auto to = std::abs(x - d.from.toPixels(m_ratio)) < 0.5
                ? Process::MagneticInfo{d.from, false}
                : dateAt(x);
  if(!free(to.time))
  {
    const bool forward = d.after && to.time >= *d.after;
    const auto& limit = forward ? *d.after : *d.before;
    for(double by = 1.; !free(to.time); by *= 2.)
    {
      const auto candidate = limit + TimeVal::fromPixels(forward ? -by : by, m_ratio);
      if(!free(candidate) || within(candidate) != candidate)
        return;
      to = attracted(candidate);
    }
  }
  setSnapLine(to);
  const auto date = to.time;
  if(date == d.to)
    return;
  d.to = date;
  if(m_selected)
    m_selected = date;
  m_interval.context().dispatcher.submit<Command::MoveSceneMarker>(
      m_interval, d.from, d.to);
}

std::optional<SceneRow::Dragged> SceneRow::endDrag()
{
  if(auto s = scene())
    s->removeEventFilter(this);
  setSnapLine({});
  return std::exchange(m_dragged, std::nullopt);
}

void SceneRow::finishDrag()
{
  const auto dragged = endDrag();
  if(!dragged || !dragged->moved)
    return;
  auto& dispatcher = m_interval.context().dispatcher;
  if(dragged->from != dragged->to)
    dispatcher.commit();
  else
    dispatcher.rollback();
}

void SceneRow::cancelDrag()
{
  m_pressed = {};
  if(const auto dragged = endDrag(); dragged && dragged->moved)
  {
    if(m_selected)
      m_selected = dragged->from;
    m_interval.context().dispatcher.rollback();
  }
}

bool SceneRow::sceneEvent(QEvent* event)
{
  if(event->type() == QEvent::ShortcutOverride
     && takes(static_cast<const QKeyEvent&>(*event)))
  {
    event->accept();
    return true;
  }
  if(event->type() == QEvent::UngrabMouse)
  {
    if(scene() && isVisible())
      cancelDrag();
    else
      finishDrag();
  }
  return QGraphicsItem::sceneEvent(event);
}

bool SceneRow::eventFilter(QObject* watched, QEvent* event)
{
  if(event->type() == QEvent::KeyPress && m_dragged
     && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape)
  {
    cancelDrag();
    return true;
  }
  return QObject::eventFilter(watched, event);
}

void SceneRow::dragSquare(int i, QWidget* widget)
{
  const auto s = m_interval.scenes();
  if(!s || !ossia::valid_index(i, s->scenes))
    return;
  const auto messages = launchMessages(m_interval, s->scenes[i].id);
  if(messages.empty())
    return;
  auto mime = new QMimeData;
  Mime<State::MessageList>::Serializer{*mime}.serialize(messages);
  auto drag = new QDrag{widget ? widget : QApplication::activeWindow()};
  drag->setMimeData(mime);
  drag->exec(Qt::CopyAction);
}

void SceneRow::mouseMoveEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
  const auto down = event->buttonDownScenePos(Qt::LeftButton);
  const bool pastThreshold
      = std::abs(event->scenePos().x() - down.x()) >= QApplication::startDragDistance();
  if(m_dragged)
  {
    if(!pastThreshold && !m_dragged->moved)
      return;
    m_dragged->moved = true;
    drag(event->pos().x() + m_dragged->offset);
    hover(event->pos());
  }
  else if(m_pressed.part == Part::Square && pastThreshold)
  {
    dragSquare(std::exchange(m_pressed, {}).index, event->widget());
  }
}

void SceneRow::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
  if(event->button() != Qt::LeftButton)
    return;
  const auto pressed = std::exchange(m_pressed, {});
  update();
  const bool moved = m_dragged && m_dragged->moved;
  finishDrag();
  if(moved)
  {
    hover(event->pos());
    return;
  }
  if(pressed != hit(event->pos()))
    return;

  switch(pressed.part)
  {
    case Part::Name:
      selectScene(m_interval, m_interval.sceneMarkers()[pressed.index].scene);
      break;
    case Part::Power:
      followMarkers(m_interval, !m_interval.followsMarkers());
      break;
    case Part::Remove:
      removeMarker(m_interval.sceneMarkers()[pressed.index].date);
      break;
    case Part::Quantization:
      openQuantizationMenu(
          m_interval.sceneMarkers()[pressed.index].scene, event->screenPos(),
          event->widget());
      break;
    case Part::Square:
      clickSquare(pressed, event->pos(), event->screenPos(), event->widget());
      break;
    case Part::Band:
      openMenu(event->pos(), event->screenPos(), event->widget());
      break;
    case Part::New:
      askNewScene(m_interval, {});
      break;
    case Part::More: {
      auto menu = new QMenu{event->widget()};
      menu->setAttribute(Qt::WA_DeleteOnClose);
      menu->setObjectName(QStringLiteral("ScenesMenu"));
      addScenesToMenu(*menu, m_interval, true);
      menu->popup(event->screenPos());
      break;
    }
    default:
      break;
  }
}

void SceneRow::mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event)
{
  const auto at = hit(event->pos());
  event->accept();
  if(event->button() != Qt::LeftButton)
    return;
  if(at.part == Part::Name)
  {
    const auto marker = m_interval.sceneMarkers()[at.index];
    typeName(marker.scene, marker.date);
  }
  // Its triangle has launched it, unless the first click opened it there
  else if(at.part == Part::Square && (at.of != SceneTag::Part::Launch || m_openedAt))
    launch(at.index);
}

void SceneRow::contextMenuEvent(QGraphicsSceneContextMenuEvent* event)
{
  event->accept();
  if(!m_dragged)
    openMenu(event->pos(), event->screenPos(), event->widget());
}

void SceneRow::openMenu(QPointF pos, QPoint screenPos, QWidget* widget)
{
  const auto s = m_interval.scenes();
  if(!s)
    return;
  auto menu = new QMenu{widget};
  menu->setAttribute(Qt::WA_DeleteOnClose);
  menu->setObjectName(QStringLiteral("SceneRowMenu"));
  const auto section = [&](QString text) {
    menu->addSection(text.replace('&', QStringLiteral("&&")));
  };
  const auto sceneActions = [&](const Id<Process::Scene>& id, std::optional<TimeVal> date) {
    connect(
        menu->addAction(tr("Rename"), Qt::Key_F2), &QAction::triggered, this,
        [this, id, date] { typeName(id, date); });
    if(m_waiting == id)
      connect(
          menu->addAction(tr("Do not launch")), &QAction::triggered, &m_interval,
          [&itv = m_interval] { cancelScene(itv); });
  };
  const auto removeScene = [&](const Id<Process::Scene>& id) {
    connect(
        menu->addAction(tr("Remove the scene")), &QAction::triggered, &m_interval,
        [&itv = m_interval, id] { submit(itv, new Command::RemoveScene{itv, id}); });
  };

  const auto at = hit(pos);
  switch(at.part)
  {
    case Part::Launch:
    case Part::Name:
    case Part::Quantization:
    case Part::Remove: {
      const auto marker = s->markers[at.index];
      selectMarker(marker.date);
      section(sceneMarkerText(m_interval, marker.date));
      const auto play = menu->addAction(tr("Play from here"));
      play->setEnabled(!isOut(at.index));
      connect(play, &QAction::triggered, this, [this, marker] { playFrom(marker); });
      addLaunchAndMove(*menu, m_interval, marker.scene);
      addSceneActions(
          *menu->addMenu(tr("Change scene")), m_interval,
          [&itv = m_interval, date = marker.date](const Id<Process::Scene>& id) {
        submit(itv, new Command::AddSceneMarker{itv, date, id});
      });
      sceneActions(marker.scene, marker.date);
      connect(
          menu->addAction(tr("Cut"), QKeySequence::Cut), &QAction::triggered, this,
          [this, date = marker.date] {
        selectMarker(date);
        copySelected();
        removeMarker(date);
      });
      connect(
          menu->addAction(tr("Copy"), QKeySequence::Copy), &QAction::triggered, this,
          [this, date = marker.date] {
        selectMarker(date);
        copySelected();
      });
      connect(
          menu->addAction(tr("Remove marker"), QKeySequence::Delete),
          &QAction::triggered, &m_interval,
          [&itv = m_interval, date = marker.date] {
        submit(itv, new Command::RemoveSceneMarker{itv, date});
      });
      removeScene(marker.scene);
      break;
    }
    case Part::Square: {
      const auto id = s->scenes[at.index].id;
      selectSquare(id);
      section(Process::sceneText(at.index, s->scenes[at.index].name));
      connect(
          menu->addAction(tr("Launch")), &QAction::triggered, &m_interval,
          [&itv = m_interval, id] {
        if(const auto s = itv.scenes())
          launchOrStartScene(itv, s->indexOf(id));
      });
      addLaunchAndMove(*menu, m_interval, id);
      sceneActions(id, std::nullopt);
      connect(
          menu->addAction(tr("Cut"), QKeySequence::Cut), &QAction::triggered, this,
          [this, id] {
        selectSquare(id);
        copySelected();
        removeSelected();
      });
      connect(
          menu->addAction(tr("Copy"), QKeySequence::Copy), &QAction::triggered, this,
          [this, id] {
        selectSquare(id);
        copySelected();
      });
      removeScene(id);
      break;
    }
    case Part::None:
    case Part::Power:
    case Part::More:
    case Part::New:
      break;
    case Part::Band: {
      const auto date = dateAt(pos.x()).time;
      section(tr("Add scene marker at %1").arg(positionText(m_interval, date)));
      addMarkerActions(*menu, m_interval, date);
      if(canPaste())
        connect(
            menu->addAction(tr("Paste"), QKeySequence::Paste), &QAction::triggered, this,
            [this, x = pos.x()] {
          m_mouse = x;
          paste();
        });
      break;
    }
  }
  menu->addSeparator();
  connect(
      menu->addAction(tr("Edit the scenes")), &QAction::triggered, &m_interval,
      [&itv = m_interval] { select(itv); });
  menu->popup(screenPos);
}

void SceneRow::dragEnterEvent(QGraphicsSceneDragDropEvent* event)
{
  event->setAccepted(event->mimeData()->hasFormat(score::mime::messagelist()));
}

void SceneRow::dragMoveEvent(QGraphicsSceneDragDropEvent* event)
{
  event->accept();
  setOffered(dateAt(event->pos().x()).time);
}

void SceneRow::dragLeaveEvent(QGraphicsSceneDragDropEvent*)
{
  setOffered({});
}

void SceneRow::dropEvent(QGraphicsSceneDragDropEvent* event)
{
  setOffered({});
  event->setAccepted(dropSceneMarker(
      m_interval, within(TimeVal::fromPixels(event->pos().x(), m_ratio)),
      *event->mimeData()));
}
}
