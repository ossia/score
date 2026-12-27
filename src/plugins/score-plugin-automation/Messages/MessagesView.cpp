#include "MessagesView.hpp"

#include <Process/DurationHolder.hpp>
#include <Process/Style/GridStyle.hpp>
#include <Process/Style/ScenarioStyle.hpp>
#include <Process/ValueTakeFile.hpp>

#include <score/graphics/GraphicsItem.hpp>
#include <score/model/Skin.hpp>
#include <score/tools/Bind.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/math.hpp>

#include <QApplication>
#include <QGraphicsSceneDragDropEvent>
#include <QGraphicsSceneHoverEvent>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsSceneWheelEvent>
#include <QGraphicsView>
#include <QKeyEvent>
#include <QMimeData>
#include <QPainter>
#include <QUrl>

#include <Messages/LaneTargets.hpp>
#include <Messages/MessagesEdit.hpp>

#include <cmath>
#include <wobjectimpl.h>

#include <algorithm>
#include <limits>
W_OBJECT_IMPL(Messages::View)

namespace Messages
{
namespace
{
constexpr double grabDistance = 5.;
constexpr double minTextWidth = 24.;
constexpr double minTextHeight = 11.;
constexpr double scrollBarWidth = 6.;

QBrush faded(const QColor& c, int alpha)
{
  auto r = c;
  r.setAlpha(alpha);
  return r;
}
}

namespace
{
void appendValue(QString& out, const ossia::value& v, int limit, bool nested);

template <typename T, typename F>
void appendElements(QString& out, const T& list, int limit, F&& append)
{
  out += '[';
  bool first = true;
  for(const auto& e : list)
  {
    if(!std::exchange(first, false))
      out += QStringLiteral(", ");
    if(out.size() > limit)
    {
      out += QChar{0x2026};
      break;
    }
    append(e);
  }
  out += ']';
}

void appendValue(QString& out, const ossia::value& v, int limit, bool nested)
{
  const auto number = [&](double x) { out += QString::number(x, 'g', 4); };
  switch(v.get_type())
  {
    case ossia::val_type::STRING: {
      const auto& str = v.get<std::string>();
      auto text
          = QString::fromUtf8(str.data(), std::min<qsizetype>(str.size(), 4 * limit))
                .simplified();
      if(text.size() > limit)
        text = text.left(limit) + QChar{0x2026};
      out += nested || text.isEmpty() ? QStringLiteral("\"%1\"").arg(text) : text;
      break;
    }
    case ossia::val_type::BOOL:
      out += v.get<bool>() ? QStringLiteral("true") : QStringLiteral("false");
      break;
    case ossia::val_type::INT:
      out += QString::number(v.get<int>());
      break;
    case ossia::val_type::FLOAT:
      number(v.get<float>());
      break;
    case ossia::val_type::VEC2F:
      appendElements(out, v.get<ossia::vec2f>(), limit, number);
      break;
    case ossia::val_type::VEC3F:
      appendElements(out, v.get<ossia::vec3f>(), limit, number);
      break;
    case ossia::val_type::VEC4F:
      appendElements(out, v.get<ossia::vec4f>(), limit, number);
      break;
    case ossia::val_type::LIST:
      appendElements(out, v.get<std::vector<ossia::value>>(), limit, [&](const auto& e) {
        appendValue(out, e, limit, true);
      });
      break;
    case ossia::val_type::MAP:
      appendElements(out, v.get<ossia::value_map_type>(), limit, [&](const auto& e) {
        out += QString::fromStdString(e.first) + QStringLiteral(": ");
        appendValue(out, e.second, limit, true);
      });
      break;
    case ossia::val_type::IMPULSE:
      out += QObject::tr("impulse");
      break;
    default:
      break;
  }
}
}

QString shortText(const ossia::value& v, int limit)
{
  QString text;
  appendValue(text, v, limit, false);
  return text;
}

static QString helpText()
{
  return View::tr(
      "Messages\nDouble-click: add or edit a value\nDrag: move, Alt to copy, Ctrl not "
      "to snap\nArrows: the next message; with Alt, move\nThe marks at the top are "
      "whole states: drag one with the middle button to a scenario to make it a State");
}

View::View(const ProcessModel& model, QGraphicsItem* parent)
    : LayerView{parent}
    , m_model{model}
{
  setFlags(QGraphicsItem::ItemIsFocusable | QGraphicsItem::ItemClipsToShape);
  setToolTip(helpText());

  con(m_model, &ProcessModel::selectedMessagesChanged, this, [this] {
    showSelection();
    update();
  });
  const auto redraw = [this] { update(); };
  con(m_model, &ProcessModel::lastSentChanged, this, redraw);
  con(m_model, &Process::ProcessModel::durationChanged, this, redraw);
  if(auto* holder = dynamic_cast<const Process::DurationHolder*>(m_model.parent()))
    holder->onLatestEndChanged(*this, redraw);
  con(m_model, &Process::ProcessModel::loopsChanged, this, redraw);
  con(m_model, &Process::ProcessModel::startOffsetChanged, this, redraw);
  con(m_model, &Process::ProcessModel::loopDurationChanged, this, redraw);
  reload();
}

View::~View() = default;

void View::setZoomRatio(ZoomRatio r)
{
  m_zoom = r;
  update();
}

void View::setTargets(const LaneTargets& t)
{
  m_targets = &t;
  connect(&t, &LaneTargets::changed, this, [this] { update(); });
  update();
}

void View::reload()
{
  const auto& all = m_model.messages();
  m_lanes.clear();
  m_lanes.resize(m_model.lanes().size());
  std::vector<std::size_t> counts(m_lanes.size());
  for(const auto& m : all)
    if(const int l = m_model.laneIndex(m.lane); l >= 0)
      counts[l]++;
  for(std::size_t i = 0; i < m_lanes.size(); i++)
  {
    m_lanes[i].messages.reserve(counts[i]);
    m_lanes[i].numeric = counts[i] > 0;
  }
  for(int64_t i = 0; i < std::ssize(all); i++)
  {
    const int l = m_model.laneIndex(all[i].lane);
    if(l < 0)
      continue;
    auto& lane = m_lanes[l];
    if(lane.numeric)
    {
      if(Process::valueTakeNumbers(all[i].value) == 1)
      {
        const double x = Process::valueTakeNumber(all[i].value, 0);
        lane.min = lane.messages.empty() ? x : std::min(lane.min, x);
        lane.max = lane.messages.empty() ? x : std::max(lane.max, x);
      }
      else
        lane.numeric = false;
    }
    lane.messages.push_back(i);
  }
  m_drag = Drag::None;
  m_scroll = std::clamp(m_scroll, 0., maxScroll());
  update();
}

double View::laneHeight() const noexcept
{
  if(m_lanes.empty())
    return 0.;
  return std::clamp(
      std::max(0., height() - headerHeight) / double(m_lanes.size()), minLaneHeight,
      48.);
}

double View::laneTop(int lane) const noexcept
{
  return headerHeight + lane * laneHeight() - m_scroll;
}

double View::maxScroll() const noexcept
{
  return std::max(0., headerHeight + laneHeight() * double(m_lanes.size()) - height());
}

void View::setScroll(double y)
{
  y = std::clamp(y, 0., maxScroll());
  if(y == m_scroll)
    return;
  m_scroll = y;
  update();
}

void View::showSelection()
{
  if(maxScroll() <= 0. || m_drag != Drag::None)
    return;
  const auto top = [this](int64_t i) {
    return laneTop(m_model.laneIndex(m_model.messages()[i].lane));
  };
  const auto& selected = m_model.selectedMessages();
  if(selected.empty() || ossia::any_of(selected, [&](int64_t i) {
    const double y = top(i);
    return y >= headerHeight && y + laneHeight() <= height();
  }))
    return;
  const double y = top(selected.front());
  setScroll(
      y < headerHeight ? m_scroll + y - headerHeight
                       : m_scroll + y + laneHeight() - height());
}

void View::heightChanged(qreal)
{
  setScroll(m_scroll);
}

double View::x(TimeVal date) const noexcept
{
  return m_zoom > 0. ? double(date.impl) / m_zoom : 0.;
}

TimeVal View::dateAt(double x) const noexcept
{
  return TimeVal{int64_t(std::llround(std::max(0., x) * m_zoom))};
}

std::optional<int> View::laneAt(QPointF pos) const noexcept
{
  const double h = laneHeight();
  if(h <= 0. || pos.y() < headerHeight)
    return {};
  const int l = int((pos.y() - headerHeight + m_scroll) / h);
  if(!ossia::valid_index(l, m_lanes))
    return {};
  return l;
}

int64_t View::firstInLane(const LaneMarks& l, TimeVal date) const noexcept
{
  const auto& all = m_model.messages();
  return std::lower_bound(
             l.messages.begin(), l.messages.end(), date,
             [&](int64_t m, TimeVal d) { return all[m].date < d; })
         - l.messages.begin();
}

std::optional<int64_t> View::messageAt(QPointF pos) const noexcept
{
  const auto lane = laneAt(pos);
  if(!lane)
    return {};
  const auto& l = m_lanes[*lane];
  const auto k = firstInLane(l, dateAt(pos.x()));
  std::optional<int64_t> r;
  double best = grabDistance;
  for(auto i : {k - 1, k})
    if(ossia::valid_index(i, l.messages))
      if(const double d
         = std::abs(x(m_model.messages()[l.messages[i]].date) - pos.x());
         d <= best)
      {
        best = d;
        r = l.messages[i];
      }
  if(!r && ossia::valid_index(k - 1, l.messages) && valueText(*lane, k - 1).contains(pos))
    r = l.messages[k - 1];
  return r;
}

QRectF View::valueText(int lane, int64_t i) const
{
  const double h = laneHeight();
  if(h < minTextHeight)
    return {};
  const auto& marks = m_lanes[lane];
  const auto& message = m_model.messages()[marks.messages[i]];
  const double at = x(message.date);
  const double end = ossia::valid_index(i + 1, marks.messages)
                         ? x(m_model.messages()[marks.messages[i + 1]].date)
                         : width();
  const auto type = message.value.get_type();
  if(end - at < minTextWidth || type == ossia::val_type::IMPULSE)
    return {};

  const QFontMetricsF fm{score::Skin::instance().Medium7Pt};
  const double from = m_model.lanes()[lane].kind == Kind::State ? 3. : 6.;
  const double room = end - at - from - 1.;
  double w = fm.horizontalAdvance(label(lane, message.value));
  if(w > room)
  {
    if(type == ossia::val_type::FLOAT || type == ossia::val_type::INT
       || type == ossia::val_type::BOOL)
      return {};
    w = room;
  }
  return {at, laneTop(lane) + h - fm.height(), from + w, fm.height()};
}

std::optional<TimeVal> View::stateAt(QPointF pos) const noexcept
{
  if(pos.y() < 0. || pos.y() >= headerHeight)
    return {};
  const auto& all = m_model.messages();
  const auto k = m_model.firstAt(dateAt(pos.x()));
  std::optional<TimeVal> r;
  double best = grabDistance;
  for(auto i : {k - 1, k})
    if(ossia::valid_index(i, all))
      if(const double d = std::abs(x(all[i].date) - pos.x()); d <= best)
      {
        best = d;
        r = all[i].date;
      }
  return r;
}

QString View::label(int lane, const ossia::value& v, int limit) const
{
  const auto* scene = m_targets ? m_targets->scene(lane, v) : nullptr;
  return scene ? scene->name : shortText(v, limit);
}

void View::select(std::vector<int64_t> messages)
{
  const_cast<ProcessModel&>(m_model).selectMessages(std::move(messages));
}

void View::selectNext(int along, int lanes)
{
  const auto& all = m_model.messages();
  if(all.empty())
    return;
  if(selection().empty())
    return select({along < 0 ? std::ssize(all) - 1 : 0});

  const auto& from
      = all[along < 0 || lanes < 0 ? selection().front() : selection().back()];
  int l = m_model.laneIndex(from.lane) + lanes;
  while(lanes != 0 && ossia::valid_index(l, m_lanes) && m_lanes[l].messages.empty())
    l += lanes;
  if(!ossia::valid_index(l, m_lanes))
    return;
  const auto& marks = m_lanes[l].messages;
  auto i = firstInLane(m_lanes[l], from.date);
  if(lanes == 0)
    i = along > 0 ? firstInLane(m_lanes[l], TimeVal{from.date.impl + 1}) : i - 1;
  else if(i == std::ssize(marks) || (i > 0 && all[marks[i]].date != from.date))
    i--;
  if(!ossia::valid_index(i, marks))
    return;
  select({marks[i]});
  const double h = laneHeight();
  setScroll(
      std::clamp(m_scroll, headerHeight + (l + 1) * h - height(), std::max(0., l * h)));
  ensureVisible(QRectF{x(all[marks[i]].date), laneTop(l), 1., h}, 20, 10);
}

void View::keyPressEvent(QKeyEvent* event)
{
  const bool nudge = event->modifiers() & Qt::AltModifier;
  const int step = event->modifiers() & Qt::ShiftModifier ? 10 : 1;
  switch(event->key())
  {
    case Qt::Key_Left:
      nudge ? nudgeRequested(-step) : selectNext(-1, 0);
      break;
    case Qt::Key_Right:
      nudge ? nudgeRequested(step) : selectNext(1, 0);
      break;
    case Qt::Key_Up:
      selectNext(0, -1);
      break;
    case Qt::Key_Down:
      selectNext(0, 1);
      break;
    default:
      event->ignore();
      return;
  }
  event->accept();
}

void View::selectBand()
{
  const auto band = QRectF{m_press, m_current}.normalized();
  const double h = laneHeight();
  std::vector<int64_t> r;
  if(QGuiApplication::keyboardModifiers() & Qt::ShiftModifier)
    r = selection();
  const auto from = dateAt(band.left()), to = dateAt(band.right());
  for(std::size_t l = 0; l < m_lanes.size(); l++)
  {
    const double top = laneTop(int(l));
    if(top + h < band.top() || top > band.bottom())
      continue;
    const auto& marks = m_lanes[l].messages;
    for(auto i = firstInLane(m_lanes[l], from);
        i < std::ssize(marks) && m_model.messages()[marks[i]].date <= to; i++)
      r.push_back(marks[i]);
  }
  select(std::move(r));
}

std::pair<double, double> View::visibleSpan() const
{
  double left = 0., right = width();
  if(const auto* v = ::getView(*this))
  {
    left = std::max(left, mapFromScene(v->mapToScene(QPoint{0, 0})).x());
    right = std::min(right, mapFromScene(v->mapToScene(QPoint{v->width(), 0})).x());
  }
  // With a start offset, it goes past the slot
  if(const auto slot = clipPath().boundingRect(); !slot.isEmpty())
  {
    left = std::max(left, slot.left());
    right = std::min(right, slot.right());
  }
  return {left, right};
}

QRectF View::scrollHandle(double right) const noexcept
{
  const double range = maxScroll();
  if(range <= 0.)
    return {};
  const double room = height() - headerHeight;
  const double handle = std::max(12., room * room / (room + range));
  return {
      right - scrollBarWidth, headerHeight + (room - handle) * m_scroll / range,
      scrollBarWidth, handle};
}

void View::paint_impl(QPainter* p) const
{
  const auto [left, right] = visibleSpan();
  m_marksDrawn = 0;
  if(right <= left || !(m_zoom > 0.))
    return;

  p->setRenderHint(QPainter::Antialiasing, false);
  const auto& skin = score::Skin::instance();
  if(m_lanes.empty())
  {
    p->setPen(skin.Gray.main.pen1);
    p->setFont(skin.Medium8Pt);
    p->drawText(
        QRectF{left, 0., right - left, height()}.adjusted(4., 0., -4., 0.),
        Qt::AlignCenter | Qt::TextWordWrap,
        tr("Drop addresses from the device explorer, or a State.\nDouble-click to add a "
           "message."));
    return;
  }
  const double h = laneHeight();
  const int first = int(m_scroll / h);
  const int last = std::min<int>(
      std::ssize(m_lanes), int(std::ceil((m_scroll + height() - headerHeight) / h)));
  for(int l = first; l < last; l++)
    paintLane(*p, l, left, right);
  if(const double end = std::max(left, std::floor(playedEndX()));
     end < right)
  {
    p->fillRect(
        QRectF{end, headerHeight, right - end, height() - headerHeight},
        faded(skin.Dark.color(), 130));
    p->fillRect(
        QRectF{end, headerHeight, 1., height() - headerHeight}, skin.Gray.main.brush);
  }
  paintSelection(*p, left, right);
  paintReplaced(*p, left, right);
  paintHeader(*p, left, right);
  paintScrollBar(*p, right);

  if(m_drag == Drag::Band)
  {
    p->setPen(skin.Base2.main.pen_cosmetic);
    p->setBrush(faded(skin.Base2.color(), 40));
    p->drawRect(QRectF{m_press, m_current}.normalized());
  }
}

double View::playedEndX() const
{
  const auto end = m_model.playedEnd();
  return end.infinite() ? std::numeric_limits<double>::max() : x(end);
}

void View::paintScrollBar(QPainter& p, double right) const
{
  const auto handle = scrollHandle(right);
  if(handle.isEmpty())
    return;
  const auto& skin = score::Skin::instance();
  p.fillRect(
      QRectF{handle.left(), headerHeight, scrollBarWidth, height() - headerHeight},
      faded(skin.Dark.color(), 170));
  p.fillRect(
      handle.adjusted(1., 0., 0., 0.),
      m_drag == Drag::Scroll ? skin.Light.main.brush : skin.HalfLight.main.brush);
}

void View::paintHeader(QPainter& p, double left, double right) const
{
  const auto& skin = score::Skin::instance();
  p.fillRect(
      QRectF{left, 0., right - left, headerHeight}, Process::GridStyle::instance().header);
  const auto& all = m_model.messages();
  m_rects.clear();
  for(auto i = m_model.firstAt(dateAt(left - 3.)); i < std::ssize(all);)
  {
    const double at = std::floor(x(all[i].date));
    if(at > right + 3.)
      break;
    m_rects.emplace_back(at, 1., 1., headerHeight - 2.);
    m_rects.emplace_back(at - 1., 1., 3., 3.);
    const auto next = m_model.firstAt(dateAt(at + 1.));
    i = std::max(next, i + 1);
  }
  p.setPen(Qt::NoPen);
  p.setBrush(Process::Style::instance().StateOutline().main.brush);
  p.drawRects(m_rects.data(), int(m_rects.size()));
}

void View::paintLane(QPainter& p, int lane, double left, double right) const
{
  const auto& skin = score::Skin::instance();
  const auto& model = m_model.lanes()[lane];
  const auto& marks = m_lanes[lane];
  const auto& all = m_model.messages();
  const double h = laneHeight();
  const double top = laneTop(lane);
  const double gap = h > 6. ? 1. : 0.;

  if(lane % 2)
    p.fillRect(QRectF{left, top, right - left, h}, faded(skin.Gray.color(), 25));

  const bool missing = m_targets && m_targets->isMissing(lane);
  const auto messageMissing = [&](int64_t i) {
    return missing || (m_targets && m_targets->isMissing(lane, all[i].value));
  };
  const auto sceneOf = [&](int64_t i) {
    return m_targets ? m_targets->scene(lane, all[i].value) : nullptr;
  };
  const QColor color = model.muted                ? skin.Gray.color()
                       : missing                  ? skin.Warn2.color()
                       : model.kind == Kind::Event ? skin.Base4.color()
                                                   : skin.Base1.color();
  const int64_t count = std::ssize(marks.messages);
  auto i = firstInLane(marks, dateAt(left));
  if(model.kind == Kind::State)
    i = std::max<int64_t>(0, i - 1);

  const bool text = h >= minTextHeight;
  p.setFont(skin.Medium7Pt);
  m_rects.clear();
  struct Label
  {
    QRectF rect;
    int64_t message;
  };
  thread_local std::vector<Label> labels;
  labels.clear();
  thread_local std::vector<QRectF> lines, idle;
  lines.clear();
  idle.clear();
  struct Tinted
  {
    QRectF rect;
    QColor color;
  };
  thread_local std::vector<Tinted> tinted;
  tinted.clear();
  const auto playedEnd = m_model.playedEnd();
  const bool loops = m_model.loops();
  const double played = std::floor(playedEndX());

  const double range = marks.max - marks.min;
  while(i < count)
  {
    double at = std::floor(x(all[marks.messages[i]].date));
    if(at > right)
      break;
    // The last message of this column of pixels
    auto next = i + 1;
    if(next < count && x(all[marks.messages[next]].date) < at + 1.)
      next = std::max(next, firstInLane(marks, dateAt(at + 1.)));
    const auto shown = marks.messages[next - 1];
    m_marksDrawn++;

    // On the edge of the view: still seen
    const auto date = all[shown].date;
    const bool isPlayed = loops ? date < playedEnd : date <= playedEnd;
    if(isPlayed && at >= width() - 1.)
      at = width() - 2.;

    // Drawn apart when it is not of the color of the lane
    std::optional<QColor> own;
    if(!model.muted && !missing)
    {
      if(const auto* scene = sceneOf(shown))
        own = scene->color.getBrush().color();
      else if(messageMissing(shown))
        own = skin.Warn2.color();
    }
    const auto fill = [&](std::vector<QRectF>& to, int alpha, const QRectF& r) {
      if(own)
        tinted.push_back({r, faded(*own, alpha).color()});
      else
        to.push_back(r);
    };

    if(model.kind == Kind::State && !isPlayed)
    {
      const double room
          = (next < count ? x(all[marks.messages[next]].date) : width()) - at;
      idle.emplace_back(at, top + gap, 1., h - 2. * gap);
      if(text && room >= minTextWidth)
        labels.push_back({QRectF{at + 3., top, room - 4., h}, shown});
    }
    else if(model.kind == Kind::State)
    {
      const double end = next < count
                             ? std::max(at + 1., std::floor(x(all[marks.messages[next]].date)))
                             : width();
      const double from = std::max(at, left - 2.);
      const double to = std::min({end, right + 2., std::max(at + 1., played)});
      double amount = 1.;
      if(marks.numeric)
        amount = range > 0. ? 0.15
                                  + 0.85
                                        * (Process::valueTakeNumber(all[shown].value, 0)
                                           - marks.min)
                                        / range
                            : 0.5;
      const double full = h - 2. * gap;
      const double y = std::round(top + gap + full * (1. - amount));
      fill(m_rects, 75, {from, y, std::max(1., to - from), top + gap + full - y});
      if(h >= minTextHeight)
        fill(lines, 255, {from, y, std::max(1., to - from), 1.});
      if(text && std::min(end, right + 2.) - from >= minTextWidth)
        labels.push_back(
            {QRectF{from + 3., top, std::min(end, right + 2.) - from - 4., h}, shown});
      if(end - at >= 4.)
        fill(lines, 255, {at, top + gap, 1., full});
    }
    else
    {
      const double before = i > 0 ? at - x(all[marks.messages[i - 1]].date) : 100.;
      const double after = next < count ? x(all[marks.messages[next]].date) - at : 100.;
      const double r = std::min({4., h / 2. - gap, std::max(before, after)});
      if(r < 2. && isPlayed)
        fill(lines, 255, {at, top + gap, 1., h - 2. * gap});
      else if(r < 2.)
        idle.emplace_back(at, top + gap, 1., h - 2. * gap);
      else
      {
        const double y = top + h / 2.;
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(Qt::NoPen);
        p.setBrush(isPlayed ? own.value_or(color) : skin.Gray.color());
        const QPointF diamond[4]{{at, y - r}, {at + r, y}, {at, y + r}, {at - r, y}};
        p.drawConvexPolygon(diamond, 4);
        p.setRenderHint(QPainter::Antialiasing, false);
        const double room = next < count ? after : std::min(width(), right) - at;
        if(text && room >= minTextWidth + r
           && all[shown].value.get_type() != ossia::val_type::IMPULSE)
          labels.push_back({QRectF{at + r + 2., top, room - r - 4., h}, shown});
      }
    }
    i = next;
  }
  p.setPen(Qt::NoPen);
  p.setBrush(faded(color, 75));
  p.drawRects(m_rects.data(), int(m_rects.size()));
  p.setBrush(color);
  p.drawRects(lines.data(), int(lines.size()));
  for(const auto& [rect, tint] : tinted)
    p.fillRect(rect, tint);
  p.setBrush(skin.Gray.color());
  p.drawRects(idle.data(), int(idle.size()));

  if(!text)
    return paintSent(p, lane, left, right);
  const QFontMetricsF fm{skin.Medium7Pt};
  for(const auto& l : labels)
  {
    p.setPen(
        !m_model.isPlayed(all[l.message].date) ? skin.Gray.main.pen1
        : messageMissing(l.message)            ? skin.Warn2.main.pen1
                                               : skin.Light.main.pen1);
    const auto& value = all[l.message].value;
    const auto* scene = sceneOf(l.message);
    auto shown = label(lane, value);
    if(fm.horizontalAdvance(shown) > l.rect.width())
    {
      // The start of a number says something else than the number
      const auto type = value.get_type();
      if(!scene
         && (type == ossia::val_type::FLOAT || type == ossia::val_type::INT
             || type == ossia::val_type::BOOL))
        continue;
      shown = fm.elidedText(shown, Qt::ElideRight, l.rect.width());
    }
    p.drawText(l.rect, Qt::AlignLeft | Qt::AlignBottom, shown);
  }

  paintSent(p, lane, left, right);

  // The address, over what is drawn at the left edge
  const auto name = fm.elidedText(
      model.address.toString_unsafe(), Qt::ElideMiddle,
      std::min(220., (right - left) * 0.4));
  const QRectF box{left, top, fm.horizontalAdvance(name) + 6., std::min(h, fm.height())};
  p.fillRect(box, faded(Process::GridStyle::instance().header, 220));
  p.setPen(
      missing       ? skin.Warn2.main.pen1
      : model.muted ? skin.Gray.main.pen1
                    : skin.Light.main.pen1);
  p.drawText(box.adjusted(3., 0., 0., 0.), Qt::AlignLeft | Qt::AlignVCenter, name);
}

//! The last message sent, up to the next one if it holds
void View::paintSent(QPainter& p, int lane, double left, double right) const
{
  const auto& sent = m_model.lastSent();
  const auto it = sent.find(m_model.lanes()[lane].id);
  if(it == sent.end())
    return;
  const auto& marks = m_lanes[lane];
  const auto& all = m_model.messages();
  // Gone since it was sent
  auto i = firstInLane(marks, it->second);
  if(!ossia::valid_index(i, marks.messages)
     || all[marks.messages[i]].date != it->second)
    return;

  const auto& lit = Process::Style::instance().IntervalPlayFill().main.brush;
  const double h = laneHeight();
  const double top = laneTop(lane);
  const double at = std::min(std::floor(x(it->second)), width() - 2.);
  p.fillRect(QRectF{at - 1., top, 3., h}, lit);
  if(m_model.lanes()[lane].kind != Kind::State)
    return;
  i = firstInLane(marks, TimeVal{it->second.impl + 1});
  const double end = std::min(
      playedEndX(), ossia::valid_index(i, marks.messages)
                                  ? x(all[marks.messages[i]].date)
                                  : width());
  const double from = std::max(at, left), to = std::min(end, right);
  if(to > from)
  {
    p.fillRect(QRectF{from, top, to - from, h}, faded(lit.color(), 50));
    p.fillRect(QRectF{from, top + h - 2., to - from, 2.}, lit);
  }
}

void View::paintSelection(QPainter& p, double left, double right) const
{
  if(selection().empty())
    return;
  const auto& skin = score::Skin::instance();
  const auto& all = m_model.messages();
  const double h = laneHeight();
  const double shift = m_drag == Drag::Move ? x(m_delta) : 0.;

  // One mark a column in each lane
  std::vector<double> last(m_lanes.size(), -1e9);
  m_rects.clear();
  const auto first = m_model.firstAt(dateAt(left - shift - 3.));
  for(auto it = std::lower_bound(selection().begin(), selection().end(), first);
      it != selection().end(); ++it)
  {
    const auto& m = all[*it];
    const double at = std::floor(x(m.date) + shift);
    if(at > right)
      break;
    const int l = m_model.laneIndex(m.lane);
    if(l < 0 || last[l] == at)
      continue;
    last[l] = at;
    if(const double top = laneTop(l); top < height() && top + h > headerHeight)
      m_rects.emplace_back(at - 1., top, 3., h);
  }
  p.setPen(Qt::NoPen);
  p.setBrush(Process::Style::instance().StateSelected().main.brush);
  p.drawRects(m_rects.data(), int(m_rects.size()));
}

std::vector<int64_t> View::replaced() const
{
  std::vector<int64_t> r;
  const auto& all = m_model.messages();
  const auto look = [&](int32_t id, TimeVal date, bool moves) {
    const int l = m_model.laneIndex(id);
    if(!ossia::valid_index(l, m_lanes))
      return;
    const auto& marks = m_lanes[l].messages;
    for(auto i = firstInLane(m_lanes[l], date);
        ossia::valid_index(i, marks) && all[marks[i]].date == date; i++)
      if(!moves
         || !std::binary_search(selection().begin(), selection().end(), marks[i]))
        r.push_back(marks[i]);
  };
  if(m_drag == Drag::Move && m_delta != TimeVal::zero())
    for(auto i : selection())
      look(all[i].lane, all[i].date + m_delta, !m_copies);
  for(const auto& m : m_incoming)
    look(m.lane, m.date + m_dropDate, false);
  std::sort(r.begin(), r.end());
  r.erase(std::unique(r.begin(), r.end()), r.end());
  return r;
}

void View::paintReplaced(QPainter& p, double left, double right) const
{
  if(m_drag != Drag::Move && m_incoming.empty())
    return;
  const auto& all = m_model.messages();
  const auto& warning = score::Skin::instance().Warn2.main.brush;
  const double h = laneHeight();
  for(auto i : replaced())
  {
    const double at = std::floor(x(all[i].date));
    const double top = laneTop(m_model.laneIndex(all[i].lane));
    if(at < left - 5. || at > right + 5. || top >= height() || top + h <= headerHeight)
      continue;
    p.fillRect(QRectF{at - 4., top, 3., h}, warning);
    p.fillRect(QRectF{at + 2., top, 3., h}, warning);
  }
}

void View::scrollTo(double handleTop)
{
  const double room = height() - headerHeight - scrollHandle(0.).height();
  setScroll(room > 0. ? (handleTop - headerHeight) / room * maxScroll() : 0.);
}

void View::wheelEvent(QGraphicsSceneWheelEvent* event)
{
  // At the end of the lanes, the wheel is for what is around
  const double before = m_scroll;
  if(event->orientation() == Qt::Vertical
     && !(event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier)))
    setScroll(m_scroll - event->delta() / 120. * 2. * laneHeight());
  event->setAccepted(m_scroll != before);
}

