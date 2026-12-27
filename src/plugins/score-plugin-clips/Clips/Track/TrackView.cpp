#include "TrackView.hpp"

#include <Process/ProcessContext.hpp>
#include <Process/ProcessMimeSerialization.hpp>
#include <Process/Style/GridStyle.hpp>
#include <Process/Style/Pixmaps.hpp>
#include <Process/Style/ScenarioStyle.hpp>
#include <Process/TextEditor.hpp>
#include <Process/Thumbnail.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <Clips/ClipLine.hpp>
#include <Clips/Commands/DropContent.hpp>
#include <Clips/Thumbnail.hpp>
#include <Clips/Track/Copy.hpp>
#include <Clips/Track/Drop.hpp>
#include <Clips/Track/TrackModel.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/graphics/GraphicsItem.hpp>
#include <score/graphics/TextInBox.hpp>
#include <score/graphics/widgets/PixmapIconItem.hpp>
#include <score/model/Skin.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/Pixmap.hpp>

#include <QFontMetricsF>
#include <QLineEdit>
#include <QGraphicsScene>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsView>
#include <QKeyEvent>
#include <QPainter>
#include <QTimer>

#include <wobjectimpl.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <tuple>
#include <utility>
W_OBJECT_IMPL(Clips::Track::View)

namespace Clips::Track
{
namespace
{
constexpr double title_height = 15.;
constexpr double line_height = 2.;
constexpr double edge_width = 6.;
//! What the name leaves at both sides
constexpr double side = 7.;
//! How far from its middle a point is still caught
constexpr double point_reach = 7.;
//! Narrower clips are plain blocks.
constexpr double detail_width = 12.;
//! Rows which are lower are only a title.
constexpr double full_height = 24.;
constexpr double text_height = 10.;
constexpr double icon_size = 16.;
//! Of the arrows in the icon
constexpr double loop_height = 12.;
constexpr double short_name = 40.;

double nameWidth(const TrackClip& clip)
{
  return QFontMetricsF{score::Skin::instance().Medium7Pt}.horizontalAdvance(
      clip.metadata().getName());
}
//! Of the height of the track, at both ends
constexpr double drop_beside = 0.15;

//! As high as the capitals of a text that is in `line`
void paintLoop(QPainter& p, double x, const QRectF& line, const QColor& color)
{
  const auto to = p.deviceTransform();
  const double base = score::textIn(p.font(), to, line, Qt::AlignLeft, {}).y();
  const double top = base - score::capitalsIn(p.font(), to);
  const bool antialiased = p.testRenderHint(QPainter::Antialiasing);
  p.setRenderHint(QPainter::Antialiasing, false);
  p.fillRect(QRectF{x, top + 2., 7., 1.}, color);
  p.fillRect(QRectF{x, top + 2., 1., base - top - 2.}, color);
  p.fillRect(QRectF{x, base - 1., 11., 1.}, color);
  p.fillRect(QRectF{x + 10., top + 4., 1., base - top - 4.}, color);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setPen(Qt::NoPen);
  p.setBrush(color);
  const QPointF head[3]{{x + 6., top}, {x + 6., top + 5.}, {x + 9.5, top + 2.5}};
  p.drawPolygon(head, 3);
  p.setRenderHint(QPainter::Antialiasing, antialiased);
}

bool isCompact(const QRectF& r) noexcept
{
  return r.height() < full_height;
}

//! A clip has the color of its track, unless it was given one.
const score::Brush& clipBrush(const TrackClip& clip)
{
  if(hasOwnColor(clip.metadata()))
    return clip.metadata().getColor().getBrush();
  const auto& track = safe_cast<const Model*>(clip.parent())->metadata();
  return hasOwnColor(track) ? track.getColor().getBrush() : score::Skin::instance().Base1;
}

//! One tone from top to bottom, under a line of the color of the clip
struct ClipLook
{
  QColor line;
  QColor body;
  QColor content;
  QColor separator;
  //! Without room for more
  QColor block;
};

ClipLook clipLook(const TrackClip& clip, bool hovered, bool missing)
{
  using Process::mix;
  const auto& skin = score::Skin::instance();
  const auto& ground = Process::GridStyle::instance().background;
  const bool selected = clip.selection.get();
  QColor color = clipBrush(clip).color();
  if(clip.muted())
    color = mix(color, skin.Gray.color(), 0.85);

  ClipLook look{
      .line = color,
      .body = mix(ground, color, selected ? 0.34 : hovered ? 0.27 : 0.2),
      .content = ground.lightness() < 128 ? mix(color, skin.Light.color(), 0.12) : color,
      .separator = mix(ground, color, 0.42),
      .block = mix(ground, color, 0.45)};
  if(missing)
  {
    look.body = Process::GridStyle::instance().cell[1];
    look.line = look.block = skin.Warn3.color();
  }
  if(clip.muted())
    look.line = mix(ground, look.line, 0.6);
  if(selected)
    look.line = skin.Base2.color();
  return look;
}
}

View::View(const Model& track, const Process::Context& ctx, QGraphicsItem* parent)
    : LayerView{parent}
    , m_track{track}
    , m_context{ctx}
    , m_painters{ctx.app.interfaces<Process::ThumbnailPainterList>()}
    , m_graphs{ctx, [this] { update(); }}
    , m_open{*this, [this] { return openTitle(); }, [this] {
      if(m_mouse)
        doubleClicked(*m_mouse);
    }}
{
  setFlag(ItemClipsToShape, true);
  setFlag(ItemIsFocusable, true);
  track.clips.removed.connect<&View::on_clipRemoved>(this);
  // As the playhead: it goes back to 0 when the interval stops
  if(const auto itv = qobject_cast<const Scenario::IntervalModel*>(track.parent()))
  {
    const auto play = [this, &duration = itv->duration] {
      const auto longest = duration.maxDuration();
      const auto whole = longest.infinite() ? duration.defaultDuration() : longest;
      setPlayed(TimeVal{whole * duration.playPercentage()});
    };
    con(itv->duration, &Scenario::IntervalDurations::playPercentageChanged, this, play);
    play();
  }
}

void View::setPlayed(TimeVal date)
{
  if(date == m_played)
    return;
  const auto [from, to]
      = std::minmax({m_played.toPixelsRaw(m_zoom), date.toPixelsRaw(m_zoom)});
  m_played = date;
  update(QRectF{from - 2., 0., to - from + 4., height()});
}

View::~View() = default;

void View::setZoomRatio(ZoomRatio ratio)
{
  m_zoom = ratio;
  update();
}

TimeVal View::date(double x) const noexcept
{
  return TimeVal::fromPixels(x, m_zoom);
}

void View::on_clipRemoved(const TrackClip& clip)
{
  // Others can still change before the edit is over
  m_dirty = true;
  if(m_hovered == &clip)
    m_hovered = nullptr;
  if(m_hoveredToo == &clip)
    m_hoveredToo = nullptr;
}

void View::layoutChanged()
{
  m_dirty = true;
  update();
}

void View::showHelp()
{
  if(m_mouse)
    changeHelp(helpAt(*m_mouse));
}

const std::vector<RowItem>& View::items() const
{
  const bool dirty = std::exchange(m_dirty, false);
  if(dirty && !m_before.empty())
  {
    m_items = m_before;
    for(auto& item : m_items)
    {
      const auto it = m_track.clips.find(Id<TrackClip>{item.id});
      if(it == m_track.clips.end())
      {
        item.clip = nullptr;
        continue;
      }
      if(!item.moves)
        continue;
      const auto now = rowItem(it->placement(), item.id, &*it);
      item.start = now.start;
      item.end = now.end;
      item.row = std::clamp(item.row - m_movingUp, 0, item.rows - 1);
    }
  }
  else if(dirty)
  {
    m_items.clear();
    m_items.reserve(m_track.clips.size());
    for(const auto& clip : m_track.clips)
      m_items.push_back(rowItem(clip.placement(), clip.id().val(), &clip));
    m_layout(m_items);
  }
  return m_items;
}

//! Of the line of a clip, under its name as that of an interval is
double View::lineTop(const QRectF& r) const noexcept
{
  return isCompact(r) ? r.bottom() - m_pixels.one() - line_height
                      : r.top() + title_height - line_height;
}

QRectF View::rect(const RowItem& item) const noexcept
{
  const double x = m_pixels.x(item.start.toPixelsRaw(m_zoom));
  const double end = item.clip && item.clip->clip().isCue()
                         ? x
                         : m_pixels.x(item.end.toPixelsRaw(m_zoom));
  double top = std::round(height() * item.row / item.rows);
  double bottom = std::round(height() * (item.row + 1) / item.rows);
  if(item.moves && m_movingPlace.mode != DropMode::Free)
    std::tie(top, bottom) = zone(m_movingPlace);
  top = m_pixels.y(top);
  return {x, top, end - x, m_pixels.y(bottom) - top};
}

QRectF View::title(const RowItem& item) const noexcept
{
  auto r = rect(item);
  if(!isCompact(r))
    r.setHeight(title_height);
  if(item.next >= 0)
    r.setRight(std::max(r.left(), rect(m_items[item.next]).left()));
  return r;
}

QRectF View::loopRect(const RowItem& item) const noexcept
{
  const auto r = title(item);
  if(!item.clip || r.width() < 56. || r.height() < loop_height)
    return {};
  // Left to the name, when this would only leave some letters of it
  double room = r.width() - 2. * side - icon_size - 2.;
  if(item.clip->muted())
    room -= icon_size - 3.;
  if(room < short_name && nameWidth(*item.clip) > room)
    return {};
  return {r.left() + side - 3., r.top(), icon_size, r.height() - line_height};
}

QRectF View::rect(const TrackClip& clip) const
{
  for(const auto& item : items())
    if(item.clip == &clip)
      return rect(item);
  return {};
}

std::pair<double, double> View::rowOfNew(TimeVal start, TimeVal end) const
{
  constexpr int32_t id = std::numeric_limits<int32_t>::max();
  RowItem made{.start = start, .end = end, .id = id};
  for(const auto& item : items())
    if(item.start < end && start < item.end)
      made.layer = std::max(made.layer, item.layer + 1);
  if(made.layer == 0)
    return {0., height()};
  m_withNew.assign(items().begin(), items().end());
  m_withNew.push_back(made);
  RowLayout{}(m_withNew);
  for(const auto& item : m_withNew)
    if(item.id == id)
    {
      const auto r = rect(item);
      return {r.top(), r.height()};
    }
  return {0., height()};
}

QRectF View::loopRect(const TrackClip& clip) const
{
  for(const auto& item : items())
    if(item.clip == &clip)
      return loopRect(item);
  return {};
}

Hit View::hit(QPointF pos, bool bends) const
{
  Hit best;
  // The handles are over the clips which crossfade, and those of what is
  // selected come first.
  std::tuple<double, bool, bool, int> bestRank;
  for(const auto& item : items())
  {
    const auto r = rect(item);
    // A cue has no width.
    const double around = r.width() < 4. ? 2. : 0.;
    if(!item.clip || pos.x() < r.left() - around || pos.x() > r.right() + around
       || pos.y() < r.top() || pos.y() >= r.bottom())
      continue;

    const auto& clip = *item.clip;
    Hit h{const_cast<TrackClip*>(&clip), Part::Body};
    const double edge = std::min(edge_width, r.width() / 4.);
    const auto loop = loopRect(item);
    double distance = std::numeric_limits<double>::max();
    eachPoint(item, [&](Part part, QPointF where, const RowItem& of, const RowItem* other) {
      const auto d = pos - where;
      const double handleDistance = std::hypot(d.x(), d.y());
      if(std::abs(d.x()) > point_reach || std::abs(d.y()) > point_reach
         || handleDistance >= distance)
        return;
      distance = handleDistance;
      h = {const_cast<TrackClip*>(of.clip), part,
           other ? const_cast<TrackClip*>(other->clip) : nullptr};
    });
    const bool point = h.part != Part::Body;
    const auto slope = [&] {
      if(fadePoints(r.size()) == FadePoints::Nothing)
        return Part::Body;
      const auto line = fadeLine(item);
      const auto on = line ? line->slope(pos) : FadePoint::None;
      return on == FadePoint::InBend    ? Part::FadeInBend
             : on == FadePoint::OutBend ? Part::FadeOutBend
                                        : Part::Body;
    };
    if(bends)
    {
      using enum Part;
      switch(h.part)
      {
        case FadeIn:
        case CrossEnd:
          h = {h.clip, FadeInBend};
          break;
        case FadeOut:
          h.part = FadeOutBend;
          break;
        case CrossStart:
          h = {h.other, FadeOutBend};
          break;
        case Cross:
          h = {h.clip, FadeInBend};
          break;
        case Body:
          h.part = slope();
          break;
        default:
          break;
      }
    }
    if(h.part == Part::Body)
    {
      if(pos.x() <= r.left() + edge)
        h.part = Part::Start;
      else if(pos.x() >= r.right() - edge)
        h.part = Part::End;
      else if(loop.contains(pos))
        h.part = Part::Loop;
      else
        h.part = slope();
    }

    const bool handle = h.part != Part::Body;
    // Of the pieces that a cut left in a crossfade, the title takes those which
    // come in, and the body those which go out: all can be reached.
    const bool onTitle = pos.y() < r.top() + std::min(title_height, r.height() / 2.);
    const int piece = !item.inside ? 1
                      : item.next >= 0 ? (onTitle ? 0 : 3)
                                       : (onTitle ? 3 : 2);
    const std::tuple rank{
        point ? -distance : std::numeric_limits<double>::lowest(), handle,
        handle && clip.selection.get(), piece};
    if(!best.clip || rank >= bestRank)
    {
      best = h;
      bestRank = rank;
    }
  }
  return best;
}

std::vector<TrackClip*> View::clipsIn(const QRectF& area) const
{
  std::vector<TrackClip*> res;
  for(const auto& item : items())
    if(const auto r = rect(item);
       item.clip && r.left() <= area.right() && r.right() >= area.left()
       && r.top() < area.bottom() && r.bottom() > area.top())
      res.push_back(const_cast<TrackClip*>(item.clip));
  return res;
}

void View::setGhosts(std::vector<Placement> ghosts, const DropPlace& place)
{
  if(ghosts == m_ghosts && place == m_ghostsPlace)
    return;
  m_ghosts = std::move(ghosts);
  m_ghostsPlace = place;
  update();
}

void View::setLanding(bool lands)
{
  if(std::exchange(m_lands, lands) != lands)
    update();
}

void View::setMoving(const std::vector<Id<TrackClip>>& clips)
{
  if(clips.empty() && m_before.empty())
    return;
  m_before.clear();
  m_movingPlace = {};
  m_movingUp = 0;
  m_dirty = true;
  if(!clips.empty())
  {
    m_before = items();
    for(auto& item : m_before)
      item.moves = ossia::contains(clips, Id<TrackClip>{item.id});
    // They leave those which they crossfade with
    for(auto& item : m_before)
      for(auto side : {&RowItem::previous, &RowItem::next})
        if(item.*side >= 0 && (item.moves || m_before[item.*side].moves))
        {
          item.*side = -1;
          item.inside = false;
        }
  }
  layoutChanged();
}

void View::setMovingTo(const DropPlace& place, int up)
{
  if(place == m_movingPlace && up == m_movingUp)
    return;
  m_movingPlace = place;
  m_movingUp = up;
  layoutChanged();
}

void View::setDrop(std::optional<Drop> drop)
{
  if(drop == m_drop)
    return;
  m_drop = std::move(drop);
  update();
}

namespace
{
//! The edges, under the title, of what is another row above, or below
std::pair<double, double> dropEdges(const QRectF& r) noexcept
{
  const double title = isCompact(r) ? 0. : title_height;
  const double beside = drop_beside * (r.height() - title);
  return {std::round(r.top() + title + beside), std::round(r.bottom() - beside)};
}
}

const TrackClip* View::stillAt(QPointF pos) const
{
  const TrackClip* res{};
  for(const auto& item : items())
    if(item.clip && !item.moves && rect(item).contains(pos))
      res = item.clip;
  return res;
}

std::pair<double, double> View::zone(const DropPlace& place) const
{
  QRectF on{0., 0., 1., height()};
  if(place.clip != Id<TrackClip>{})
    for(const auto& item : items())
      if(!item.moves && item.clip && item.clip->id() == place.clip)
        on = rect(item);
  const auto [low, high] = dropEdges(on);
  return {
      place.mode == DropMode::Below ? high : on.top(),
      place.mode == DropMode::Above ? low : on.bottom()};
}

DropPlace View::dropPlace(QPointF pos) const
{
  using enum DropMode;
  const auto clip = stillAt(pos);
  const auto r = clip ? rect(*clip) : QRectF{};
  const bool compact = clip && isCompact(r);
  if(clip && !compact && pos.y() < r.top() + title_height)
    return {Replace, clip->id()};
  // Of the track: at any date, whatever is there
  const auto [top, bottom] = dropEdges({0., 0., 1., height()});
  if(pos.y() < top)
    return {.mode = Above};
  if(pos.y() >= bottom)
    return {.mode = Below};
  if(!clip)
    return {.mode = Cut};
  // Between two of its rows
  const auto [low, high] = dropEdges(r);
  return {
      pos.y() < low     ? Above
      : pos.y() >= high ? Below
      : compact         ? Replace
                        : Cut,
      clip->id()};
}

void View::paintZones(QPainter& p, const QRectF& view) const
{
  auto guide = Process::GridStyle::instance().accent;
  guide.setAlphaF(0.3f);
  const auto [top, bottom] = dropEdges(QRectF{0., 0., 1., height()});
  for(const double y : {top, bottom - 1.})
    p.fillRect(QRectF{view.left(), y, view.width(), 1.}, guide);
}

void View::paintDrop(QPainter& p, const QRectF& view) const
{
  const auto& style = Process::GridStyle::instance();
  const auto& place = m_drop->place;
  const double from = m_pixels.x(m_drop->start.toPixelsRaw(m_zoom));
  const double to
      = m_drop->length
            ? std::max(
                from + 4.,
                m_pixels.x((m_drop->start + *m_drop->length).toPixelsRaw(m_zoom)))
            : from + 2.;
  paintZones(p, view);
  // The clips stay where they are
  QRectF replaced;
  if(place.mode == DropMode::Replace)
    for(const auto& item : items())
      if(item.clip && item.clip->id() == place.clip)
        replaced = rect(item).adjusted(0., 0., -m_pixels.one(), 0.);
  p.fillRect(replaced, style.background);
  const auto [first, last] = zone(place);
  const QRectF r{from, first, to - from, last - first};
  p.fillRect(
      r, m_drop->length ? Process::mix(style.background, style.accent, 0.3)
                        : style.accent);
  if(place.mode == DropMode::Replace)
  {
    style.replaced(p, replaced);
    return;
  }
  if(!m_drop->length)
    return;
  p.setBrush(Qt::NoBrush);
  p.setPen(QPen{style.accent, 2., Qt::SolidLine, Qt::SquareCap, Qt::MiterJoin});
  p.drawRect(r.adjusted(1., 1., -1., -1.));
}

void View::setSelectionArea(std::optional<QRectF> rect)
{
  m_area = rect;
  update();
}

void View::setCut(std::optional<Cut> cut)
{
  if(cut == m_cut)
    return;
  m_cut = std::move(cut);
  update();
}

void View::paintCut(QPainter& p) const
{
  const auto& [date, only] = *m_cut;
  const double x = date.toPixelsRaw(m_zoom);
  p.setPen(score::Skin::instance().Light.main.pen_cosmetic);
  for(const auto& item : items())
    if(item.clip && (only ? item.clip->id() == *only : item.clip->selection.get())
       && date > item.clip->start() && date < item.clip->end())
    {
      const auto r = rect(item);
      p.drawLine(QPointF{x, r.top()}, QPointF{x, r.bottom() - 1.});
    }
}

void View::paint_impl(QPainter* painter) const
{
  if(m_zoom <= 0.)
    return;
  auto& p = *painter;
  const auto& skin = score::Skin::instance();

  const QRectF seen = exposedRect();
  // Names stay in sight, whatever the part that is painted
  QRectF view = boundingRect();
  if(const auto slot = clipPath().boundingRect(); !slot.isEmpty())
    view &= slot;
  if(p.device()->devType() == QInternal::Widget)
    if(auto v = getView(p))
      view &= mapFromScene(v->mapToScene(v->viewport()->rect()).boundingRect())
                  .boundingRect();
  if(seen.isEmpty())
    return;
  m_shown = view;
  if(const auto to = p.deviceTransform(); to.type() <= QTransform::TxScale)
    m_pixels = {.scale = to.m11(), .origin = {to.dx(), to.dy()}};
  m_open.painted();

  p.setRenderHint(QPainter::Antialiasing, false);
  p.setFont(skin.Medium7Pt);

  const auto paintAll = [&](bool moves) {
    const auto each = [&](auto&& paint) {
      for(const auto& item : items())
        if(item.clip && item.moves == moves)
          if(const auto r = rect(item);
             r.right() + 4. >= seen.left() && r.left() - 4. <= seen.right())
            paint(item);
    };
    each([&](const RowItem& item) { paintBackground(p, item, seen); });
    each([&](const RowItem& item) { paintClip(p, item, seen, view); });
    // What goes out is under what comes in
    each([&](const RowItem& item) {
      if(item.inside && item.next >= 0)
        paintFrame(p, item);
    });
    if(!m_cut)
      each([&](const RowItem& item) { paintFades(p, item, seen); });
  };
  paintAll(false);
  // All of what moves is over the others
  if(!m_before.empty())
    paintAll(true);

  if(m_track.clips.empty())
    Process::GridStyle::instance().emptyPlace(
        p, view,
        !m_ghosts.empty() || m_drop ? Process::Place::Fits
        : m_mouse         ? Process::Place::Hovered
                          : Process::Place::Rest);

  p.setBrush(Qt::NoBrush);
  if(m_lands)
    paintZones(p, view);
  if(!m_ghosts.empty())
  {
    const auto [top, bottom] = zone(m_ghostsPlace);
    for(const auto& ghost : m_ghosts)
    {
      const auto item = rowItem(ghost, 0);
      Process::GridStyle::selected(
          p, {QPointF{m_pixels.x(item.start.toPixelsRaw(m_zoom)), top},
              QPointF{m_pixels.x(item.end.toPixelsRaw(m_zoom)), bottom}});
    }
  }
  if(m_drop)
    paintDrop(p, view);
  if(m_cut)
    paintCut(p);
  paintTyped(p, view);

  if(m_area)
  {
    p.setPen(skin.Base2.main.pen_cosmetic);
    p.drawRect(*m_area);
  }
}

void View::paintBackground(QPainter& p, const RowItem& item, const QRectF& seen) const
{
  const auto& clip = *item.clip;
  const auto r = rect(item);
  if(clip.clip().isCue() || r.width() < detail_width)
    return;
  const auto body = [&](const TrackClip& c) {
    return clipLook(c, m_hovered == &c, !missingFile(m_painters, c.clip()).isEmpty()).body;
  };
  const auto tone = body(clip);
  const double one = m_pixels.one();
  const double end = title(item).right() - (item.next >= 0 ? 0. : one);
  // Round at the bottom
  p.fillRect(QRectF{r.left(), r.top(), end - r.left(), r.height() - one} & seen, tone);
  p.fillRect(
      QRectF{r.left() + one, r.bottom() - one, end - r.left() - 2. * one, one} & seen,
      tone);

  if(item.next >= 0)
    p.fillRect(
        QRectF{end, r.top(), r.right() - end, r.height()} & seen,
        Process::mix(tone, body(*m_items[item.next].clip), 0.5));
}

void View::paintClip(
    QPainter& p, const RowItem& item, const QRectF& seen, const QRectF& view) const
{
  const auto& skin = score::Skin::instance();
  const auto& clip = *item.clip;
  const auto r = rect(item);
  const auto& brush = clipBrush(clip);
  const bool selected = clip.selection.get();
  const bool hovered = m_hovered == &clip;
  const auto& s = clip.clip().settings();
  // The track itself may be drawn dimmed
  const double base = p.opacity();
  const bool missing = !missingFile(m_painters, clip.clip()).isEmpty();

  if(clip.clip().isCue() || r.width() < 1.)
  {
    p.setOpacity(clip.muted() ? 0.35 * base : base);
    p.fillRect(QRectF{r.x() - 1., r.y(), 2., r.height()}, brush.main.brush);
    p.setPen(Qt::NoPen);
    p.setBrush(selected ? skin.Base2.main.brush : brush.main.brush);
    p.setRenderHint(QPainter::Antialiasing, true);
    const double radius = std::min(3.5, r.height() / 2.);
    p.drawEllipse(QPointF{r.x(), r.center().y()}, radius, radius);
    p.setRenderHint(QPainter::Antialiasing, false);
    p.setOpacity(base);
    return;
  }

  const auto look = clipLook(clip, hovered, missing);
  if(r.width() < detail_width)
  {
    const double width = std::max(m_pixels.one(), r.width() - m_pixels.one());
    p.fillRect(QRectF{r.left(), r.top(), width, r.height()} & seen, look.block);
    p.fillRect(QRectF{r.left(), lineTop(r), width, line_height} & seen, look.line);
    return;
  }

  const bool compact = isCompact(r);
  const auto titled = title(item);
  // From the start of the clip to what is after its title
  const QRectF body{
      r.x(), r.y() + title_height, r.width() - m_pixels.one(),
      r.height() - title_height - m_pixels.one()};
  if(clip.muted())
    p.setOpacity(0.4 * base);
  if(!compact)
  {
    if(!paintThumbnail(
           p, m_painters, clip.clip(), body, seen, m_zoom, look.content,
           {.separator = look.separator, .repeated = 0.6})
       && !m_refreshing)
    {
      m_refreshing = true;
      QTimer::singleShot(200, this, [this] {
        m_refreshing = false;
        const_cast<View*>(this)->update();
      });
    }
  }
  paintPasses(p, clip.clip(), compact ? r : body, seen, m_zoom, false);
  if(!compact && !hasThumbnail(m_painters, clip.clip()))
  {
    auto alone = body;
    alone.setRight(titled.right());
    m_graphs.paint(p, clip.clip(), alone, view, look.body, look.content);
  }
  p.setOpacity(base);

  paintSilence(p, item, seen);

  const bool loops = s.end == EndMode::Loop;
  const double scale = m_zoom * clip.clip().content().duration.speed();
  const auto turns = clip.clip().loop();
  paintTrackLine(
      p,
      {r.left(), lineTop(r), titled.width() - (item.next >= 0 ? 0. : m_pixels.one()),
       line_height},
      seen,
      {.color = look.line,
       .played = s.length > TimeVal::zero() ? (m_played - clip.start()) / s.length : 0.,
       .origin = r.left() + TimeVal{turns.end - turns.fold(s.contentStart)}.toPixelsRaw(scale),
       .period = loops ? turns.length().toPixelsRaw(scale) : 0.});

  const auto loop = loopRect(item);
  const auto& name = clip.metadata().getName();
  const bool two = body.height() >= text_height + 2.;

  if(auto named = nameRect(item, view); !named.isEmpty() && !isTyped(clip))
  {
    if(clip.muted() && named.left() - r.left() >= icon_size)
      p.drawPixmap(
          QPointF{
              std::round(named.left() - icon_size),
              std::round((titled.top() + lineTop(r) - icon_size) / 2.)},
          Process::Pixmaps::instance().node_muted);
    {
      const auto open = hovered ? m_open.textWidth() : std::nullopt;
      const double left = named.left(), right = open ? left + *open : named.right();
      p.setOpacity(clip.muted() ? 0.6 * base : base);
      const auto text = [&](double top, double height, const QString& str) {
        score::drawTextIn(
            p, QRectF{left, top, right - left, height}, Qt::AlignLeft, str);
      };
      p.setPen((missing ? skin.Warn3 : skin.Light).main.pen_cosmetic);
      text(
          titled.top(), lineTop(r) - titled.top(),
          missing && !two ? tr("%1: file not found").arg(name) : name);
      if(missing && two)
      {
        p.setPen(skin.Light.main.pen_cosmetic);
        text(body.top() + 1., text_height, tr("File not found"));
      }
      p.setOpacity(base);
    }
  }

  if(!loop.isEmpty())
  {
    const QPointF at{
        std::round(loop.left()), std::round(loop.center().y() - icon_size / 2.)};
    score::paintButtonTile(
        p, QRectF{at, QSizeF{icon_size, icon_size}} & loop, skin.WidgetPalette,
        score::buttonTile(*this, m_hovered == &clip && m_hoveredPart == Part::Loop));
    paintLoop(
        p, at.x() + 2., {loop.x(), titled.top(), 0., lineTop(r) - titled.top()},
        Process::iconColor(
            loops ? Process::IconState::On : Process::IconState::Off, look.body));
  }
  paintFrame(p, item);
}

QRectF View::nameRect(const RowItem& item, const QRectF& view) const
{
  const auto r = rect(item);
  if(!item.clip || item.clip->clip().isCue() || r.width() < detail_width
     || lineTop(r) - r.top() < text_height)
    return {};
  // Next to where the handle of the fade shows up
  const auto titled = title(item);
  const auto loop = loopRect(item);
  const double name = nameWidth(*item.clip);
  double right = std::min(titled.right() - side - 3., view.right());
  double left
      = std::max(loop.isEmpty() ? r.left() + side : loop.right() - 1., view.left()) + 3.;
  if(item.clip->muted())
    if(const double after = left + icon_size - 3.; right - after >= std::min(name, 24.))
      left = after;
  if(loop.isEmpty() && name > right - left)
  {
    // Without the space around it
    left = std::max(r.left() + 2., view.left() + 3.);
    right = std::min(titled.right() - m_pixels.one() - 1., view.right());
  }
  if(right - left < 3.)
    return {};
  return {left, titled.top(), right - left, lineTop(r) - titled.top()};
}

bool View::isOnTitle(const TrackClip& clip, QPointF pos) const
{
  const auto r = rect(clip);
  return isCompact(r) || r.width() < detail_width || pos.y() < r.top() + title_height;
}

std::optional<Process::TitleLine> View::openTitle() const
{
  if(!m_mouse || !m_hovered || m_hoveredPart != Part::Body || m_cut
     || !isOnTitle(*m_hovered, *m_mouse))
    return std::nullopt;
  for(const auto& item : items())
    if(item.clip == m_hovered)
      if(const auto named = nameRect(item, m_shown); named.width() > 16.)
        return Process::titleLine(
            score::Skin::instance().Medium7Pt, named, m_hovered->metadata().getName());
  return std::nullopt;
}

void View::paintFrame(QPainter& p, const RowItem& item) const
{
  const auto r = rect(item);
  const auto& clip = *item.clip;
  if(clip.clip().isCue() || r.width() < detail_width)
    return;
  const bool selected = clip.selection.get();
  const bool compact = isCompact(r);
  const bool under = item.inside && item.next >= 0;
  const double top = compact ? r.top() : r.top() + title_height;

  if(selected)
    Process::GridStyle::selected(
        p, under ? QRectF{QPointF{r.left(), top}, r.bottomRight()}
                 : r.adjusted(0., 0., -m_pixels.one(), 0.));
  else if(under)
    p.fillRect(
        QRectF{r.left(), top, m_pixels.one(), r.bottom() - top - m_pixels.one()},
        clipBrush(clip).main.brush);
}

FadePoint fadePoint(Part part) noexcept
{
  switch(part)
  {
    case Part::FadeIn:
    case Part::CrossEnd:
      return FadePoint::In;
    case Part::FadeOut:
    case Part::CrossStart:
      return FadePoint::Out;
    case Part::FadeInBend:
      return FadePoint::InBend;
    case Part::FadeOutBend:
      return FadePoint::OutBend;
    case Part::Volume:
      return FadePoint::Volume;
    default:
      return FadePoint::None;
  }
}

std::optional<FadeLine> View::fadeLine(const TrackClip& clip, const ClipSettings& s) const
{
  for(const auto& item : items())
    if(item.clip == &clip)
      return fadeLine(item, s);
  return std::nullopt;
}

std::optional<FadeLine> View::fadeLine(const RowItem& item) const
{
  return fadeLine(item, item.clip->clip().settings());
}

std::optional<FadeLine> View::fadeLine(const RowItem& item, const ClipSettings& s) const
{
  const auto r = rect(item);
  if(r.width() < detail_width || !item.clip->clip().canFade())
    return std::nullopt;
  const double top = r.height() >= 30. ? title_height + line_height : line_height + 1.;
  return FadeLine{s, r.adjusted(0., std::min(top, r.height() - 1.), 0., 0.), m_zoom};
}

const RowItem* View::goingOut(const RowItem& item) const
{
  if(item.previous < 0 || item.inside)
    return nullptr;
  const auto& other = m_items[item.previous];
  return other.clip && !other.inside
                 && crossfades(other.clip->placement(), item.clip->placement())
             ? &other
             : nullptr;
}

const RowItem* View::comingIn(const RowItem& item) const
{
  if(item.next < 0 || item.inside)
    return nullptr;
  const auto& other = m_items[item.next];
  return other.clip && !other.inside
                 && crossfades(item.clip->placement(), other.clip->placement())
             ? &other
             : nullptr;
}

const TrackClip* View::crossedAt(QPointF pos) const
{
  for(const auto& item : items())
  {
    if(!item.clip)
      continue;
    const auto out = goingOut(item);
    if(!out)
      continue;
    const auto r = rect(item) & rect(*out);
    if(r.contains(pos))
      return m_hovered == item.clip ? out->clip : item.clip;
  }
  return nullptr;
}

template <typename F>
void View::eachPoint(const RowItem& item, const F& f) const
{
  const auto shown = fadePoints(rect(item).size());
  if(shown == FadePoints::Nothing)
    return;
  const auto line = fadeLine(item);
  if(!line)
    return;
  const auto out = goingOut(item);
  const auto in = comingIn(item);
  const auto add = [&](FadePoint point, Part part) {
    if(const auto at = line->point(point, shown))
      f(part, *at, item, nullptr);
  };
  if(!out)
    add(FadePoint::In, Part::FadeIn);
  else if(const auto at = line->point(FadePoint::In, shown))
    f(Part::CrossEnd, *at, item, out);
  if(!in)
    add(FadePoint::Out, Part::FadeOut);
  else if(const auto at = line->point(FadePoint::Out, shown))
    f(Part::CrossStart, *at, *in, &item);
  if(out && shown == FadePoints::All)
    if(const auto other = fadeLine(*out))
      f(Part::Cross, crossing(*other, *line), item, out);
  add(FadePoint::Volume, Part::Volume);
}

void View::setFading(std::optional<Fading> fading)
{
  m_fading = std::move(fading);
  update();
}

void View::setPicked(Picked picked)
{
  if(picked.clip == m_picked.clip && picked.point == m_picked.point)
    return;
  m_picked = std::move(picked);
  update();
}

void View::paintSilence(QPainter& p, const RowItem& item, const QRectF& seen) const
{
  const auto& s = item.clip->clip().settings();
  if(s.gain == 1. && s.fadeIn == TimeVal::zero() && s.fadeOut == TimeVal::zero()
     && item.previous < 0)
    return;
  const auto line = fadeLine(item);
  if(!line)
    return;
  const auto r = rect(item);
  // Where two clips cross, it is drawn once: what neither plays
  double from = r.left(),
         to = title(item).right() - (item.next >= 0 ? 0. : m_pixels.one());
  const RowItem* other = item.previous >= 0 ? &m_items[item.previous] : nullptr;
  if(item.inside || (other && (other->inside || !other->clip)))
  {
    if(other)
      from += s.fadeIn.toPixelsRaw(m_zoom);
    if(item.next >= 0)
      to = std::min(to, r.right() - s.fadeOut.toPixelsRaw(m_zoom));
    other = nullptr;
  }
  from = std::max(from, seen.left() - 2.);
  to = std::min(to, seen.right() + 2.);
  const auto over = other ? fadeLine(*other) : std::nullopt;
  line->paintSilence(p, from, to, over ? &*over : nullptr);
}

void View::paintFades(QPainter& p, const RowItem& item, const QRectF& seen) const
{
  if(item.moves)
    return;
  const auto& clip = *item.clip;
  const bool hovered = m_hovered == &clip || m_hoveredToo == &clip;
  const bool dragged = m_fading && (m_fading->clip == &clip || clip.selection.get());
  const bool picked = !m_fading && m_picked.point != FadePoint::None
                      && m_picked.clip == &clip && clip.selection.get();
  if(!hovered && !dragged && !picked)
    return;
  const auto r = rect(item);
  if(fadePoints(r.size()) == FadePoints::Nothing)
    return;
  const auto line = fadeLine(item);
  if(!line)
    return;

  const double from = std::max(r.left(), seen.left() - 8.);
  const double to = std::min(r.right() - m_pixels.one(), seen.right() + 8.);
  line->paintLine(p, from, to);

  const auto lit = m_fading ? m_fading->part : m_hoveredPart;
  if(m_hovered == &clip || m_fading)
    line->paintLit(p, fadePoint(lit), from, to);
  if(picked)
    line->paintLit(p, m_picked.point, from, to);

  eachPoint(item, [&](Part part, QPointF at, const RowItem& of, const RowItem*) {
    const bool on = part == lit && (m_fading ? dragged : of.clip == m_hovered);
    const bool taken = picked && of.clip == &clip && fadePoint(part) == m_picked.point;
    if(hovered || on || picked)
      FadeLine::paintPoint(p, at, on || taken);
    if(on && m_fading && m_fading->clip == of.clip && !m_fading->value.isEmpty())
    {
      const auto& skin = score::Skin::instance();
      const QFontMetricsF fm{p.font()};
      QRectF box{
          at.x() + 10., at.y() + 6., fm.horizontalAdvance(m_fading->value) + 8., 14.};
      if(box.right() > r.right())
        box.moveRight(at.x() - 10.);
      if(box.bottom() > r.bottom())
        box.moveBottom(r.bottom());
      auto ground = Process::GridStyle::instance().background;
      ground.setAlphaF(0.85f);
      p.fillRect(box, ground);
      p.setPen(skin.Light.main.pen_cosmetic);
      p.drawText(box, Qt::AlignCenter, m_fading->value);
    }
  });
}

void View::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
  if(event->button() == Qt::LeftButton)
  {
    if(m_hoveredPart == Part::Loop)
      update();
    setFocus(Qt::MouseFocusReason);
    pressed(event->pos());
  }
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
  if(m_hoveredPart == Part::Loop)
    update();
  if(event->button() == Qt::LeftButton)
    released(event->pos());
}

