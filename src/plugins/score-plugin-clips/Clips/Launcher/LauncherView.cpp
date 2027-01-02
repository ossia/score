#include "LauncherView.hpp"

#include <Process/ProcessContext.hpp>
#include <Process/ProcessMimeSerialization.hpp>
#include <Process/Preset.hpp>
#include <Process/ProcessList.hpp>
#include <Process/ProcessMetadata.hpp>
#include <Process/Scene/Scene.hpp>
#include <Process/Style/Blink.hpp>
#include <Process/Style/GridStyle.hpp>
#include <Process/Style/Pixmaps.hpp>
#include <Process/Style/ScenarioStyle.hpp>
#include <Process/Style/Level.hpp>
#include <Process/Style/Signals.hpp>
#include <Process/TextEditor.hpp>
#include <Process/Thumbnail.hpp>

#include <LocalTree/ScriptableReference.hpp>
#include <Scenario/Document/State/StatePresenter.hpp>
#include <Scenario/Application/Drops/DropAddress.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Inspector/Scene/SceneSettingsWidget.hpp>

#include <Clips/ClipLine.hpp>
#include <Clips/Commands/DropContent.hpp>
#include <Clips/Thumbnail.hpp>
#include <Clips/Track/Copy.hpp>

#include <Scenario/Settings/ScenarioSettingsModel.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/graphics/GraphicsItem.hpp>
#include <score/graphics/RightClickWidget.hpp>
#include <score/graphics/TextInBox.hpp>
#include <score/graphics/widgets/PixmapIconItem.hpp>
#include <score/graphics/widgets/QGraphicsNoteChooser.hpp>
#include <score/widgets/ApplicationStyle.hpp>
#include <score/widgets/QuantificationWidget.hpp>
#include <score/tools/Bind.hpp>
#include <score/model/Skin.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/math.hpp>
#include <ossia/detail/flicks.hpp>

#include <QApplication>
#include <QGraphicsScene>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsSceneWheelEvent>
#include <QGraphicsView>
#include <QKeyEvent>
#include <QMainWindow>
#include <QPainter>
#include <QScrollBar>

#include <wobjectimpl.h>

#include <algorithm>
#include <cmath>
W_OBJECT_IMPL(Clips::Launcher::View)