void View::hoverMoveEvent(QGraphicsSceneHoverEvent* event)
{
  const auto l = laneAt(event->pos());
  if(!l)
  {
    setToolTip(helpText());
    return;
  }
  const auto& lane = m_model.lanes()[*l];
  const auto& marks = m_lanes[*l];
  std::optional<int64_t> shown = messageAt(event->pos());
  if(!shown && lane.kind == Kind::State)
    if(const auto i = firstInLane(marks, dateAt(event->pos().x())); i > 0)
      shown = marks.messages[i - 1];
  QString text = lane.address.toString_unsafe();
  if(lane.muted)
    text += tr(" (muted)");
  if(shown)
    text += '\n' + label(*l, m_model.messages()[*shown].value, 400);
  if(m_targets)
    if(const auto problem = shown
                                ? m_targets->problem(*l, m_model.messages()[*shown].value)
                                : m_targets->problem(*l);
       !problem.isEmpty())
      text += '\n' + problem;
  if(!m_model.isPlayed(shown ? m_model.messages()[*shown].date : dateAt(event->pos().x())))
    text += '\n'
            + (m_model.loops() ? tr("Not sent: at the end of the loop, or after it")
                               : tr("Not sent: after the end"));
  setToolTip(text);
}

void View::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
  pressed(event->pos());
  m_press = m_current = event->pos();
  m_delta = TimeVal::zero();
  m_drag = Drag::None;

  if(const auto right = visibleSpan().second;
     event->button() == Qt::LeftButton && maxScroll() > 0.
     && m_press.x() >= right - scrollBarWidth && m_press.x() <= right
     && m_press.y() >= headerHeight)
  {
    m_drag = Drag::Scroll;
    // Elsewhere than on the handle: brought there
    if(const auto handle = scrollHandle(right); !handle.contains(m_press))
      scrollTo(m_press.y() - handle.height() / 2.);
    m_scrollGrab = m_press.y() - scrollHandle(right).top();
    update();
    return;
  }

  const bool add = event->modifiers() & Qt::ShiftModifier;
  const auto date = stateAt(m_press);
  const auto message = messageAt(m_press);
  if(date || message)
  {
    m_grabbed = date ? *date : m_model.messages()[*message].date;
    std::vector<int64_t> hit;
    if(date)
      for(auto i = m_model.firstAt(*date); i < std::ssize(m_model.messages())
                                           && m_model.messages()[i].date == *date;
          i++)
        hit.push_back(i);
    else
      hit.push_back(*message);

    const bool selected = ossia::all_of(hit, [&](int64_t i) {
      return std::binary_search(selection().begin(), selection().end(), i);
    });
    if(!selected)
    {
      if(add)
        hit.insert(hit.end(), selection().begin(), selection().end());
      select(std::move(hit));
    }
    m_drag = event->button() == Qt::MiddleButton ? Drag::Out
             : event->button() == Qt::LeftButton ? Drag::Pressed
                                                 : Drag::None;
  }
  else if(event->button() == Qt::LeftButton)
  {
    if(!add)
      select({});
    m_drag = Drag::Band;
  }
}