void View::mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event)
{
  if(event->button() != Qt::LeftButton)
    return mousePressEvent(event);
  event->accept();
  doubleClicked(event->pos());
}

void View::contextMenuEvent(QGraphicsSceneContextMenuEvent* event)
{
  event->accept();
  // The press asked for the focus through a queued connection, and the menu is
  // only shown for the layer which has it. The press also grabbed the mouse,
  // which the menu needs.
  if(scene() && scene()->mouseGrabberItem() == this)
    ungrabMouse();
  QMetaObject::invokeMethod(
      this, [this, at = event->screenPos(), in = event->scenePos()] {
    askContextMenu(at, in);
  }, Qt::QueuedConnection);
}

QString View::tip(const Hit& h) const
{
  switch(h.part)
  {
    case Part::Nothing:
      return {};
    case Part::Body:
      if(const auto path = missingFile(m_painters, h.clip->clip()); !path.isEmpty())
        return tr("File not found: %1").arg(path);
      return tr("%1\nDrag to move, with Ctrl to copy, with Alt to slip what is inside "
                "(and "
                "Ctrl past its ends; a loop turns round). "
                "Drag up or down to put it above or under those it overlaps. Shift or "
                "Ctrl click selects several. S splits on the grid and "
                "Shift+S anywhere, M mutes, L loops. Double-click "
                "the name to "
                "open.")
          .arg(h.clip->metadata().getName());
    case Part::Start:
    case Part::End:
      return tr("Drag to trim. Ctrl does not snap. L loops the content until the end.");
    case Part::FadeIn:
    case Part::FadeOut:
    case Part::FadeInBend:
    case Part::FadeOutBend:
    case Part::Volume:
      return helpOf(fadePoint(h.part));
    case Part::CrossStart:
    case Part::CrossEnd:
      return tr("Drag to change how long the crossfade is");
    case Part::Cross:
      return tr("Drag to move the crossfade, up or down to bend it");
    case Part::Loop:
      return h.clip->clip().settings().end == EndMode::Loop
                 ? tr("Loops until the end of the clip. Click to play it once (L)")
                 : tr("Click to loop until the end of the clip (L)");
  }
  return {};
}