namespace Clips::Launcher
{
namespace
{
using Process::blink;
using Process::blink_period;

constexpr double compact_height = 150.;
constexpr double button_width = 20.;
//! Odd as the signs, to be around them
constexpr double button_tile = 17.;
constexpr double add_size = 26.;
constexpr double name_height = 16.;
constexpr double line_height = 13.;
//! At both sides of what is in a cell
constexpr double cell_margin = 6.;
//! From there, a cell has the picture of its clip, and a lane its volume
constexpr double tall_cell = 40.;
constexpr double highest_lane = 72.;
//! At a side of a clip that has a trigger or a condition there
constexpr double side_width = 15.;
constexpr double low_side_width = 4.;
constexpr double content_icon = 12.;
//! Of the signs that play, stop and record
constexpr double sign_size = 7.;
//! As the muted clips of a track
constexpr double muted_opacity = 0.35;
constexpr double mark_width = 11.;
//! Of paintQuantization
constexpr double glyph_width = 16.;
//! In a small view
constexpr double squeezed_header = 64.;
constexpr double squeezed_add = 14.;
constexpr double squeezed_editor = 72.;
//! At the left of the lanes and under the scenes
constexpr double scroll_bar = 8.;
constexpr double scroll_handle = 4.;
constexpr double shortest_handle = 16.;
//! Below it, a cell has nothing but its color
constexpr double small_cell = 12.;
//! From there, a low one has its line under its name
constexpr double two_lines = 20.;
//! At the right of a lower one, how it ends
constexpr double low_end = 20.;
constexpr double low_with_end = 48.;

const score::Brush& colorOf(const score::ColorRef& color)
{
  const auto& brush = color.getBrush();
  const auto& style = Process::Style::instance();
  return &brush == &style.IntervalDefaultBackground() ? style.skin.Base4 : brush;
}

//! A clip has the color of its lane, unless it was given one.
const score::Brush& colorOf(const LauncherClip& clip, const Lane& lane)
{
  const auto& color = clip.metadata();
  return hasOwnColor(color) ? color.getColor().getBrush() : colorOf(lane.color);
}

void triangle(
    QPainter& p, QPointF c, double size, const QBrush& brush, const QPen& pen = Qt::NoPen)
{
  const QPointF t[3]{
      {c.x() - size * 0.45, c.y() - size * 0.55},
      {c.x() - size * 0.45, c.y() + size * 0.55},
      {c.x() + size * 0.6, c.y()}};
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setPen(pen);
  p.setBrush(brush);
  p.drawPolygon(t, 3);
  p.setRenderHint(QPainter::Antialiasing, false);
}

//! What plays, on a ground; what waits is the same, blinking
void launchSign(
    QPainter& p, QPointF c, const QColor& ground, bool stops, bool waits,
    double size = 11.)
{
  const auto lit = Process::GridStyle::instance().playing(ground);
  const bool hollow = waits && !blink();
  const QBrush brush = hollow ? QBrush{Qt::NoBrush} : QBrush{lit};
  if(!stops)
    return triangle(p, c, size, brush, QPen{lit, 1.2});
  p.setPen(QPen{lit, 1.});
  p.setBrush(brush);
  p.drawRect(QRectF{std::round(c.x()) - 4., std::round(c.y()) - 4., 7., 7.});
}

//! Behind a button which has its icon there
QRectF tileAt(QPointF c, double width = button_tile)
{
  return {
      std::round(c.x() - width / 2.), std::round(c.y() - button_tile / 2.), width,
      button_tile};
}

//! On whole pixels
QRectF centered(QPointF c, double size)
{
  return {std::round(c.x() - size / 2.), std::round(c.y() - size / 2.), size, size};
}

void square(QPainter& p, QPointF c, double size, const QBrush& brush)
{
  p.fillRect(centered(c, size), brush);
}

//! An arrow into the rows of the tracks
void paintIntoTracks(QPainter& p, QPointF c, const QColor& color)
{
  const auto r = centered(c, 13.);
  const double x = r.center().x(), y = r.y();
  p.fillRect(QRectF{x - 1.5, y, 3., 3.}, color);
  p.fillRect(QRectF{r.x(), y + 8., r.width(), 2.}, color);
  p.fillRect(QRectF{r.x(), y + 11., r.width(), 2.}, color);
  const QPointF head[3]{{x - 4.5, y + 2.5}, {x + 4.5, y + 2.5}, {x, y + 7.}};
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setPen(Qt::NoPen);
  p.setBrush(color);
  p.drawPolygon(head, 3);
  p.setRenderHint(QPainter::Antialiasing, false);
}

//! Of a text whose capitals are in the middle of `r`
double baselineIn(const QRectF& r, const QFont& font)
{
  const double height = std::round(QFontMetricsF{font}.capHeight());
  return std::round(r.center().y() - height / 2.) + height;
}

void text(
    QPainter& p, const QRectF& r, const QString& t, const QPen& pen,
    Qt::Alignment align = Qt::AlignLeft)
{
  if(r.width() < 8. || r.height() < 7.)
    return;
  const auto shown = p.fontMetrics().elidedText(t, Qt::ElideRight, int(r.width()));
  if(shown == QStringLiteral("\u2026"))
    return;
  p.setPen(pen);
  if(!(align & Qt::AlignRight))
    return score::drawTextIn(p, r, Qt::AlignLeft, shown);
  // At the right, what is drawn ends there
  const double x
      = r.right() - p.fontMetrics().tightBoundingRect(shown).right() - 1.;
  p.drawText(QPointF{std::round(x), baselineIn(r, p.font())}, shown);
}

bool isTall(const QRectF& cell)
{
  return cell.height() >= tall_cell - 2.;
}

bool isSmall(const QRectF& cell)
{
  return std::min(cell.width(), cell.height()) < small_cell;
}

//! The interval of a clip, in its cell: above its name, or below it in a low one
QRectF lineOf(const QRectF& cell)
{
  const double w = cell.width() - 2. * cell_margin;
  return isTall(cell) ? QRectF{cell.x() + cell_margin, cell.y() + 3., w, 10.}
                      : QRectF{cell.x() + cell_margin, cell.bottom() - 9., w, 8.};
}

//! The name of a clip, in its cell
//! How a clip ends, beside its name. Empty if that is on its line, or without room
QRectF lowEndOf(const QRectF& cell)
{
  if(cell.height() >= two_lines || cell.width() < low_with_end)
    return {};
  return {cell.right() - cell_margin + 3. - low_end, cell.y(), low_end, cell.height()};
}
QRectF titleOf(const QRectF& cell)
{
  if(isTall(cell))
    return {
        cell.x() + cell_margin, cell.y() + line_height, cell.width() - 2. * cell_margin,
        name_height};
  if(cell.height() >= two_lines)
    return cell.adjusted(button_width, 0., -cell_margin, -8.);
  const auto end = lowEndOf(cell);
  return cell.adjusted(
      button_width, 0., end.isEmpty() ? -cell_margin : end.left() - 2. - cell.right(), 0.);
}

//! All of a low one is its title.
bool isOnTitle(const QRectF& cell, QPointF pos)
{
  return !isTall(cell) || pos.y() < titleOf(cell).bottom();
}

//! What launches a clip, or a scene
QRectF buttonOf(const QRectF& cell)
{
  QRectF r{cell.x(), cell.y(), std::min(button_width, cell.width()), cell.height()};
  if(isTall(cell))
    r.setTop(titleOf(cell).bottom());
  return r;
}

//! What stops a clip that plays, at the right of what launches it
constexpr double stop_width = 17.;
//! What a name needs after it, in a low cell
constexpr double name_after_stop = 30.;
QRectF stopOf(const QRectF& cell)
{
  const auto button = buttonOf(cell);
  return {button.right(), button.y(), stop_width, button.height()};
}

//! The picture of a clip, empty in a low cell
QRectF contentOf(const QRectF& cell)
{
  if(!isTall(cell))
    return {};
  return cell.adjusted(button_width + 2., line_height + name_height, -cell_margin, -4.);
}

//! How the line of a clip ends
Clips::LineEnd lineEnd(const LauncherClip& clip)
{
  switch(clip.launch().follow.kind)
  {
    case FollowKind::None:
      return clip.clip().settings().end == EndMode::Loop ? LineEnd::Loop : LineEnd::Once;
    case FollowKind::Stop:
      return LineEnd::Stop;
    case FollowKind::Next:
    case FollowKind::Last:
      return LineEnd::Next;
    case FollowKind::Previous:
    case FollowKind::First:
      return LineEnd::Previous;
    default:
      return LineEnd::Elsewhere;
  }
}

double progress(const LaneStatus& s)
{
  return s.length > TimeVal::zero()
             ? std::clamp(double(s.position.impl) / s.length.impl, 0., 1.)
             : 1.;
}

//! Takes the place of a mark at the right of a text.
QRectF takeMark(QRectF& text, double w = Scenario::trigger_mark_width)
{
  const QRectF mark{text.right() - w, text.y(), w, text.height()};
  text.setRight(mark.left() - 1.);
  return mark;
}

double waitWidth(const QFontMetrics& font, TimeVal wait)
{
  return font.horizontalAdvance(beats(wait)) + 4.;
}

//! At the right of a text: how long until it happens
void paintWait(QPainter& p, QRectF& title, TimeVal wait)
{
  const auto left = beats(wait);
  const auto metrics = p.fontMetrics();
  const double w = waitWidth(metrics, wait);
  const double h = std::min(title.height(), metrics.height() + 2.);
  const QRectF where{title.right() - w, title.center().y() - h / 2., w, h};
  p.fillRect(where.adjusted(-2., 1., 3., -1.), score::Skin::instance().Dark.main.brush);
  text(
      p, where, left, Process::Style::instance().EventPending().main.pen_cosmetic,
      Qt::AlignRight);
  title.setRight(where.left() - 4.);
}

//! The name of a lane, and its inputs and outputs when it is tall
QRectF laneTitle(const QRectF& lane)
{
  if(isTall(lane))
  {
    // The sign of the scenes is over the button that stops the lane
    return {lane.x() + 10., lane.y() + 3., lane.width() - 14., 20.};
  }
  return lane.adjusted(10., 0., -26., 0.);
}

bool anyPlays(const Model& launcher)
{
  return ossia::any_of(launcher.lanes(), [&](const Lane& l) {
    return launcher.status(l.id).playing.has_value();
  });
}

//! What pressing a clip does, when it does not only start it
void paintMode(QPainter& p, QPointF c, LaunchMode mode, const score::Brush& color)
{
  const double x = std::round(c.x()), y = std::round(c.y());
  p.setPen(color.main.pen_cosmetic);
  switch(mode)
  {
    // Then goes on
    case LaunchMode::Trigger:
      triangle(p, {x - 2., y + 0.5}, 6., color.main.brush);
      p.fillRect(QRectF{x + 2., y, 3., 1.}, color.main.brush);
      break;
    // Starts, then stops
    case LaunchMode::Toggle:
      triangle(p, {x - 2.5, y}, 5., color.main.brush);
      square(p, {x + 2.5, y}, 4., color.main.brush);
      break;
    // As long as it is up
    case LaunchMode::Gate:
    {
      const QPointF line[6]{{x - 4., y + 3.}, {x - 2., y + 3.}, {x - 2., y - 3.},
                            {x + 2., y - 3.}, {x + 2., y + 3.}, {x + 4., y + 3.}};
      p.drawPolyline(line, 6);
      break;
    }
    case LaunchMode::Retrigger:
      break;
  }
}

//! The notes, which are launched one per scene, do not go that far.
void paintNoNote(QPainter& p, QPointF c, const score::Brush& color)
{
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setBrush(Qt::NoBrush);
  p.setPen(color.main.pen1);
  p.drawEllipse(c, 3.5, 3.5);
  p.drawLine(c + QPointF{-2.5, 2.5}, c + QPointF{2.5, -2.5});
  p.setRenderHint(QPainter::Antialiasing, false);
}

//! The place of the next scene, or of the next lane
void paintAdd(
    QPainter& p, const QRectF& r, const QString& what, score::ButtonTile tile, bool lane)
{
  const auto& style = Process::GridStyle::instance();
  const auto ink = Process::addColor(style.cell[0]);
  const bool rest = tile == score::ButtonTile::None;
  p.fillRect(r, style.cell[0]);
  p.fillRect(
      lane ? QRectF{r.x(), r.y(), 3., r.height()}
           : QRectF{
                 r.x(), r.bottom() - Scenario::scene_line, r.width(),
                 Scenario::scene_line},
      rest ? style.label : ink);
  score::paintButtonTile(
      p, lane ? r.adjusted(5., 2., -2., -2.) : r.adjusted(2., 2., -2., -4.),
      score::Skin::instance().WidgetPalette, tile);
  constexpr double plus = 10., thick = 2., gap = 5.;
  const QRectF in = lane ? r.adjusted(3., 0., 0., 0.) : r.adjusted(0., 0., 0., -2.);
  const double name = p.fontMetrics().horizontalAdvance(what);
  const bool named = in.width() >= plus + gap + name + 12. && in.height() >= 12.;
  const double size = std::min({plus, in.width() - 2., in.height() - 2.});
  auto sign = centered(
      {in.center().x() - (named ? (gap + name) / 2. : 0.), in.center().y()},
      2. * std::floor(size / 2.));
  // Always on the same side of the middle of the capitals, which have an odd height
  if(named)
    sign.moveTop(centered(in.center(), sign_size).y() - 1.);
  const double half = (sign.width() - thick) / 2.;
  p.fillRect(sign.adjusted(0., half, 0., -half), ink);
  p.fillRect(sign.adjusted(half, 0., -half, 0.), ink);
  if(named)
    text(p, {sign.right() + gap, in.y(), name + 2., in.height()}, what,
         QPen{rest ? style.light : ink});
}

//! What the marks of a clip say
QString launchHelp(const LaunchSettings& launch)
{
  QString res;
  if(launch.mode != default_launch_mode)
    res += '\n' + QObject::tr("When pressed: %1").arg(launchModes()[int(launch.mode)]);
  if(const auto& follow = launch.follow; follow.kind != FollowKind::None)
    for(const auto& [name, kind] : followKinds())
      if(kind == follow.kind)
        res += '\n' + QObject::tr("Follow action: %1").arg(name);
  return res;
}

//! In the time of the interval of the launcher. 0 while score shows seconds
double barDuration(const Model& launcher)
{
  if(!launcher.context().app.settings<Scenario::Settings::Model>().getMeasureBars())
    return 0.;
  for(auto itv = Scenario::closestParentInterval(launcher.parent()); itv;
      itv = Scenario::closestParentInterval(itv->parent()))
    if(const auto& map = itv->timeSignatureMap(); itv->hasTimeSignature() && !map.empty())
      return 4. * ossia::quarter_duration<double> * map.begin()->second.upper
             / map.begin()->second.lower;
  return 4. * ossia::quarter_duration<double>;
}

bool isPresetOfLauncher(const QMimeData& mime)
{
  if(!mime.hasFormat(score::mime::processpreset()))
    return false;
  const auto& factories
      = score::AppContext().interfaces<Process::ProcessFactoryList>();
  const auto preset
      = Process::Preset::fromJson(factories, mime.data(score::mime::processpreset()));
  return preset && preset->key.key == Metadata<ConcreteKey_k, Model>::get();
}

}

void paintIgnoresScenes(QPainter& p, QPointF at, const QColor& color)
{
  const double x = std::round(at.x()), y = std::round(at.y());
  p.save();
  p.setRenderHint(QPainter::Antialiasing, false);
  p.fillRect(QRectF{x + 1., y + 7., 12., 2.}, color);
  p.fillRect(QRectF{x + 7., y + 2., 1., 3.}, color);
  p.fillRect(QRectF{x + 7., y + 11., 1., 3.}, color);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setBrush(Qt::NoBrush);
  p.setPen(QPen{color, 1.4, Qt::SolidLine, Qt::FlatCap, Qt::MiterJoin});
  const QPointF arrow[3]{{x + 11., y + 4.5}, {x + 14.5, y + 8.}, {x + 11., y + 11.5}};
  p.drawPolyline(arrow, 3);
  p.restore();
}

View::View(const Model& launcher, const Process::Context& ctx, QGraphicsItem* parent)
    : LayerView{parent}
    , m_launcher{launcher}
    , m_context{ctx}
    , m_painters{ctx.app.interfaces<Process::ThumbnailPainterList>()}
    , m_graphs{ctx, [this] { update(); }}
    , m_cells{launcher}
    , m_open{*this, [this] { return title(); }, [this] {
      if(m_mouse)
        doubleClicked(*m_mouse);
    }}
{
  setFlag(ItemClipsToShape, true);
  setFlag(ItemClipsChildrenToShape, true);
  setFlag(ItemIsFocusable, true);
  launcher.clips.removed.connect<&View::on_clipRemoved>(this);
  if(auto tree = ctx.findPlugin<LocalTree::ScriptableTreeBase>())
    con(*tree, &LocalTree::ScriptableTreeBase::referencesChanged, this, [this](QObject*) {
      m_messages.clear();
      update();
    });
  setAcceptDrops(true);
  m_blinking.setInterval(blink_period);
  connect(&m_blinking, &QTimer::timeout, this, [this] {
    if(const auto scene = pendingScene())
      redrawPending(*scene);
  });
  con(ctx.app.settings<Scenario::Settings::Model>(),
      &Scenario::Settings::Model::MeasureBarsChanged, this, [this] {
    m_bar = barDuration(m_launcher);
    update();
  });
  showQuantization();
  refresh();
  updateBlinking();
}

View::~View()
{
  QObject::disconnect(m_scrolled);
}

//! In an interval wider than the screen, the grid stays on it.
double View::pinned() const
{
  if(!scene() || scene()->views().empty())
    return 0.;
  const auto view = scene()->views().first();
  if(!view->isVisible())
    return 0.;
  return std::max(0., mapFromScene(view->mapToScene(0, 0)).x());
}

double View::shownWidth(double left) const
{
  const double w = width() - left;
  if(!scene() || scene()->views().empty() || !scene()->views().first()->isVisible())
    return w;
  return std::min(w, double(scene()->views().first()->viewport()->width()));
}

double View::shownRight() const
{
  if(!scene() || scene()->views().empty() || !scene()->views().first()->isVisible())
    return width();
  const auto view = scene()->views().first();
  return std::min(
      width(), mapFromScene(view->mapToScene(view->viewport()->width(), 0)).x());
}

View::Layout View::layout() const
{
  Layout l;
  const double left = pinned();
  const double seen = shownWidth(left);
  l.compact = height() < compact_height;
  l.lanes = int(m_launcher.lanes().size());
  l.scenes = int(rows().size());
  l.header = l.compact ? 76. : std::clamp(std::round(seen * 0.18), 92., 178.);
  l.top = l.compact ? 19. : 24.;

  // What does not fit in a node is smaller, with less in it
  const double narrow = l.compact ? 70. : 104.;
  l.addScene = add_size;
  if(m_fitted && l.scenes > 0 && (seen - l.header - add_size) / l.scenes < narrow)
  {
    l.header = std::min(l.header, squeezed_header);
    l.addScene = squeezed_add;
  }
  // The place of the next one is a column as well
  const double scene
      = m_fitted ? (seen - l.header - l.addScene) / std::max(l.scenes, 1)
                 : (seen - l.header) / std::max(l.scenes + 1, 4);
  l.scene = std::max(1., std::floor(std::clamp(scene, m_fitted ? 1. : narrow, 200.)));
  if(l.scenes == 0 || !m_fitted)
    l.addScene = l.scene;
  const double content = l.header + l.scenes * l.scene + l.addScene;
  l.left = std::max(0., std::min(left, width() - content));

  const double low = l.compact ? 20. : 30.;
  l.bottom = height();
  if(!m_fitted && l.left + content > shownRight())
    l.bottom -= scroll_bar;
  const double room = l.bottom - l.top;
  l.addLane = l.compact ? low : add_size;
  const double laneRoom = room - l.addLane;
  const double lane = laneRoom / std::max(l.lanes, 1);
  l.lane = std::floor(std::clamp(lane, low, l.compact ? 30. : highest_lane));
  if(m_fitted && lane < low)
  {
    l.addLane = std::min(l.addLane, squeezed_add);
    l.lane = std::max(1., std::floor((room - l.addLane) / l.lanes));
  }
  else if(l.lanes * l.lane > laneRoom)
  {
    l.bar = scroll_bar;
  }
  if(l.lanes == 0)
    l.addLane = l.lane;
  l.shownScenes = std::max(
      l.scenes + 1, int(std::ceil((shownWidth(l.left) - l.header) / l.scene)));
  return l;
}

QPointF View::maxScroll(const Layout& l) const
{
  return {
      std::max(0., l.left + l.header + l.scenes * l.scene + l.addScene - shownRight()),
      std::max(0., l.lanes * l.lane + l.addLane - (l.bottom - l.top))};
}

View::ScrollBar View::scrollBar(Spot spot) const
{
  const auto l = layout();
  const auto max = maxScroll(l);
  const bool lanes = spot == Spot::ScrollLanes;
  const double most = lanes ? max.y() : max.x();
  if(m_fitted || !(most > 0.))
    return {};
  const double left = l.left + l.header;
  const QRectF track = lanes ? QRectF{l.left, l.top, scroll_bar, l.bottom - l.top}
                             : QRectF{left, l.bottom, shownRight() - left, scroll_bar};
  const double length = lanes ? track.height() : track.width();
  const double part = std::round(
      std::max(std::min(shortest_handle, length), length * length / (length + most)));
  const double at
      = std::round((length - part) * (lanes ? m_scroll.y() : m_scroll.x()) / most);
  return {
      track, lanes ? QRectF{track.x(), track.y() + at, track.width(), part}
                   : QRectF{track.x() + at, track.y(), part, track.height()}};
}

void View::holdScrollBar(Spot spot, QPointF pos)
{
  const auto [track, handle] = scrollBar(spot);
  // Next to the handle, it comes there
  m_grab = handle.contains(pos) ? pos - handle.topLeft()
                                : QPointF{handle.width() / 2., handle.height() / 2.};
  dragScrollBar(spot, pos);
}

void View::dragScrollBar(Spot spot, QPointF pos)
{
  const auto [track, handle] = scrollBar(spot);
  const auto max = maxScroll(layout());
  const auto to = [](double at, double room, double most) {
    return room > 0. ? std::clamp(at / room, 0., 1.) * most : 0.;
  };
  if(track.isEmpty())
    return;
  const auto at = pos - m_grab - track.topLeft();
  if(spot == Spot::ScrollLanes)
    scrollBy({0., to(at.y(), track.height() - handle.height(), max.y()) - m_scroll.y()});
  else
    scrollBy({to(at.x(), track.width() - handle.width(), max.x()) - m_scroll.x(), 0.});
}

void View::setFitted(bool fitted)
{
  m_fitted = fitted;
  scrollBy({});
  update();
}

double View::contentHeight() const
{
  return 24. + add_size + std::max(int(m_launcher.lanes().size()), 3) * 54.;
}

QRectF View::rect(const Layout& l, CellIndex i) const
{
  const double bar = i.lane < 0 ? 0. : l.bar;
  const double x = i.row < 0 ? l.left + bar
                             : l.left + l.header + i.row * l.scene - m_scroll.x();
  const double w = i.row < 0 ? l.header - bar : l.scene;
  const double y = i.lane < 0 ? 0. : l.top + i.lane * l.lane - m_scroll.y();
  const double h = i.lane < 0 ? l.top : i.lane >= l.lanes ? l.addLane : l.lane;
  return {x, y, w, h};
}

QRectF View::rect(CellIndex i) const
{
  return rect(layout(), i);
}

QRectF View::rect(Spot spot, CellIndex i) const
{
  const auto l = layout();
  switch(spot)
  {
    case Spot::Nothing:
      return {};
    case Spot::Cell:
      return rect(l, i);
    case Spot::LaunchClip:
    case Spot::StopClip: {
      const auto clip = m_cells.at(i);
      const auto cell = inside(clip, rect(l, i));
      if(spot == Spot::LaunchClip)
        return buttonOf(cell);
      return clip && hasStop(*clip, inside(clip, rect(l, i).adjusted(1., 1., -1., -1.)))
                 ? stopOf(cell)
                 : QRectF{};
    }
    case Spot::StopHere: {
      auto r = rect(l, i);
      r.setWidth(std::min(button_width, r.width()));
      return r;
    }
    case Spot::Scene:
      return rect(l, {-1, i.row});
    case Spot::AddScene: {
      auto r = rect(l, {-1, l.scenes});
      r.setWidth(l.addScene);
      return r;
    }
    case Spot::LaunchScene: {
      if(ossia::valid_index(i.row, rows()) && rows()[i.row].known)
        return flag(i.row).launchRect();
      auto r = rect(l, {-1, i.row});
      r.setWidth(std::min(button_width, r.width()));
      return r;
    }
    case Spot::Lane:
    case Spot::LanePort:
    case Spot::AddLane:
      return rect(l, {i.lane, -1});
    case Spot::Volume: {
      const auto r = rect(l, {i.lane, -1});
      if(!isTall(r))
        return {};
      return {r.x() + 10., r.bottom() - 17., r.width() - 40., 10.};
    }
    case Spot::IgnoreScenes: {
      const auto r = rect(l, {i.lane, -1});
      // Where it is narrow, only for a lane that ignores them
      if(r.width() < 130. && ossia::valid_index(i.lane, m_launcher.lanes())
         && !m_launcher.lanes()[i.lane].ignoresScenes)
        return {};
      if(isTall(r))
        return {r.right() - 4. - glyph_width, r.y() + 6., glyph_width, glyph_width};
      if(r.height() < glyph_width || r.width() < 60.)
        return {};
      return {
          r.right() - 24. - glyph_width, std::round(r.center().y() - glyph_width / 2.),
          glyph_width, glyph_width};
    }
    case Spot::StopLane: {
      const auto r = rect(l, {i.lane, -1});
      const double h = isTall(r) ? 24. : r.height();
      return {r.right() - 24., r.bottom() - h, 24., h};
    }
    case Spot::Record:
      if(!m_launcher.recording())
        return {};
      return {l.compact ? l.left + 24. : l.left + l.header - 48., 0., 24., l.top};
    case Spot::StopAll:
      return {l.compact ? l.left : l.left + l.header - 24., 0., 24., l.top};
    case Spot::FollowScenes: {
      if(!m_launcher.hasScenes())
        return {};
      const double buttons = m_launcher.recording() ? 48. : 24.;
      return {
          l.compact ? l.left + buttons : l.left + l.header - buttons - 24., 0., 24., l.top};
    }
    case Spot::ScrollLanes:
    case Spot::ScrollScenes:
      return scrollBar(spot).track;
    case Spot::Quantization: {
      const double buttons
          = 24. * (1 + m_launcher.recording() + m_launcher.hasScenes());
      return {
          l.compact ? l.left + buttons : l.left, 0., std::max(0., l.header - buttons),
          l.top};
    }
  }
  return {};
}

CellIndex View::nearest(QPointF pos) const
{
  const auto l = layout();
  return {
      .lane = int(std::floor((pos.y() - l.top + m_scroll.y()) / l.lane)),
      .row = int(std::floor((pos.x() - l.left - l.header + m_scroll.x()) / l.scene))};
}

Hit View::hit(QPointF pos) const
{
  const auto l = layout();
  if(!boundingRect().contains(pos) || pos.x() < l.left)
    return {};

  for(const auto spot : {Spot::ScrollLanes, Spot::ScrollScenes})
    if(scrollBar(spot).track.contains(pos))
      return {spot, {}, {}};
  if(pos.y() >= l.bottom)
    return {};

  auto at = nearest(pos);
  if(pos.x() < l.left + l.header)
    at.row = -1;
  if(pos.y() < l.top)
    at.lane = -1;
  else if(at.lane >= l.lanes)
    at.lane = pos.y() < rect(l, {l.lanes, 0}).bottom() ? l.lanes : l.lanes + 1;
  if(at.row >= l.shownScenes || at.lane > l.lanes)
    return {};

  if(at.row < 0 && at.lane < 0)
  {
    for(auto spot : {Spot::Record, Spot::StopAll, Spot::FollowScenes})
      if(rect(spot).contains(pos))
        return {spot, {}, {}};
    return {
        m_quantization.isEmpty() || rect(Spot::Quantization).width() < glyph_width
            ? Spot::Nothing
            : Spot::Quantization,
        {},
        {}};
  }
  if(at.lane < 0)
  {
    if(at.row >= l.scenes)
      return {
          rect(Spot::AddScene).contains(pos) ? Spot::AddScene : Spot::Nothing, at, {}};
    return {
        rect(Spot::LaunchScene, at).contains(pos) ? Spot::LaunchScene : Spot::Scene, at,
        {}};
  }
  if(at.row < 0)
  {
    if(at.lane == l.lanes)
      return {Spot::AddLane, at, {}};
    for(auto spot : {Spot::IgnoreScenes, Spot::StopLane, Spot::Volume})
      if(rect(spot, at).contains(pos))
        return {spot, at, {}};
    if(const auto port = portAt(at.lane, pos))
      return {Spot::LanePort, at, {}, port};
    return {Spot::Lane, at, {}};
  }

  Hit h{Spot::Cell, at, {}};
  if(at.lane < l.lanes && at.row < l.scenes)
  {
    h.clip = m_cells.at(at);
    if(h.clip && rect(Spot::StopClip, at).contains(pos))
      h.spot = Spot::StopClip;
    else if(const auto button = h.clip ? Spot::LaunchClip : Spot::StopHere;
            rect(button, at).contains(pos))
      h.spot = button;
  }
  return h;
}

CellClips View::clipsIn(const QRectF& area) const
{
  const auto l = layout();
  CellClips res;
  for(const auto& clip : m_launcher.clips)
    if(const auto i = m_cells.indexOf(clip.id());
       i.lane >= 0 && i.row >= 0 && rect(l, i).intersects(area))
      res.push_back(&clip);
  return res;
}

void View::on_clipRemoved(const LauncherClip& clip)
{
  // Others can still change before the edit is over
  if(m_hovered.clip == &clip)
    m_hovered = {};
  m_messages.clear();
}

std::optional<QColor> View::messagesOf(const Scenario::StateModel& state) const
{
  if(state.empty())
    return std::nullopt;
  const auto [it, isNew] = m_messages.try_emplace(&state);
  if(isNew)
    it->second = Scenario::messagesColor(state, m_launcher.context());
  return it->second;
}

void View::refresh()
{
  m_cells = CellMap{m_launcher};
  m_messages.clear();
  m_bar = barDuration(m_launcher);
  findTriggers();
  scrollBy({});
  m_hovered = m_mouse ? hit(*m_mouse) : Hit{};
  showHelp();
  update();
}

void View::showContents()
{
  m_messages.clear();
  findTriggers();
  showHelp();
  update();
}

void View::showSceneStatus()
{
  updateBlinking();
  showHelp();
  update();
}

void View::redrawPending(const Id<Process::Scene>& scene)
{
  const auto l = layout();
  const auto& lanes = m_launcher.lanes();
  for(int j = 0; j < std::ssize(rows()); j++)
  {
    if(rows()[j].scene != scene)
      continue;
    redraw(rect(l, {-1, j}));
    for(int i = 0; i < std::ssize(lanes); i++)
      if(!lanes[i].ignoresScenes && m_cells.at({i, j}))
        redraw(rect(l, {i, j}));
  }
}

void View::showSceneWait()
{
  if(const auto scene = pendingScene())
    for(int i = 0; i < std::ssize(rows()); i++)
      if(rows()[i].scene == *scene)
        redraw(rect(Spot::Scene, {-1, i}));
}

score::ButtonTile View::tile(bool hovered) const noexcept
{
  return score::buttonTile(*this, hovered);
}

void View::showQuantization()
{
  m_quantization = Scenario::sceneQuantizationName(m_launcher);
  if(const auto src = Scenario::closestParentWithScenes(m_launcher))
    m_rate = Scenario::sceneQuantization(*src.interval);
  redraw(rect(Spot::Quantization));
}

std::optional<Id<Process::Scene>> View::pendingScene() const
{
  const auto src = Scenario::closestParentWithScenes(m_launcher);
  if(!src || !m_launcher.followsScenes())
    return std::nullopt;
  return src.interval->sceneStatus().pending;
}

void View::updateBlinking()
{
  if(!pendingScene())
    m_blinking.stop();
  else if(!m_blinking.isActive())
    m_blinking.start();
}

void View::showRecording()
{
  m_hovered = m_mouse ? hit(*m_mouse) : Hit{};
  showHelp();
  update();
}

void View::redraw(const QRectF& r)
{
  // Those of an item would be drawn as a single one with all that is between.
  if(const auto to = scene(); to && !r.isEmpty())
    to->update(mapRectToScene(r));
}

void View::findTriggers()
{
  const auto& ctx = m_launcher.context();
  m_clipSides.clear();
  const auto& states = m_launcher.triggerStates();
  for(const auto& clip : m_launcher.clips)
  {
    const auto& launch = clip.launch();
    const auto& content = clip.clip();
    const auto it = states.find(clip.id().val());
    const auto state = it != states.end() ? it->second : Process::TriggerState::Idle;
    // What launches the clip, else what its content waits for
    const auto side = [&](const LaunchTrigger& trigger, const Scenario::TimeSyncModel& sync,
                          const Scenario::EventModel& event) {
      Side res{.condition = event.active()};
      if(!launch.trigger.empty() && !trigger.empty())
        res.trigger = Scenario::triggerLook(trigger.expression, state, ctx);
      else if(sync.active())
        res.trigger = Scenario::triggerLook(
            sync.expression(), Process::TriggerState::Idle, ctx);
      return res;
    };
    const Sides sides{
        side(launch.trigger, content.startTimeSync(), content.startEvent()),
        side(launch.release, content.endTimeSync(), content.endEvent())};
    if(!sides.start.empty() || !sides.end.empty())
      m_clipSides.emplace(clip.id().val(), sides);
  }

  const auto src = Scenario::closestParentWithScenes(m_launcher);
  m_sceneTriggers.assign(rows().size(), Scenario::TriggerLook::None);
  for(std::size_t i = 0; src && i < rows().size(); i++)
    if(const auto scene = rows()[i].known ? src.settings->find(rows()[i].scene) : nullptr)
      m_sceneTriggers[i] = Scenario::triggerLook(*src.interval, *scene);
}

void View::showTriggers()
{
  const auto clips = m_clipSides;
  const auto scenes = m_sceneTriggers;
  findTriggers();
  showHelp();
  if(clips.size() != m_clipSides.size() || scenes.size() != m_sceneTriggers.size())
    return update();

  const auto redraw = [this](CellIndex i) {
    this->redraw(triggerRect(i).adjusted(-2., 0., 2., 0.));
  };
  for(int i = 0; i < std::ssize(scenes); i++)
    // Without a mark there is more room for the name
    if((scenes[i] == Scenario::TriggerLook::None)
       != (m_sceneTriggers[i] == Scenario::TriggerLook::None))
      this->redraw(sceneRect(i));
    else if(scenes[i] != m_sceneTriggers[i])
      redraw({-1, i});
  for(const auto& [id, sides] : m_clipSides)
  {
    const auto it = clips.find(id);
    if(it != clips.end() && it->second == sides)
      continue;
    const auto cell = rect(m_cells.indexOf(Id<LauncherClip>{id}));
    if(it == clips.end() || it->second.start.empty() != sides.start.empty()
       || it->second.end.empty() != sides.end.empty())
    {
      this->redraw(cell);
      continue;
    }
    const auto inner = inside(m_cells.at(m_cells.indexOf(Id<LauncherClip>{id})), cell);
    if(it->second.start != sides.start)
      this->redraw({cell.topLeft(), inner.bottomLeft()});
    if(it->second.end != sides.end)
      this->redraw({inner.topRight(), cell.bottomRight()});
  }
}

Scenario::TriggerLook View::trigger(CellIndex cell) const
{
  if(!ossia::valid_index(cell.row, rows()))
    return Scenario::TriggerLook::None;
  if(cell.lane < 0)
    return m_sceneTriggers[cell.row];
  const auto clip = m_cells.at(cell);
  const auto [start, end] = sidesOf(clip);
  using enum Scenario::TriggerLook;
  return end.trigger != None && (start.trigger == None || start.trigger == Set)
             ? end.trigger
             : start.trigger;
}

bool View::hasStop(const LauncherClip& clip, const QRectF& cell) const
{
  return !isSmall(cell)
         && cell.width()
                >= button_width + stop_width + (isTall(cell) ? 0. : name_after_stop)
         && m_launcher.status(clip.lane()).playing == clip.id();
}

QRectF View::titleIn(const LauncherClip& clip, const QRectF& cell) const
{
  auto title = titleOf(cell);
  if(!isTall(cell) && hasStop(clip, cell))
    title.setLeft(title.left() + stop_width);
  return title;
}

View::Sides View::sidesOf(const LauncherClip* clip) const
{
  const auto it = clip ? m_clipSides.find(clip->id().val()) : m_clipSides.end();
  return it != m_clipSides.end() ? it->second : Sides{};
}

QRectF View::inside(const LauncherClip* clip, const QRectF& cell) const
{
  if(isSmall(cell))
    return cell;
  const auto [start, end] = sidesOf(clip);
  const double w = isTall(cell) ? side_width : low_side_width;
  return cell.adjusted(start.empty() ? 0. : w, 0., end.empty() ? 0. : -w, 0.);
}

QRectF View::triggerRect(CellIndex i) const
{
  if(i.lane < 0)
  {
    auto place = flag(i.row).place;
    return takeMark(place);
  }
  const auto cell = rect(i);
  const auto inner = inside(m_cells.at(i), cell);
  return inner.left() > cell.left() ? QRectF{cell.topLeft(), inner.bottomLeft()}
                                    : QRectF{inner.topRight(), cell.bottomRight()};
}

void View::setGhosts(std::vector<CellIndex> ghosts, std::vector<CellIndex> replaced)
{
  if(ghosts == m_ghosts && replaced == m_replaced)
    return;
  m_ghosts = std::move(ghosts);
  m_replaced = std::move(replaced);
  update();
}

void View::setArea(std::optional<QRectF> area)
{
  m_area = area;
  update();
}

void View::setCursorCell(std::optional<CellIndex> cell)
{
  if(cell == m_cursor)
    return;
  m_cursor = cell;
  update();
}

void View::setHeaderSelected(bool selected)
{
  if(selected == m_headerSelected)
    return;
  m_headerSelected = selected;
  update();
}

void View::setVolumeShown(std::optional<int> lane)
{
  if(lane == m_volume)
    return;
  m_volume = lane;
  update();
}

void View::showCell(CellIndex cell)
{
  const auto l = layout();
  const auto r = rect(l, cell);
  // What there is to add stays visible after the last ones
  const auto by = [](double from, double to, double begin, double end) {
    return from < begin ? from - begin : to > end ? std::min(to - end, from - begin) : 0.;
  };
  scrollBy(
      {cell.row < 0
           ? 0.
           : by(r.left(), r.right(), l.left + l.header, shownRight()),
       cell.lane < 0 ? 0. : by(r.top(), r.bottom(), l.top, l.bottom)});
}

void View::scrollBy(QPointF pixels)
{
  const auto max = maxScroll(layout());
  const QPointF to{
      std::clamp(m_scroll.x() + pixels.x(), 0., max.x()),
      std::clamp(m_scroll.y() + pixels.y(), 0., max.y())};
  const bool moved = to != m_scroll;
  m_scroll = to;
  placeEditor();
  if(moved)
    update();
}

QRectF View::nameRect(CellIndex cell) const
{
  if(cell.lane < 0)
    return flag(cell.row).editRect();
  if(cell.row < 0)
    return laneLine(cell.lane).first;
  const auto clip = m_cells.at(cell);
  const auto in = inside(clip, rect(cell).adjusted(1., 1., -1., -1.));
  auto r = clip ? titleIn(*clip, in) : titleOf(in);
  if(clip)
    if(const auto picture = pictureOf(*clip, in); !picture.isEmpty())
      r.setRight(picture.left() - 3.);
  return r;
}

QColor View::ground(CellIndex cell) const
{
  const auto& style = Process::GridStyle::instance();
  if(cell.lane < 0)
    return ossia::valid_index(cell.row, rows()) ? flag(cell.row).ground() : style.header;
  if(cell.row < 0)
    return m_hovered.spot == Spot::Lane && m_hovered.at.lane == cell.lane ? style.cell[0]
                                                                          : style.header;
  const auto clip = m_cells.at(cell);
  if(!clip || !ossia::valid_index(cell.lane, m_launcher.lanes()))
    return style.cell[1];
  if(!missingFile(m_painters, clip->clip()).isEmpty())
    return style.cell[1];
  const auto& lane = m_launcher.lanes()[cell.lane];
  return style
      .tint(
          colorOf(*clip, lane).color(), m_launcher.status(lane.id).playing == clip->id())
      .body;
}

void View::edit(CellIndex cell, const QString& text, std::function<void(QString)> done)
{
  // Validates what it has, and deletes itself
  if(m_editor)
    m_editor->finish(true);
  const auto& lanes = m_launcher.lanes();
  m_edited = {
      ossia::valid_index(cell.lane, lanes) ? std::optional{lanes[cell.lane].id}
                                           : std::nullopt,
      ossia::valid_index(cell.row, rows()) ? std::optional{rows()[cell.row].scene}
                                           : std::nullopt};
  Process::EditedText look;
  look.drawnByItem = true;
  m_editor = Process::editText(*this, nameRect(cell), text, std::move(done), look);
  placeEditor();
}

CellIndex View::editedCell() const
{
  const auto& [lane, scene] = m_edited;
  CellIndex cell;
  if(lane)
    cell.lane = int(
        ossia::find_if(m_launcher.lanes(), [&](const Lane& l) { return l.id == *lane; })
        - m_launcher.lanes().begin());
  if(scene)
    cell.row = int(
        ossia::find_if(rows(), [&](const Row& r) { return r.scene == *scene; })
        - rows().begin());
  return cell;
}

void View::placeEditor()
{
  if(!m_editor)
    return;
  const auto cell = editedCell();
  if((cell.lane >= 0 && !ossia::valid_index(cell.lane, m_launcher.lanes()))
     || (cell.row >= 0 && !ossia::valid_index(cell.row, rows())))
    return;
  const bool lane = cell.lane >= 0, scene = cell.row >= 0;

  const auto l = layout();
  const double x = scene ? l.left + l.header : l.left;
  const double y = lane ? l.top : 0.;
  const QRectF shown{
      x, y, (scene ? width() : l.left + l.header) - x, (lane ? l.bottom : l.top) - y};
  auto r = nameRect(cell);
  if(m_fitted && r.width() < squeezed_editor)
  {
    r.setWidth(squeezed_editor);
    r.moveLeft(std::max(x, std::min(r.left(), width() - squeezed_editor)));
  }
  r &= shown;
  // Out of sight, it keeps the keyboard
  m_editor->setPlace(r.width() < 4. || r.height() < 4. ? QRectF{r.topLeft(), QSizeF{}} : r);
}

bool View::isTyped(CellIndex cell) const
{
  return m_editor && m_editor->isVisible() && editedCell() == cell;
}

void View::paintTyped(QPainter& p) const
{
  if(!m_editor || !m_editor->isVisible() || m_editor->place().isEmpty())
    return;
  const auto cell = editedCell();
  const auto where = m_editor->place();
  // Wider than its cell, it is over the next ones
  if(!rect(cell).contains(where))
    p.fillRect(where.adjusted(-2., 0., 0., 0.), ground(cell));
  m_editor->draw(
      p, where,
      cell.lane < 0 ? score::inkOn(QApplication::palette(), ground(cell))
                    : score::Skin::instance().Light.color());
}

void View::paint_impl(QPainter* painter) const
{
  auto& p = *painter;
  const auto& skin = score::Skin::instance();
  const auto& style = Process::GridStyle::instance();
  const auto l = layout();
  const auto& lanes = m_launcher.lanes();

  p.setRenderHint(QPainter::Antialiasing, false);
  p.setFont(skin.Medium8Pt);
  const double bottom = l.bottom;
  const QRectF body{
      l.left + l.header, l.top, width() - l.left - l.header, bottom - l.top};

  const QRectF seen = exposedRect();

  const auto lands = [&](CellIndex i) {
    const auto r = rect(l, i).adjusted(1., 1., -1., -1.);
    if(!ossia::contains(m_replaced, i))
      return style.emptyPlace(p, r, Process::Place::Lands);
    p.fillRect(r, Process::mix(style.background, style.accent, 0.3));
    style.replaced(p, r);
  };

  // The grid
  p.save();
  p.setClipRect(body, Qt::IntersectClip);
  const auto pending = pendingScene();
  for(int i = 0; i <= l.lanes; i++)
  {
    const auto status = i < l.lanes ? m_launcher.status(lanes[i].id) : LaneStatus{};
    for(int j = 0; j < l.shownScenes; j++)
    {
      const auto r = rect(l, {i, j});
      if(!r.intersects(body) || !r.intersects(seen))
        continue;
      const auto cell = r.adjusted(1., 1., -1., -1.);
      const bool hovered = m_hovered.at == CellIndex{i, j};
      if(i >= l.lanes || j >= l.scenes)
      {
        // Beyond +Scene only the active target is shown. Drag targets are
        // painted separately, since the last hover may be elsewhere.
        if(j > l.scenes && (!hovered || m_fits))
          continue;
        const bool first = (l.lanes == 0 && i == 0 && j < std::max(l.scenes, 1))
                           || (l.scenes == 0 && j == 0 && i < l.lanes);
        style.emptyPlace(
            p, cell,
            m_fits    ? Process::Place::FitsLater
            : hovered ? Process::Place::Hovered
            : first   ? Process::Place::Rest
                      : Process::Place::RestLater);
        continue;
      }
      if(const auto clip = m_cells.at({i, j}))
        paintClip(
            p, *clip, lanes[i], status,
            m_launcher.followsScenes() && pending == clip->scene()
                && !lanes[i].ignoresScenes,
            cell);
      else
        paintEmpty(p, lanes[i], rows()[j], hovered, cell);
    }
  }
  for(const auto& g : m_ghosts)
    if(g.lane >= 0 && g.row >= 0)
      lands(g);
  if(m_cursor && hasFocus() && m_cursor->lane >= 0 && m_cursor->row >= 0
     && ossia::none_of(m_launcher.clips, [](auto& clip) { return clip.selection.get(); }))
    (m_launcher.selection.get() ? Process::GridStyle::selected
                                : Process::GridStyle::current)(
        p, rect(l, *m_cursor).adjusted(1., 1., -1., -1.), 0.);
  p.restore();

  // The scenes
  p.save();
  p.setClipRect(QRectF{body.x(), 0., body.width(), l.top}, Qt::IntersectClip);
  for(int j = 0; j < l.scenes; j++)
    if(const auto r = rect(l, {-1, j}); r.intersects(seen))
      paintScene(p, rows()[j], sceneRect(j));
  paintAdd(
      p, rect(Spot::AddScene).adjusted(1., 0., -1., -1.), tr("Scene"),
      tile(m_hovered.spot == Spot::AddScene), false);
  for(const auto& g : m_ghosts)
    if(g.lane < 0)
      lands(g);
  if(m_headerSelected && m_cursor && m_cursor->lane < 0 && m_cursor->row >= 0)
    Process::GridStyle::selected(p, sceneRect(m_cursor->row));
  p.restore();

  // The lanes
  p.save();
  p.setClipRect(QRectF{l.left, l.top, l.header, bottom - l.top}, Qt::IntersectClip);
  for(int i = 0; i < l.lanes; i++)
  {
    const auto r = rect(l, {i, -1});
    if(!r.intersects(seen))
      continue;
    paintLane(p, lanes[i], i, r.adjusted(0., 1., -1., -1.));
    if(m_headerSelected && m_cursor == CellIndex{i, -1})
      Process::GridStyle::selected(p, r.adjusted(0., 1., -1., -1.));
  }
  for(const auto& g : m_ghosts)
    if(g.row < 0)
      lands(g);
  paintAdd(
      p, rect(l, {l.lanes, -1}).adjusted(0., 1., -1., -1.), tr("Lane"),
      tile(m_hovered.spot == Spot::AddLane), true);
  p.restore();

  // The corner
  if(const QRectF corner{l.left, 0., l.header - 1., l.top - 1.}; corner.intersects(seen))
  {
    p.fillRect(corner, style.header);
    // Align the controls with the scene names above the underline.
    const auto part = [&](Spot spot) {
      // Its signs are over those of the lanes
      const auto r = rect(spot).adjusted(0., 0., 0., -Scenario::scene_line);
      const double w = spot == Spot::Quantization ? r.width() - 4. : button_tile;
      if(w > 0.)
        score::paintButtonTile(
            p, tileAt(r.center(), w) & corner, skin.WidgetPalette,
            tile(m_hovered.spot == spot));
      return r;
    };
    using enum Process::IconState;
    if(const auto r = part(Spot::Quantization);
       !m_quantization.isEmpty() && r.width() >= glyph_width)
    {
      const double margin = std::min(6., (r.width() - glyph_width) / 2.);
      score::paintQuantization(
          p, {r.x() + margin, std::ceil(r.center().y() - glyph_width / 2.)}, m_rate,
          Process::iconColor(m_rate > 0. ? On : Off, style.header));
      if(m_rate > 0.)
        text(
            p, r.adjusted(margin + glyph_width + 4., 0., -4., 0.), m_quantization,
            skin.Light.main.pen_cosmetic);
    }
    square(
        p, part(Spot::StopAll).center(), sign_size,
        Process::iconColor(anyPlays(m_launcher) ? On : Off, style.header));

    if(m_launcher.hasScenes())
    {
      const auto c = part(Spot::FollowScenes).center();
      Process::paintLinked(
          p, {std::floor(c.x()) + 0.5, std::floor(c.y()) + 0.5},
          Process::iconColor(m_launcher.followsScenes() ? On : Off, style.header),
          m_launcher.followsScenes());
      p.setRenderHint(QPainter::Antialiasing, true);
    }

    if(m_launcher.recording())
      paintIntoTracks(p, part(Spot::Record).center(), style.playing(style.header));
  }

  paintTyped(p);

  if(m_area)
  {
    p.setBrush(Qt::NoBrush);
    p.setPen(skin.Base2.main.pen_cosmetic);
    p.drawRect(*m_area);
  }

  m_open.painted();

  for(const auto spot : {Spot::ScrollLanes, Spot::ScrollScenes})
    if(const auto [track, handle] = scrollBar(spot); track.intersects(seen))
    {
      const bool over = m_hovered.spot == spot;
      const double side = (scroll_bar - scroll_handle) / 2.;
      p.fillRect(
          spot == Spot::ScrollLanes ? handle.adjusted(side, 0., -side, 0.)
                                    : handle.adjusted(0., side, 0., -side),
          (over ? skin.Light : skin.Gray).main.brush);
    }
}

void View::paintEmpty(
    QPainter& p, const Lane& lane, const Row& row, bool hovered, const QRectF& r) const
{
  const auto& style = Process::GridStyle::instance();
  const auto& skin = score::Skin::instance();
  const bool over = hovered && m_hovered.spot == Spot::StopHere;
  const QPointF stop{r.x() + button_width / 2. + 1., r.center().y()};
  p.fillRect(r, style.cell[1]);
  if(isSmall(r))
    return;
  style.emptyPlace(
      p, r,
      m_fits             ? Process::Place::FitsCell
      : hovered && !over ? Process::Place::Hovered
                         : Process::Place::RestCell);
  const bool stops = !lane.ignoresScenes && !ossia::contains(lane.kept, row.scene);
  if(over || (stops && (isTall(r) || !hovered)))
  {
    score::paintButtonTile(p, tileAt(stop) & r, skin.WidgetPalette, tile(over));
    square(
        p, stop, 5.,
        m_launcher.status(lane.id).playing ? style.playing(style.cell[1])
        : over ? Process::iconColor(Process::IconState::Off, style.cell[1])
               : QColor{skin.Gray.main.brush.color()});
  }
}

void View::paintClip(
    QPainter& p, const LauncherClip& clip, const Lane& lane, const LaneStatus& status,
    bool pending, const QRectF& r) const
{
  const auto& skin = score::Skin::instance();
  const auto& grid = Process::GridStyle::instance();
  const bool playing = status.playing == clip.id();
  const bool waiting = pending || status.waiting == clip.id();
  const bool stopping = playing && status.waits == LaneStatus::Stop;
  const bool selected = clip.selection.get();
  const bool tall = isTall(r);

  const double base = p.opacity();
  if(clip.muted())
    p.setOpacity(muted_opacity * base);
  const auto missing = missingFile(m_painters, clip.clip());
  const auto tint = grid.tint(colorOf(clip, lane).color(), playing);
  const QColor ground = missing.isEmpty() ? tint.body : grid.cell[1];
  p.fillRect(r, ground);
  const auto border = [&] { Process::GridStyle::selected(p, r); };
  if(isSmall(r))
  {
    // Its color, and whether it plays
    const bool lit = (playing && !stopping) || ((waiting || stopping) && blink());
    p.fillRect(r, lit ? grid.playing(ground) : tint.content);
    p.setOpacity(base);
    if(selected)
      border();
    return;
  }

  const auto& color = colorOf(clip, lane).color();
  const auto in = inside(&clip, r);
  const auto [start, end] = sidesOf(&clip);
  paintSide(p, {r.topLeft(), in.bottomLeft()}, start, ground, color);
  paintSide(p, {in.topRight(), r.bottomRight()}, end, ground, color);

  const bool stops = hasStop(clip, in);
  const auto stop = stops ? stopOf(in) : QRectF{};
  const auto picture = pictureOf(clip, in);
  if(!picture.isEmpty())
    paintPicture(p, clip, picture);
  else if(auto content = contentOf(in); !content.isEmpty())
  {
    // A picture of the sound keeps its place, under what stops it
    if(stops && !hasThumbnail(m_painters, clip.clip()))
      content.setLeft(std::max(content.left(), stop.right() + 2.));
    const bool overTime = paintContent(p, clip, tint, content);
    if(stops)
      p.fillRect(stop & content, ground);
    if(playing && overTime)
      p.fillRect(
          QRectF{
              std::round(content.x() + content.width() * progress(status)), content.y(), 1.,
              content.height()},
          skin.Light.main.brush);
  }
  const auto whole = lineOf(in);
  if(in.height() < two_lines)
  {
    if(playing)
      p.fillRect(
          QRectF{whole.x(), in.bottom() - 2., whole.width() * progress(status), 2.},
          grid.playing(ground));
    if(const auto side = lowEndOf(in); !side.isEmpty())
      paintClipLine(
          p, side,
          {.color = color,
           .end = lineEnd(clip),
           .startMessages = messagesOf(clip.clip().startState()),
           .endMessages = messagesOf(clip.clip().endState())});
  }
  else
  {
    const auto icons = iconsOf(clip, in);
    const double gap = icons.empty() ? 0. : icons.size() * (content_icon + 2.) + 8.;
    paintClipLine(
        p, whole,
        {.color = color,
         .played = playing ? progress(status) : 0.,
         .gap = gap,
         .end = lineEnd(clip),
         .startMessages = messagesOf(clip.clip().startState()),
         .endMessages = messagesOf(clip.clip().endState())});
    for(double x = std::round(whole.center().x() - gap / 2. + 5.); const auto& icon : icons)
    {
      icon.paint(
          &p, QRect{int(x), int(std::round(whole.center().y() - content_icon / 2.)),
                    int(content_icon), int(content_icon)});
      x += content_icon + 2.;
    }
  }

  // The button
  const auto button = buttonOf(in);
  const double sign = tall ? 11. : 8.;
  const QPointF c{
      // With its outline
      button.x() + cell_margin + 0.45 * sign + 0.6,
      std::floor(tall ? button.center().y() : titleOf(in).center().y()) + 0.5};
  score::paintButtonTile(
      p, tileAt({c.x() + 0.075 * sign, c.y()}) & r, skin.WidgetPalette,
      tile(m_hovered.spot == Spot::LaunchClip && m_hovered.clip == &clip));
  if(stops)
  {
    const QPointF at{std::floor(stop.center().x()) + 0.5, c.y()};
    score::paintButtonTile(
        p, tileAt(at) & r, skin.WidgetPalette,
        tile(m_hovered.spot == Spot::StopClip && m_hovered.clip == &clip));
    launchSign(p, c, ground, false, waiting, sign);
    square(
        p, at, sign_size,
        stopping && blink() ? Process::iconColor(Process::IconState::Off, ground)
                            : grid.playing(ground));
  }
  else if(waiting || playing)
    launchSign(p, c, ground, stopping && !waiting, waiting || stopping, sign);
  else
  {
    const auto off = Process::iconColor(Process::IconState::Off, ground);
    triangle(p, c, sign, off, QPen{off, 1.2});
  }

  // The name, and what is about to happen
  QRectF title = titleIn(clip, in);
  const bool typed = isTyped(m_cells.indexOf(clip.id()));
  if(!picture.isEmpty())
    title.setRight(picture.left() - 3.);
  if(!typed && clip.launch().mode != default_launch_mode)
    paintMode(
        p, takeMark(title, mark_width).center(), clip.launch().mode, skin.LightGray);
  if(!typed && (status.waiting == clip.id() || stopping) && status.wait)
    paintWait(p, title, *status.wait);
  else if(!typed && tall && missing.isEmpty() && m_hovered.clip == &clip)
  {
    // Its place stays free otherwise. Next to the button, where a picture is at the right
    const bool alone = !picture.isEmpty();
    const double left = (stops ? stop.right() : button.right()) + 4.;
    const auto where
        = alone ? QRectF{left, button.y(), picture.left() - 3. - left, button.height()}
                : title;
    if(const auto length = lengthIn(where, clip, p.fontMetrics(), alone))
      text(
          p, where, length->first, QPen{Process::GridStyle::instance().label},
          alone ? Qt::AlignLeft : Qt::AlignRight);
  }
  title = nameIn(r, clip, status, p.fontMetrics());
  if(m_hovered.clip == &clip)
    if(const auto width = m_open.textWidth())
      title.setWidth(*width);
  const auto name = typed ? QString{} : clip.metadata().getName();
  if(missing.isEmpty())
    text(p, title, name, skin.Light.main.pen_cosmetic);
  else if(tall)
  {
    text(p, title, name, skin.Warn3.main.pen_cosmetic);
    text(p, contentOf(in), tr("File not found"), skin.Light.main.pen_cosmetic);
  }
  else if(!typed)
    text(p, title, tr("%1: file not found").arg(name), skin.Warn3.main.pen_cosmetic);

  p.setOpacity(base);
  if(selected)
  {
    border();
  }
  else if(!missing.isEmpty())
  {
    p.setBrush(Qt::NoBrush);
    p.setPen(skin.Warn3.main.pen1);
    p.drawRect(r.adjusted(0., 0., -1., -1.));
  }
}

void View::paintSide(
    QPainter& p, const QRectF& r, const Side& side, const QColor& ground,
    const QColor& color) const
{
  if(side.empty() || r.isEmpty())
    return;
  const auto yellow = Process::Style::instance().EventPending().main.brush.color();
  if(r.width() < side_width)
  {
    if(side.trigger != Scenario::TriggerLook::None)
      p.fillRect(
          r, side.trigger == Scenario::TriggerLook::Broken
                 ? score::Skin::instance().Warn3.color()
                 : yellow);
    return;
  }
  p.fillRect(r, Process::mix(ground, color, 0.2));
  Scenario::paintTriggerMark(p, {r.center().x(), r.y() + 9.}, side.trigger);
  if(!side.condition)
    return;
  // As the condition of a scenario: an open circle
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setBrush(Qt::NoBrush);
  p.setPen(QPen{yellow, 1.6, Qt::SolidLine, Qt::FlatCap});
  const double y = r.y() + (side.trigger == Scenario::TriggerLook::None ? 9. : 24.);
  p.drawArc(QRectF{r.center().x() - 3., y - 3.5, 7., 7.}, 50 * 16, 260 * 16);
  p.setRenderHint(QPainter::Antialiasing, false);
}

ossia::small_vector<QIcon, 3>
View::iconsOf(const LauncherClip& clip, const QRectF& cell) const
{
  constexpr std::size_t max = 3;
  ossia::small_vector<QIcon, 3> res;
  if(!isTall(cell) || cell.width() < 70.)
    return res;
  ossia::small_vector<QString, 3> kinds;
  for(const auto& proc : clip.content().processes)
  {
    if(proc.madeByParent() || res.size() == max)
      continue;
    auto kind = proc.category().section('/', 0, 0);
    if(ossia::contains(kinds, kind))
      continue;
    if(const auto& icon = Process::getCategoryIcon(kind); !icon.isNull())
      res.push_back(icon);
    kinds.push_back(std::move(kind));
  }
  return res;
}

QRectF View::pictureOf(const LauncherClip& clip, const QRectF& cell) const
{
  if(!isTall(cell) || cell.width() < 90. || !hasImage(m_painters, clip.clip()))
    return {};
  const double h = cell.height() - line_height - 5.;
  const double w = std::floor(std::min(h * 16. / 9., cell.width() * 0.5));
  return {cell.right() - cell_margin - w, cell.y() + line_height + 1., w, h};
}

void View::paintPicture(QPainter& p, const LauncherClip& clip, const QRectF& r) const
{
  if(r.intersects(exposedRect())
     && !paintFirstImage(p, m_painters, clip.clip(), r, Qt::AlignRight | Qt::AlignVCenter)
             .value_or(true))
    paintAgain();
}

void View::paintAgain() const
{
  if(std::exchange(m_refreshing, true))
    return;
  QTimer::singleShot(200, this, [this] {
    m_refreshing = false;
    const_cast<View*>(this)->update();
  });
}

std::optional<std::pair<QString, double>>
View::lengthIn(
    const QRectF& room, const LauncherClip& clip, const QFontMetrics& font,
    bool alone) const
{
  const auto& s = clip.clip().settings();
  const TimeVal length = s.length.infinite() ? clip.clip().contentDuration() : s.length;
  if(length <= TimeVal::zero())
    return std::nullopt;
  auto shown = m_bar > 0. ? QString::number(double(length.impl) / m_bar, 'g', 3)
                          : tr("%1 s").arg(length.sec(), 0, 'f', 2);
  const double w = std::max(9., font.horizontalAdvance(shown) + 2.);
  if(room.width() < (alone ? w : 3. * w))
    return std::nullopt;
  return std::pair{std::move(shown), w};
}

QRectF View::nameIn(
    const QRectF& cell, const LauncherClip& clip, const LaneStatus& status,
    const QFontMetrics& font) const
{
  const auto in = inside(&clip, cell);
  auto title = titleIn(clip, in);
  const auto picture = pictureOf(clip, in);
  if(!picture.isEmpty())
    title.setRight(picture.left() - 3.);
  if(clip.launch().mode != default_launch_mode)
    takeMark(title, mark_width);
  const bool stopping = status.playing == clip.id() && status.waits == LaneStatus::Stop;
  if((status.waiting == clip.id() || stopping) && status.wait)
    title.setRight(title.right() - waitWidth(font, *status.wait) - 4.);
  else if(
      isTall(cell) && picture.isEmpty()
      && missingFile(m_painters, clip.clip()).isEmpty())
    if(const auto length = lengthIn(title, clip, font, false))
      title.setRight(title.right() - length->second - 4.);
  return title;
}

std::optional<Process::TitleLine> View::title() const
{
  if(!m_mouse || !m_ghosts.empty() || !m_hovered.clip || m_hovered.spot != Spot::Cell)
    return std::nullopt;
  const auto& lanes = m_launcher.lanes();
  const auto cell = rect(m_hovered.at).adjusted(1., 1., -1., -1.);
  if(!ossia::valid_index(m_hovered.at.lane, lanes) || isSmall(cell)
     || !isOnTitle(cell, *m_mouse))
    return std::nullopt;
  const auto& font = score::Skin::instance().Medium8Pt;
  const auto where = nameIn(
      cell, *m_hovered.clip, m_launcher.status(lanes[m_hovered.at.lane].id),
      QFontMetrics{font});
  return Process::TitleLine{
      .corner = where.topLeft(),
      .font = &font,
      .text = m_hovered.clip->metadata().getName(),
      .right = where.right(),
      .box = where};
}

void View::showStatus()
{
  const auto l = layout();
  const auto& lanes = m_launcher.lanes();
  std::vector<LaneStatus> now;
  now.reserve(lanes.size());
  for(auto& lane : lanes)
    now.push_back(m_launcher.status(lane.id));
  const auto before = std::exchange(m_status, std::move(now));

  // Many times per second, what changes is only how far the clips are.
  const auto same = [](LaneStatus a, const LaneStatus& b) {
    a.position = b.position;
    a.wait = b.wait;
    return a == b;
  };
  const bool lit = blink();
  const bool turned = std::exchange(m_lit, lit) != lit;
  const bool changed = !std::ranges::equal(before, m_status, same);
  if(changed)
    showHelp();
  if(changed)
  {
    update();
    return;
  }
  for(int i = 0; i < std::ssize(m_status); i++)
  {
    const auto& s = m_status[i];
    if(s.waits != LaneStatus::Nothing)
    {
      // What waits blinks, and says for how long
      const bool stops = s.waits == LaneStatus::Stop;
      const auto left = [](const LaneStatus& s) { return s.wait ? beats(*s.wait) : QString{}; };
      if(turned || left(s) != left(before[i]))
        if(const auto& clip = stops ? s.playing : s.waiting)
          if(const auto at = m_cells.indexOf(*clip); at.lane >= 0 && at.row >= 0)
            redraw(rect(l, at));
      if(turned && stops)
        redraw(rect(Spot::StopLane, {i, -1}));
    }
    if(s == before[i])
      continue;
    if(!s.playing)
      continue;
    if(const auto at = m_cells.indexOf(*s.playing); at.lane >= 0 && at.row >= 0)
    {
      const auto cell = rect(l, at);
      const auto x = [&](const LaneStatus& to) {
        const auto in = inside(m_cells.at(at), cell.adjusted(1., 1., -1., -1.));
        const auto line = lineOf(in);
        const auto content = contentOf(in);
        const double k = progress(to), a = line.x() + k * line.width();
        return content.isEmpty() ? std::pair{a, a}
                                 : std::minmax({a, content.x() + k * content.width()});
      };
      const auto [a, b] = x(before[i]);
      const auto [c, d] = x(s);
      const double from = std::min(a, c) - 6., to = std::max(b, d) + 6.;
      redraw(QRectF{from, cell.y(), to - from, cell.height()} & cell);
    }
  }
}

//! Returns whether what is painted goes over time
bool View::paintContent(
    QPainter& p, const LauncherClip& clip, const Process::GridStyle::Tint& tint,
    const QRectF& r) const
{
  const TimeVal length = clip.clip().firstPass(clip.clip().settings());
  if(length <= TimeVal::zero() || r.height() < 5. || r.width() < 8.)
    return false;
  const double zoom = double(length.impl) / r.width();
  const auto seen = r & exposedRect();
  const auto image = seen.isEmpty()
                         ? std::optional{true}
                         : paintFirstImage(p, m_painters, clip.clip(), r);
  const bool complete
      = image ? *image
              : paintThumbnail(p, m_painters, clip.clip(), r, seen, zoom, tint.content);
  if(!complete)
    paintAgain();
  paintPasses(p, clip.clip(), r, r, zoom);
  if(hasThumbnail(m_painters, clip.clip()))
    return !image;
  m_graphs.paint(p, clip.clip(), r, r, tint.body, tint.content);
  return false;
}

void View::paintLane(QPainter& p, const Lane& lane, int index, const QRectF& r) const
{
  const auto& skin = score::Skin::instance();
  const auto& style = Process::GridStyle::instance();
  const auto over
      = [&](Spot spot) { return m_hovered.spot == spot && m_hovered.at.lane == index; };
  p.fillRect(r, over(Spot::Lane) ? style.cell[0] : style.header);
  p.fillRect(QRectF{r.x(), r.y(), 3., r.height()}, colorOf(lane.color).main.brush);

  const auto status = m_launcher.status(lane.id);
  const auto stop = rect(Spot::StopLane, {index, -1});
  score::paintButtonTile(
      p, tileAt(stop.center()) & r, skin.WidgetPalette, tile(over(Spot::StopLane)));
  const bool stopping = status.waits == LaneStatus::Stop && blink();
  if(!isSmall(r) || status.playing)
    square(
        p, stop.center(), std::min(sign_size, r.height() - 2.),
        status.playing && !stopping ? QBrush{style.playing(style.header)}
                                    : QBrush{Process::iconColor(
                                          Process::IconState::Off, style.header)});

  const auto volume = rect(Spot::Volume, {index, -1});
  auto [title, taken] = laneLine(index);
  const auto name = laneName(m_launcher.lanes(), lane);
  const bool typed = isTyped({index, -1});
  if(isTall(r) && !typed)
    title.setRight(
        title.right()
        - Process::paintSignals(
            p, title, taken, m_launcher.lanePorts().signalsOf(lane.id)));
  if(const auto sign = rect(Spot::IgnoreScenes, {index, -1});
     !sign.isEmpty() && (lane.ignoresScenes || m_hovered.at == CellIndex{index, -1}))
  {
    using enum Process::IconState;
    score::paintButtonTile(p, sign, skin.WidgetPalette, tile(over(Spot::IgnoreScenes)));
    paintIgnoresScenes(
        p, sign.topLeft(),
        Process::iconColor(lane.ignoresScenes ? On : Off, style.header));
    title.setRight(std::min(title.right(), sign.left() - 2.));
  }
  if(!typed)
    text(
        p, title,
        m_volume == index ? Process::levelToText(Process::Level::Volume, lane.gain)
                          : name,
        skin.Light.main.pen_cosmetic);

  if(!volume.isEmpty())
  {
    const QRectF bar{volume.x(), std::round(volume.center().y()) - 2., volume.width(), 5.};
    Process::paintLevel(p, bar, Process::Level::Volume, lane.gain);
  }
}

std::pair<QRectF, double> View::laneLine(int index) const
{
  const auto& lane = m_launcher.lanes()[index];
  const auto name = laneName(m_launcher.lanes(), lane);
  const QFontMetrics metrics{score::Skin::instance().Medium8Pt};
  auto line = laneTitle(rect(CellIndex{index, -1}).adjusted(0., 1., -1., -1.));
  if(const auto sign = rect(Spot::IgnoreScenes, {index, -1}); !sign.isEmpty())
    line.setRight(std::min(line.right(), sign.left() - 3.));
  return {line, double(metrics.horizontalAdvance(name))};
}

const Process::Port* View::portAt(int lane, QPointF pos) const
{
  const auto [line, taken] = laneLine(lane);
  if(!isTall(rect(CellIndex{lane, -1})))
    return nullptr;
  const auto& id = m_launcher.lanes()[lane].id;
  const auto& ports = m_launcher.lanePorts();
  const auto sign = Process::signalAt(pos, line, taken, ports.signalsOf(id));
  if(!sign)
    return nullptr;
  const auto first = [&](const auto& all) -> const Process::Port* {
    const auto it
        = ossia::find_if(all, [&](const auto* p) { return p->type() == sign->type; });
    return it != all.end() ? *it : nullptr;
  };
  return sign->input ? first(ports.inletsOf(id)) : first(ports.of(id));
}

void View::paintScene(QPainter& p, const Row& row, const QRectF& r) const
{
  const auto& skin = score::Skin::instance();
  const auto& grid = Process::GridStyle::instance();
  const int index = int(&row - rows().data());
  const bool over = m_hovered.at == CellIndex{-1, index}
                    && m_hovered.spot == Spot::LaunchScene;
  if(!row.known)
  {
    const auto& brush = colorOf(row.color);
    const auto content = r.adjusted(0., 0., 0., -Scenario::scene_line);
    p.fillRect(content, grid.tint(brush.color(), false).body);
    text(
        p, content.adjusted(button_width + 1., 0., -4., 0.), row.name,
        skin.Gray.main.pen_cosmetic);
    grid.add(
        p, QRectF{r.x() + 3., r.y(), button_width - 3., content.height()}, tile(over));
    p.fillRect(
        QRectF{r.x(), content.bottom(), r.width(), Scenario::scene_line}, brush.main.brush);
    return;
  }

  const auto shown = flag(index);
  if(shown.place.right() < r.right() && !isSmall(r))
  {
    p.save();
    p.setClipRect(QRectF{shown.place.topRight(), r.bottomRight()}, Qt::IntersectClip);
    Scenario::SceneFlag{r, index, {}, shown.color, shown.look}.paint(
        p, score::ButtonTile::None);
    p.restore();
    paintNoNote(p, {shown.place.right() + 5., r.center().y()}, skin.Gray);
  }
  shown.paint(p, tile(over), isTyped({-1, index}));
  p.setFont(skin.Medium8Pt);
}

Scenario::SceneFlag View::flag(int index) const
{
  using Scenario::SceneLook;
  const auto& row = rows()[index];
  const auto src = Scenario::closestParentWithScenes(m_launcher);
  const auto status = src ? src.interval->sceneStatus() : Process::SceneStatus{};
  const auto here = [&](const auto& clipOf) {
    return ossia::any_of(m_launcher.lanes(), [&](const Lane& lane) {
      const auto id = clipOf(m_launcher.status(lane.id));
      const auto clip = id ? m_launcher.clips.find(*id) : m_launcher.clips.end();
      return clip != m_launcher.clips.end() && clip->scene() == row.scene;
    });
  };
  const auto look = !m_launcher.followsScenes()
                        ? here([](const LaneStatus& s) { return s.waiting; })
                              ? SceneLook::Waiting
                          : here([](const LaneStatus& s) { return s.playing; })
                              ? SceneLook::Playing
                              : SceneLook::None
                    : status.pending == row.scene ? SceneLook::Waiting
                    : status.running && status.current == row.scene
                        // It goes on when all the clips are stopped
                        ? (anyPlays(m_launcher) ? SceneLook::Playing : SceneLook::Current)
                        : SceneLook::None;
  auto r = sceneRect(index);
  // With a mark: no note launches it
  if(!hasNote(index))
    r.setRight(r.right() - mark_width);
  return {
      r,
      index,
      row.name,
      colorOf(row.color).color(),
      look,
      m_sceneTriggers[index],
      look == SceneLook::Waiting && status.wait && m_launcher.followsScenes()
          ? beats(*status.wait) : QString{}};
}

bool View::hasNote(int index) const noexcept
{
  return m_launcher.firstNote() + index <= 127;
}

QRectF View::sceneRect(int index) const
{
  return rect(CellIndex{-1, index}).adjusted(1., 0., -1., -1.);
}

QString View::triggerHelp(const Hit& h) const
{
  const auto look = trigger(h.at);
  if(look == Scenario::TriggerLook::None)
    return {};
  const auto& ctx = m_launcher.context();
  if(h.clip)
  {
    const auto& [press, release]
        = std::tie(h.clip->launch().trigger, h.clip->launch().release);
    QString res = '\n' + Scenario::triggerHelp(press.expression, look, ctx);
    if(!release.empty())
      res += '\n' + tr("Released by: %1").arg(release.expression.toString());
    return res;
  }
  const auto src = Scenario::closestParentWithScenes(m_launcher);
  const auto scene = src ? src.settings->find(rows()[h.at.row].scene) : nullptr;
  return scene ? '\n' + Scenario::triggerHelp(scene->trigger, look, ctx) : QString{};
}

QString View::help(const Hit& h) const
{
  if(auto text = spotHelp(h); !text.isEmpty())
    return text + noteHelp(h) + triggerHelp(h);
  return {};
}

void View::showHelp()
{
  if(m_mouse)
    changeHelp(help(m_hovered));
  else
    setToolTip({});
}

QString View::noteHelp(const Hit& h) const
{
  if((h.spot != Spot::Scene && h.spot != Spot::LaunchScene) || !rows()[h.at.row].known)
    return {};
  const int note = m_launcher.firstNote() + h.at.row;
  return '\n'
         + (note <= 127
                ? tr("Note: %1 %2").arg(score::noteName(note)).arg(note)
                : tr("No note"));
}

QString View::spotHelp(const Hit& h) const
{
  switch(h.spot)
  {
    case Spot::Nothing:
      return {};
    case Spot::Cell:
      if(!h.clip)
        return {};
      if(const auto path = missingFile(m_painters, h.clip->clip()); !path.isEmpty())
        return tr("File not found: %1").arg(path);
      return h.clip->metadata().getName()
             + (h.clip->muted() ? '\n' + tr("Muted") : QString{})
             + launchHelp(h.clip->launch());
    case Spot::LaunchClip:
      switch(h.clip->launch().mode)
      {
        case LaunchMode::Trigger:
          return tr("Launch");
        case LaunchMode::Toggle:
          return tr("Launch, or stop if it plays");
        case LaunchMode::Gate:
          return tr("Hold to play");
        case LaunchMode::Retrigger:
          return tr("Launch, again if it plays");
      }
      return {};
    case Spot::StopClip:
      return tr("Stop the clip");
    case Spot::StopHere:
      return tr("Stop the lane");
    case Spot::Scene:
      return rows()[h.at.row].known
                 ? Process::sceneText(h.at.row, rows()[h.at.row].name)
                 : tr("The interval does not have this scene");
    case Spot::LaunchScene: {
      const auto& row = rows()[h.at.row];
      if(!row.known)
        return tr("Add this scene to the interval");
      if(const auto src = Scenario::closestParentWithScenes(m_launcher))
        if(const auto& status = src.interval->sceneStatus();
           status.running && status.current == row.scene && !anyPlays(m_launcher))
          return tr("The score is in this scene, with its clips stopped. Launch it again");
      return tr("Launch the scene");
    }
    case Spot::AddScene:
      return tr("Add a scene");
    case Spot::LanePort:
      return h.port->name();
    case Spot::IgnoreScenes:
      return tr("Ignore the scenes");
    case Spot::Lane: {
      const auto& lane = m_launcher.lanes()[h.at.lane];
      const auto name = laneName(m_launcher.lanes(), lane);
      const auto signals
          = Process::signalsText(m_launcher.lanePorts().signalsOf(lane.id));
      return signals.isEmpty() ? name : name + '\n' + signals;
    }
    case Spot::Volume:
      return Process::levelHelp(
          Process::Level::Volume, m_launcher.lanes()[h.at.lane].gain);
    case Spot::StopLane:
      return tr("Stop the lane");
    case Spot::AddLane:
      return tr("Add a lane");
    case Spot::StopAll:
      return tr("Stop all the lanes");
    case Spot::Quantization:
      return tr("Quantization");
    case Spot::FollowScenes:
      return m_launcher.followsScenes()
                 ? tr("Follows the scenes\nClick for those launched elsewhere to leave "
                      "these clips as they are, and those launched here to start only them.")
                 : tr("Does not follow the scenes: one launched here only starts these "
                      "clips\nClick to follow them.");
    case Spot::ScrollLanes:
    case Spot::ScrollScenes:
      return {};
    case Spot::Record:
      return tr("Stop, and write what was played in tracks");
  }
  return {};
}

void View::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
  update();
  setFocus(Qt::MouseFocusReason);
  if(event->button() == Qt::LeftButton)
    pressed(event->pos());
  else if(event->button() == Qt::RightButton)
    rightPressed(event->pos());
}