void View::mouseMoveEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
  m_current = event->pos();
  const bool pastThreshold
      = (event->screenPos()
         - event->buttonDownScreenPos(
             m_drag == Drag::Out ? Qt::MiddleButton : Qt::LeftButton))
            .manhattanLength()
        >= QApplication::startDragDistance();
  if(m_drag == Drag::Scroll)
  {
    scrollTo(m_current.y() - m_scrollGrab);
    return;
  }
  if(m_drag == Drag::Out && pastThreshold)
  {
    m_drag = Drag::None;
    dragOutRequested();
    return;
  }
  if(m_drag == Drag::Pressed && pastThreshold)
    m_drag = Drag::Move;
  if(m_drag == Drag::Move)
  {
    TimeVal to{m_grabbed.impl + int64_t((m_current.x() - m_press.x()) * m_zoom)};
    to = std::max(to, TimeVal::zero());
    if(snap)
      to = snap(to);
    m_delta = boundedDelta(m_model, selection(), to - m_grabbed);
    m_copies = event->modifiers() & Qt::AltModifier;
  }
  if(m_drag == Drag::Band)
    selectBand();
  update();
}

void View::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
  const auto drag = std::exchange(m_drag, Drag::None);
  if(drag == Drag::Move && m_delta != TimeVal::zero())
    moveRequested(m_delta, event->modifiers() & Qt::AltModifier);
  released(event->pos());
  update();
}