QString View::helpAt(QPointF pos) const
{
  return tip(hit(pos));
}

void View::hoverMoveEvent(QGraphicsSceneHoverEvent* event)
{
  const auto& skin = score::Skin::instance();
  const auto h = hit(event->pos(), event->modifiers() & Qt::ShiftModifier);
  switch(h.part)
  {
    case Part::Nothing:
      unsetCursor();
      break;
    case Part::FadeInBend:
    case Part::FadeOutBend:
      setCursor(skin.CursorScaleV);
      break;
    case Part::Body:
      setCursor(skin.CursorOpenHand);
      break;
    case Part::Loop:
      setCursor(skin.CursorPointingHand);
      break;
    case Part::FadeIn:
    case Part::FadeOut:
    case Part::Volume:
    case Part::CrossStart:
    case Part::Cross:
    case Part::CrossEnd:
      setCursor(skin.cursor(Qt::CrossCursor));
      break;
    default:
      setCursor(skin.CursorScaleH);
      break;
  }
  const auto before = std::tuple{m_hovered.data(), m_hoveredToo.data(), m_hoveredPart};
  m_hovered = h.clip;
  m_hoveredPart = h.part;
  m_hoveredToo = h.other ? h.other : crossedAt(event->pos());
  if(before != std::tuple{m_hovered.data(), m_hoveredToo.data(), m_hoveredPart}
     || (!m_mouse && m_track.clips.empty()))
    update();
  setToolTip(helpAt(event->pos()));
  m_mouse = event->pos();
  m_open.refresh();
  hovered(event->pos());
}