void View::mouseMoveEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
  if(event->buttons() & Qt::LeftButton)
    moved(event->pos());
}

void View::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
  update();
  if(event->button() == Qt::LeftButton)
    released(event->pos());
}

void View::mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
  // Launching fast is not opening, nor is what is done in the content.
  const auto h = hit(event->pos());
  const auto spot = h.spot;
  const bool cell
      = spot == Spot::Cell
        && (!h.clip || isOnTitle(rect(h.at).adjusted(1., 1., -1., -1.), event->pos()));
  if(event->button() == Qt::LeftButton
     && (cell || spot == Spot::Scene || spot == Spot::Lane || spot == Spot::Volume))
    doubleClicked(event->pos());
  else
    mousePressEvent(event);
}

void View::contextMenuEvent(QGraphicsSceneContextMenuEvent* event)
{
  event->accept();
  // As in Track::View
  if(scene() && scene()->mouseGrabberItem() == this)
    ungrabMouse();
  QMetaObject::invokeMethod(
      this, [this, at = event->screenPos(), in = event->scenePos()] {
    askContextMenu(at, in);
  }, Qt::QueuedConnection);
}

void View::hoverMoveEvent(QGraphicsSceneHoverEvent* event)
{
  m_mouse = event->pos();
  const auto h = hit(event->pos());
  if(h.spot == m_hovered.spot && h.at == m_hovered.at && h.clip == m_hovered.clip
     && h.port == m_hovered.port)
    return m_open.refresh();
  m_hovered = h;
  m_open.refresh();
  setToolTip(help(h));
  const auto& skin = score::Skin::instance();
  switch(h.spot)
  {
    case Spot::Nothing:
      unsetCursor();
      break;
    case Spot::Cell:
      if(h.clip)
        setCursor(skin.CursorOpenHand);
      else
        unsetCursor();
      break;
    case Spot::Lane:
    case Spot::Scene:
      unsetCursor();
      break;
    case Spot::Volume:
      setCursor(skin.CursorScaleH);
      break;
    case Spot::ScrollLanes:
    case Spot::ScrollScenes:
      unsetCursor();
      break;
    default:
      setCursor(skin.CursorPointingHand);
      break;
  }
  update();
}