void View::mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
  m_drag = Drag::None;
  if(event->button() == Qt::LeftButton)
    activated(event->pos(), event->screenPos());
}

namespace
{
bool hasTakes(const QMimeData& mime)
{
  return ossia::any_of(mime.urls(), [](const QUrl& u) {
    return u.toLocalFile().endsWith(QStringLiteral(".values"), Qt::CaseInsensitive);
  });
}
}

void View::dragEnterEvent(QGraphicsSceneDragDropEvent* event)
{
  m_incoming.clear();
  if(canRead(*event->mimeData()))
    for(const auto& m : fromMimeData(*event->mimeData()))
      if(const auto* lane = m_model.lane(m.message.address))
        m_incoming.push_back({m.date, {}, lane->id});
  if(canRead(*event->mimeData()) || hasTakes(*event->mimeData()))
    event->accept();
  else
    LayerView::dragEnterEvent(event);
}

void View::dragMoveEvent(QGraphicsSceneDragDropEvent* event)
{
  event->accept();
  if(m_incoming.empty())
    return;
  const auto date = dateAt(event->pos().x());
  m_dropDate = snap ? snap(date) : date;
  update();
}

void View::dragLeaveEvent(QGraphicsSceneDragDropEvent* event)
{
  m_incoming.clear();
  update();
  LayerView::dragLeaveEvent(event);
}

void View::dropEvent(QGraphicsSceneDragDropEvent* event)
{
  m_incoming.clear();
  update();
  if(canRead(*event->mimeData()) || hasTakes(*event->mimeData()))
  {
    event->accept();
    dropReceived(event->pos(), *event->mimeData());
  }
  else
    LayerView::dropEvent(event);
}
}