void View::hoverLeaveEvent(QGraphicsSceneHoverEvent* event)
{
  m_hovered = nullptr;
  m_hoveredToo = nullptr;
  m_hoveredPart = Part::Nothing;
  m_mouse.reset();
  m_open.refresh();
  unsetCursor();
  update();
  unhovered();
  LayerView::hoverLeaveEvent(event);
}

namespace
{
bool isKeyOfClips(const QKeyEvent& event)
{
  const auto mods = event.modifiers() & ~Qt::KeypadModifier;
  switch(event.key())
  {
    case Qt::Key_S:
      return mods == Qt::NoModifier || mods == Qt::ShiftModifier;
    case Qt::Key_M:
    case Qt::Key_L:
    case Qt::Key_F2:
    case Qt::Key_Escape:
    case Qt::Key_Left:
    case Qt::Key_Right:
    case Qt::Key_Up:
    case Qt::Key_Down:
      return mods == Qt::NoModifier;
    case Qt::Key_D:
      return mods == Qt::ControlModifier;
  }
  return false;
}
}

bool View::sceneEvent(QEvent* event)
{
  if(event->type() == QEvent::UngrabMouse)
    ungrabbed();
  // Escape is left to the shortcuts there may be, as long as nothing is dragged.
  if(event->type() == QEvent::ShortcutOverride)
    if(const auto& key = static_cast<const QKeyEvent&>(*event);
       isKeyOfClips(key) && key.key() != Qt::Key_Escape)
    {
      event->accept();
      return true;
    }
  return LayerView::sceneEvent(event);
}