void View::hoverLeaveEvent(QGraphicsSceneHoverEvent* event)
{
  m_mouse.reset();
  m_hovered = {};
  m_open.refresh();
  unsetCursor();
  update();
  LayerView::hoverLeaveEvent(event);
}

void View::wheelEvent(QGraphicsSceneWheelEvent* event)
{
  const auto max = maxScroll(layout());
  QPointF by;
  if(event->orientation() == Qt::Horizontal || (event->modifiers() & Qt::ShiftModifier))
    by.rx() = -event->delta() / 2.;
  else
    (max.y() <= 0. && max.x() > 0. ? by.rx() : by.ry()) = -event->delta() / 2.;
  // Where there is nothing to scroll, the view behind does.
  if((event->modifiers() & Qt::ControlModifier) || (by.x() != 0. && max.x() <= 0.)
     || (by.y() != 0. && max.y() <= 0.))
  {
    event->ignore();
    return;
  }
  event->accept();
  scrollBy(by);
}

bool View::sceneEvent(QEvent* event)
{
  if(event->type() == QEvent::UngrabMouse)
    ungrabbed();
  // Else the arrows... are for others.
  if(event->type() == QEvent::ShortcutOverride)
  {
    const auto key = static_cast<QKeyEvent*>(event);
    const auto mods = key->modifiers() & ~Qt::KeypadModifier;
    switch(key->key())
    {
      case Qt::Key_Left:
      case Qt::Key_Right:
      case Qt::Key_Up:
      case Qt::Key_Down:
      case Qt::Key_F2:
        event->accept();
        return true;
      case Qt::Key_M:
      case Qt::Key_L:
      case Qt::Key_D:
        if(mods == (key->key() == Qt::Key_D ? Qt::ControlModifier : Qt::NoModifier))
        {
          event->accept();
          return true;
        }
        break;
      default:
        break;
    }
  }
  return LayerView::sceneEvent(event);
}