void View::keyPressEvent(QKeyEvent* event)
{
  if(isKeyOfClips(*event))
  {
    event->accept();
    keyPressed(event->key());
  }
  else
    event->ignore();
}

bool View::isTyped(const TrackClip& clip) const noexcept
{
  return m_editor && m_editor->isVisible() && m_typed == &clip;
}

QRectF View::typedPlace(const RowItem& item, const QRectF& view) const
{
  constexpr double least_width = 48., most_width = 180., least_height = 14.;
  auto res = nameRect(item, view);
  if(res.isEmpty())
  {
    const auto titled = title(item);
    res = QRectF{
              titled.x() + 3., titled.y(), titled.width() - 3., lineTop(rect(item)) - titled.y()}
          & view;
  }
  if(res.isEmpty())
    return {};
  // Next to a narrow clip, the room that the text needs
  const double typed
      = isTyped(*item.clip) ? QFontMetricsF{score::Skin::instance().Medium7Pt}.horizontalAdvance(
                                  m_editor->line().text())
                                  + 4.
                            : 0.;
  res.setWidth(std::max(res.width(), std::clamp(typed, least_width, most_width)));
  if(res.height() < 8.)
    res.setHeight(least_height);
  return res;
}

void View::paintTyped(QPainter& p, const QRectF& view) const
{
  if(!m_typed || !isTyped(*m_typed))
    return;
  const auto& clip = *m_typed;
  const auto& all = items();
  const auto item = ossia::find_if(all, [&](const RowItem& i) { return i.clip == &clip; });
  if(item == all.end())
    return;
  const auto where = typedPlace(*item, view);
  // Wider than its clip, it is over the next one
  if(!rect(*item).contains(where))
    p.fillRect(
        where.adjusted(-1., 0., 0., 0.),
        clipLook(clip, m_hovered == &clip, !missingFile(m_painters, clip.clip()).isEmpty())
            .body);
  m_editor->draw(p, where, score::Skin::instance().Light.color());
}

void View::rename(const TrackClip& clip, std::function<void(QString)> done)
{
  auto view = boundingRect();
  if(scene() && !scene()->views().empty())
  {
    const auto v = scene()->views().front();
    view &= mapFromScene(v->mapToScene(v->viewport()->rect()).boundingRect())
                .boundingRect();
  }
  QRectF where;
  for(const auto& item : items())
    if(item.clip == &clip)
      where = typedPlace(item, view);
  Process::EditedText look;
  look.font = score::Skin::instance().Medium7Pt;
  look.drawnByItem = true;
  m_editor = Process::editText(
      *this, where, clip.metadata().getName(), std::move(done), look);
  m_typed = &clip;
}

void View::dragEnterEvent(QGraphicsSceneDragDropEvent* event)
{
  m_presetOver = isPresetOfTrack(*event->mimeData());
  if(m_presetOver)
    LayerView::dragEnterEvent(event);
  else if(canDrop(*event->mimeData(), m_context))
  {
    event->accept();
    dragEnter(event->pos(), *event->mimeData());
  }
  else
    event->ignore();
}

void View::dragMoveEvent(QGraphicsSceneDragDropEvent* event)
{
  if(!m_presetOver)
    dragMove(event->pos(), *event->mimeData());
}

void View::dragLeaveEvent(QGraphicsSceneDragDropEvent* event)
{
  setDrop({});
  LayerView::dragLeaveEvent(event);
}

void View::dropEvent(QGraphicsSceneDragDropEvent* event)
{
  setDrop({});
  if(isPresetOfTrack(*event->mimeData()))
    LayerView::dropEvent(event);
  else
  {
    event->accept();
    dropReceived(event->pos(), *event->mimeData());
  }
}
}