bool View::addProcessAt(QPointF)
{
  return onAddProcess && onAddProcess();
}

void View::keyPressEvent(QKeyEvent* event)
{
  if(onKey && onKey(*event))
    event->accept();
  else
    event->ignore();
}

void View::focusInEvent(QFocusEvent* event)
{
  update();
  LayerView::focusInEvent(event);
}

void View::focusOutEvent(QFocusEvent* event)
{
  update();
  unfocused();
  LayerView::focusOutEvent(event);
}

void View::dragEnterEvent(QGraphicsSceneDragDropEvent* event)
{
  m_presetOver = isPresetOfLauncher(*event->mimeData());
  if(m_presetOver)
    LayerView::dragEnterEvent(event);
  else
  {
    const auto& mime = *event->mimeData();
    m_dropsContent = canDrop(mime, m_context);
    event->setAccepted(
        m_dropsContent || Scenario::draggedTrigger(mime)
        || Scenario::canDropInSceneState(mime));
    if(event->isAccepted())
      dragEnter(event->pos(), mime);
    m_fits = m_dropsContent;
    update();
  }
}

void View::dragMoveEvent(QGraphicsSceneDragDropEvent* event)
{
  if(m_presetOver)
    return;
  dragMove(event->pos(), *event->mimeData());
  // An address is not for an empty cell
  event->setAccepted(m_dropsContent || !m_ghosts.empty());
}

void View::dragLeaveEvent(QGraphicsSceneDragDropEvent* event)
{
  m_fits = false;
  setGhosts({});
  update();
  LayerView::dragLeaveEvent(event);
}

void View::dropEvent(QGraphicsSceneDragDropEvent* event)
{
  m_fits = false;
  setGhosts({});
  update();
  if(isPresetOfLauncher(*event->mimeData()))
    LayerView::dropEvent(event);
  else
  {
    event->accept();
    dropReceived(event->pos(), *event->mimeData());
  }
}

QVariant View::itemChange(GraphicsItemChange change, const QVariant& value)
{
  if(change == ItemSceneHasChanged)
  {
    QObject::disconnect(m_scrolled);
    if(scene() && !scene()->views().empty())
      m_scrolled = connect(
          scene()->views().first()->horizontalScrollBar(), &QScrollBar::valueChanged,
          this, [this] {
        placeEditor();
        update();
      });
  }
  return LayerView::itemChange(change, value);
}
}
