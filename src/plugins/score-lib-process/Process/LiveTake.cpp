#include <ossia/detail/flicks.hpp>
#include <ossia/math/safe_math.hpp>
#include "LiveTake.hpp"

#include <score/model/Skin.hpp>
#include <score/widgets/ApplicationStyle.hpp>

#include <QApplication>
#include <QFontMetrics>
#include <QPainter>

#include <Process/Dataflow/Port.hpp>
#include <Process/Process.hpp>

#include <core/document/Document.hpp>
#include <score/document/DocumentInterface.hpp>
#include <QPainterPath>
#include <QStyleOptionGraphicsItem>
#include <QRectF>

#include <wobjectimpl.h>

#include <algorithm>
#include <cmath>
#include <limits>

W_OBJECT_IMPL(Process::LiveTake)
W_OBJECT_IMPL(Process::LiveTakes)
W_OBJECT_IMPL(Process::RecordArm)

namespace
{
//! What is recording: the skin's red
//! What was recorded, drawn over the dark fill of a take
QColor recordedColor(int alpha = 255)
{
  QColor c = score::Skin::instance().HalfLight.main.brush.color();
  c.setAlpha(alpha);
  return c;
}
//! The fill of a take: the skin's background, tinted with its red
QColor takeFill(int alpha, double red)
{
  const QColor bg = score::Skin::instance().Background1.main.brush.color();
  const QColor r = Process::recordRed();
  return QColor::fromRgbF(
      float(bg.redF() * (1. - red) + r.redF() * red),
      float(bg.greenF() * (1. - red) + r.greenF() * red),
      float(bg.blueF() * (1. - red) + r.blueF() * red), float(alpha / 255.));
}
}

namespace Process
{
QColor recordRed() noexcept
{
  return score::Skin::instance().Tender1.main.brush.color();
}

namespace
{
constexpr int64_t flicksPerSecond = ossia::flicks_per_second<int64_t>;
}

LiveTake::LiveTake(QObject* itv, Kind k, QString n)
    : interval{itv}
    , kind{k}
    , name{std::move(n)}
{
}

LiveTake::~LiveTake() = default;

void LiveTake::addValue(int64_t date, double value, int component)
{
  // A value that is no number is not drawn, nor counted in the range
  if(component < 0 || !ossia::safe_isfinite(value))
    return;
  if(std::size_t(component) >= values.size())
    values.resize(std::size_t(component) + 1);
  auto& s = values[std::size_t(component)];
  if(s.dates.empty())
    s.base = value;
  const float relative = float(value - s.base);
  // In the order of their dates, as they are searched: values of one tick
  // can come in another order, after those of the same date
  if(!s.dates.empty() && date < s.dates.back())
  {
    const auto it = std::upper_bound(s.dates.begin(), s.dates.end(), date);
    const auto i = std::size_t(it - s.dates.begin());
    s.dates.insert(it, date);
    s.relative.insert(i, relative);
  }
  else
  {
    s.dates.push_back(date);
    s.relative.push_back(relative);
  }
  lowest = std::min(lowest, value);
  highest = std::max(highest, value);
  changedFrom = std::min(changedFrom, date);
}

std::size_t LiveTake::valueCount() const noexcept
{
  std::size_t n = 0;
  for(auto& s : values)
    n += s.dates.size();
  return n;
}

QString LiveTake::status() const
{
  if(!recording)
    return countingIn ? tr("Counting in") : tr("Waiting");
  return tr("Recording %1").arg(elapsed());
}

QString LiveTake::elapsed() const
{
  if(!recording)
    return {};
  const int64_t s = std::max<int64_t>(0, end - start) / flicksPerSecond;
  auto res = QStringLiteral("%1:%2").arg(s / 60).arg(s % 60, 2, 10, QChar('0'));
  if(const auto turn = pass(); turn > 0)
    res += QStringLiteral(" x%1").arg(turn);
  return res;
}

void LiveTake::paintContent(
    QPainter& p, const QRectF& r, int64_t from, int64_t to) const
{
  if(to <= from || r.width() < 2 || r.height() < 2)
    return;
  const double span = double(to - from);
  const auto xOf = [&](int64_t d) { return r.left() + (d - from) / span * r.width(); };
  p.save();
  p.setClipRect(r);
  switch(kind)
  {
    case Audio:
    {
      if(peaks.empty())
        break;
      p.setPen(QPen{recordedColor(), 1.});
      const double mid = r.center().y();
      const double half = r.height() / 2. - 1.;
      const int x0 = int(std::max(r.left(), xOf(start)));
      const int x1 = int(std::min(r.right(), xOf(end)));
      for(int x = x0; x < x1; x++)
      {
        const double d0 = from + (x - r.left()) / r.width() * span;
        const double d1 = from + (x + 1 - r.left()) / r.width() * span;
        int64_t i0 = int64_t((d0 - start) / peakPeriod);
        int64_t i1 = int64_t((d1 - start) / peakPeriod);
        i0 = std::clamp<int64_t>(i0, 0, int64_t(peaks.size()) - 1);
        i1 = std::clamp<int64_t>(i1, i0 + 1, int64_t(peaks.size()));
        float m = 0.f;
        for(int64_t i = i0; i < i1; i++)
          m = std::max(m, peaks[i]);
        const double h = std::max(0.5, std::min(1.f, m) * half);
        p.drawLine(QPointF(x + 0.5, mid - h), QPointF(x + 0.5, mid + h));
      }
      break;
    }
    case Midi:
    {
      if(notes.empty())
        break;
      int lo = 127, hi = 0;
      for(auto& n : notes)
      {
        lo = std::min<int>(lo, n.pitch);
        hi = std::max<int>(hi, n.pitch);
      }
      // At least an octave, so few notes do not fill the height
      if(hi - lo < 12)
      {
        lo = std::max(0, (lo + hi) / 2 - 6);
        hi = lo + 12;
      }
      const double row = r.height() / double(hi - lo + 1);
      p.setPen(Qt::NoPen);
      for(auto& n : notes)
      {
        const int64_t e = n.end < 0 ? end : n.end;
        const double x0 = xOf(n.start);
        const double x1 = std::max(x0 + 2., xOf(e));
        const double y = r.bottom() - (n.pitch - lo + 1) * row;
        p.setBrush(QColor::fromHsv(5, 40 + n.velocity, 255));
        p.drawRect(QRectF{x0, y, x1 - x0, std::max(1.5, row - 1.)});
      }
      break;
    }
    case Values:
    {
      if(values.empty() || !(highest >= lowest))
        break;
      double lo = lowest, hi = highest;
      if(range)
        std::tie(lo, hi) = *range;
      if(hi - lo < 1e-9)
      {
        lo -= 0.5;
        hi += 0.5;
      }
      // At a curve's scale: as the curve maps its values, over the whole rect
      const double margin = range ? 0. : 2.;
      const auto yOf = [&](double v) {
        return r.bottom() - margin
               - (v - lo) / (hi - lo) * (r.height() - 2. * margin);
      };
      // One line a pixel column of the device, wherever the part drawn
      // starts: the value held into the column and those that came in it.
      // A take costs as much to draw after an hour as after a second, drawn
      // whole or in parts alike.
      double device = std::abs(p.deviceTransform().m11());
      if(!(device > 0.))
        device = 1.;
      const auto cols = score::pixelColumns(r.left(), r.right(), device);
      if(cols.count <= 0)
        break;
      const auto dateAt = [&](double x) { return from + (x - r.left()) / r.width() * span; };
      // Drawn on the GUI thread only: kept from one paint to the next
      static std::vector<QLineF> lines;
      lines.reserve(std::size_t(cols.count));
      for(std::size_t c = 0; c < values.size(); c++)
      {
        const auto& s = values[c];
        const std::size_t n = s.dates.size();
        if(n == 0)
          continue;
        const auto x = [&](std::size_t i) { return double(s.dates[i]); };
        lines.clear();
        std::size_t i = score::detail::seek(x, n, 0, dateAt(cols.first));
        for(int k = 0; k < cols.count; k++)
        {
          const double left = cols.first + k * cols.width;
          const double d0 = dateAt(left), d1 = dateAt(left + cols.width);
          // Past where the take is: the last value holds up to there only
          if(d0 >= double(end))
            break;
          const std::size_t j = score::detail::seek(x, n, i, d1);
          double vlo = std::numeric_limits<double>::max();
          double vhi = std::numeric_limits<double>::lowest();
          if(i > 0)
            vlo = vhi = s.value(i - 1);
          if(j > i)
          {
            const auto [a, b] = s.range(i, j);
            vlo = std::min(vlo, a);
            vhi = std::max(vhi, b);
          }
          i = j;
          if(vlo > vhi)
            continue;
          const double px = left + cols.width / 2.;
          const double ya = yOf(vhi), yb = yOf(vlo);
          // A pixel at least: a column of one value is a line of no length,
          // which is not drawn
          lines.push_back(
              yb - ya < 1. ? QLineF{px, ya - 0.5, px, ya + 0.5} : QLineF{px, ya, px, yb});
        }
        const QColor color
            = c == 0 ? recordedColor() : QColor::fromHsv((20 + int(c) * 67) % 360, 110, 255);
        // Thin cosmetic lines: the raster engine draws them directly
        QPen pen{color, 0.};
        pen.setCosmetic(true);
        p.setPen(pen);
        p.drawLines(lines.data(), int(lines.size()));
      }
      break;
    }
    case Video:
    {
      // Film frames, one a second
      p.setPen(QPen{recordedColor(160), 1.});
      p.setBrush(Qt::NoBrush);
      for(int64_t d = start; d < end; d += flicksPerSecond)
      {
        const double x0 = xOf(d) + 1.;
        const double x1 = std::min(xOf(std::min(end, d + flicksPerSecond)) - 1., r.right());
        if(x1 > x0 + 2.)
          p.drawRect(QRectF{x0, r.top() + 3., x1 - x0, r.height() - 6.});
      }
      break;
    }
  }
  p.restore();
}

RecordArm& RecordArm::instance()
{
  static RecordArm a;
  return a;
}

bool RecordArm::armed(const Port& p) const noexcept
{
  for(const auto& a : m_armed)
    if(a == &p)
      return true;
  return false;
}

void RecordArm::setArmed(const Port& p, bool b)
{
  std::erase_if(m_armed, [](const auto& a) { return !a; });
  if(b == armed(p))
    return;
  if(b)
  {
    m_armed.emplace_back(&p);
    // Deleted while armed: said with no port, as it is no more
    connect(&p, &QObject::destroyed, this, [this] {
      std::erase_if(m_armed, [](const auto& a) { return !a; });
      armedChanged(nullptr, false);
    }, Qt::QueuedConnection);
  }
  else
    std::erase_if(m_armed, [&](const auto& a) { return a == &p; });
  armedChanged(&p, b);
}

bool RecordArm::armed(const ProcessModel& p) const noexcept
{
  for(const auto& a : m_armed)
    if(a && parentProcess(a.data()) == &p)
      return true;
  return false;
}

void RecordArm::setArmed(const ProcessModel& p, bool b)
{
  if(b)
  {
    if(armed(p))
      return;
    if(auto* out = mainOutput(p))
      setArmed(*out, true);
    return;
  }
  std::vector<const Port*> ports;
  for(const auto& a : m_armed)
    if(a && parentProcess(a.data()) == &p)
      ports.push_back(a.data());
  for(auto* port : ports)
    setArmed(*port, false);
}

std::vector<const Port*> RecordArm::armedIn(const QObject& document) const
{
  std::vector<const Port*> r;
  for(const auto& a : m_armed)
    if(a && score::IDocument::documentFromObject(*a) == &document)
      r.push_back(a.data());
  return r;
}

void RecordArm::setHost(const ProcessModel& p, bool b)
{
  std::erase_if(m_hosts, [&](const auto& host) { return !host || host == &p; });
  if(b)
  {
    m_hosts.emplace_back(&p);
    connect(
        &p, &QObject::destroyed, this, &RecordArm::hostsChanged,
        Qt::ConnectionType(Qt::QueuedConnection | Qt::UniqueConnection));
  }
  hostsChanged();
}

std::vector<const ProcessModel*> RecordArm::hostsIn(const QObject& document) const
{
  std::vector<const ProcessModel*> res;
  for(const auto& host : m_hosts)
    if(host && score::IDocument::documentFromObject(*host) == &document)
      res.push_back(host.data());
  return res;
}

bool RecordArm::canArm(const Port& p) noexcept
{
  return p.type() == PortType::Audio || p.type() == PortType::Midi;
}

bool RecordArm::canArm(const ProcessModel& p) noexcept
{
  return mainOutput(p) != nullptr;
}

const Port* RecordArm::mainOutput(const ProcessModel& p) noexcept
{
  for(auto t : {PortType::Audio, PortType::Midi})
    for(auto* out : p.outlets())
      if(out->type() == t)
        return out;
  return nullptr;
}

LiveTakes& LiveTakes::instance()
{
  static LiveTakes t;
  return t;
}

void LiveTakes::add(LiveTake* t)
{
  m_takes.push_back(t);
  added(t);
}

void LiveTakes::remove(LiveTake* t)
{
  auto it = std::find(m_takes.begin(), m_takes.end(), t);
  if(it == m_takes.end())
    return;
  m_takes.erase(it);
  removed(t);
}

namespace
{
constexpr double sign_width = 18.;
constexpr double title_margin = 3.;
}

LiveTakeTitle::LiveTakeTitle(const LiveTake& take, const QFont& font, double width)
    : status{take.status()}
{
  auto bold = font;
  bold.setBold(true);
  const QFontMetrics names{bold}, times{font};
  const auto widthOf = [&](const QString& text) {
    return times.horizontalAdvance(text) + 2. * title_margin;
  };
  statusWidth = widthOf(status);
  if(statusWidth + sign_width > width && take.recording)
  {
    status = take.elapsed();
    statusWidth = widthOf(status);
  }
  sign = statusWidth + sign_width <= width;
  if(statusWidth > width)
  {
    status = times.elidedText(
        status, Qt::ElideRight, int(std::max(0., width - 2. * title_margin)));
    statusWidth = width;
  }
  if(const double room = width - sign_width - statusWidth; room > 0.)
  {
    name = names.elidedText(take.name, Qt::ElideMiddle, int(room));
    // Not the dots alone
    if(name.size() < std::min<qsizetype>(3, take.name.size()))
      name.clear();
  }
}

namespace
{
void paintHeader(QPainter& p, const LiveTake& t, const QRectF& r)
{
  QFont f = p.font();
  f.setPointSizeF(8.5);
  f.setBold(false);
  const LiveTakeTitle title{t, f, r.width()};
  p.setPen(Qt::NoPen);
  p.setBrush(recordRed());
  const double d = std::min(9., r.height() - 6.);
  if(t.recording && title.sign)
    p.drawEllipse(QRectF{r.left() + 5., r.center().y() - d / 2., d, d});
  f.setBold(true);
  p.setFont(f);
  p.setPen(score::inkOn(QApplication::palette(), takeFill(255, 0.15)));
  p.drawText(
      QRectF{
          r.left() + sign_width, r.top(), r.width() - sign_width - title.statusWidth,
          r.height()},
      Qt::AlignVCenter | Qt::AlignLeft, title.name);
  f.setBold(false);
  p.setFont(f);
  p.drawText(
      QRectF{
          r.right() - title.statusWidth, r.top(), title.statusWidth - title_margin,
          r.height()},
      Qt::AlignVCenter | Qt::AlignRight, title.status);
}
}

LiveTakeNode::LiveTakeNode(LiveTake& take, QGraphicsItem* parent)
    : QGraphicsObject{parent}
    , m_take{&take}
{
  setZValue(10.);
  setAcceptedMouseButtons(Qt::NoButton);
  connect(&take, &LiveTake::changed, this, [this] { update(); });
}

QRectF LiveTakeNode::boundingRect() const
{
  return {0., 0., width, height};
}

void LiveTakeNode::paint(QPainter* p, const QStyleOptionGraphicsItem*, QWidget*)
{
  if(!m_take)
    return;
  auto& t = *m_take;
  p->setRenderHint(QPainter::Antialiasing, true);
  const QRectF r = boundingRect().adjusted(0.5, 0.5, -0.5, -0.5);
  p->setPen(QPen{recordRed(), 1.5, Qt::DashLine});
  p->setBrush(takeFill(230, 0.1));
  p->drawRoundedRect(r, 3., 3.);
  paintHeader(*p, t, QRectF{r.left(), r.top(), r.width(), 20.});
  p->setRenderHint(QPainter::Antialiasing, false);
  const QRectF content = r.adjusted(4., 22., -4., -4.);
  if(const auto turn = t.pass(); turn > 0)
  {
    // As long as the loop it will be: what records goes over the pass before it
    const int64_t from = t.start + (turn - 1) * t.passLength;
    const double head
        = content.left() + content.width() * double(t.end - from) / double(t.passLength);
    const QRectF now{content.topLeft(), QPointF{head, content.bottom()}};
    t.paintContent(*p, now, from, t.end);
    if(turn > 1)
    {
      p->setOpacity(0.4);
      t.paintContent(
          *p, QRectF{QPointF{head, content.top()}, content.bottomRight()},
          t.end - t.passLength, from);
      p->setOpacity(1.);
    }
    return;
  }
  // Its length if it is known, else all of it, at least a few seconds wide
  const int64_t to = t.length > 0 ? t.start + t.length
                                  : std::max(t.end, t.start + 4 * flicksPerSecond);
  t.paintContent(*p, content, t.start, to);
}

LiveTakeSpan::LiveTakeSpan(LiveTake& take, QGraphicsItem* parent)
    : QGraphicsObject{parent}
    , m_take{&take}
{
  setZValue(10.);
  setAcceptedMouseButtons(Qt::NoButton);
  // The part to redraw, in paint()
  setFlag(ItemUsesExtendedStyleOption, true);
  // Drawn once into a pixmap and shown from it: the views of a box redraw
  // all of it at their refresh rate while playing, the take only changes
  // where it grew
  setCacheMode(QGraphicsItem::DeviceCoordinateCache);
  connect(&take, &LiveTake::changed, this, [this] { layout(); });
  layout();
}

void LiveTakeSpan::setGeometry(double zoom, double top, double height)
{
  zoom = zoom > 0. ? zoom : 1.;
  height = std::max(24., height);
  if(zoom == m_zoom && top == m_top && height == m_height)
    return;
  m_zoom = zoom;
  m_top = top;
  m_height = height;
  layout();
}

void LiveTakeSpan::setOverlay(bool b)
{
  if(b != m_overlay)
  {
    m_overlay = b;
    update();
  }
}

void LiveTakeSpan::layout()
{
  QRectF r;
  if(m_take)
  {
    const auto& t = *m_take;
    // A known length: all of it, from where it will be
    const bool known = t.recording && t.length > 0;
    const int64_t from = known && t.turned ? t.loopOrigin : t.start;
    const int64_t to = known ? from + t.length : t.end;
    const double x0 = from / m_zoom;
    const double x1 = std::max(x0 + 60., to / m_zoom);
    r = QRectF{x0, m_top, x1 - x0, m_height};
  }
  const QRectF before = m_rect;
  m_rect = r;
  {
    // The bounds grow by steps, not with each value
    constexpr double step = 512.;
    QRectF bounds = r;
    if(!r.isEmpty())
      bounds.setWidth(std::ceil(r.width() / step) * step);
    // A header wider than a short take
    bounds.setWidth(std::max(bounds.width(), 360.));
    if(bounds != m_bounds)
    {
      prepareGeometryChange();
      m_bounds = bounds;
    }
  }
  if(!m_take)
  {
    update();
    return;
  }
  const auto& t = *m_take;
  const QString status = t.status();
  // Values that only came after those drawn, at the same scale, in a take
  // that only grew to the right: what changed is from the first of them
  // At the same scale (time and values) from the same origin: the values
  // drawn are where they were
  const bool sameScale = m_drawnZoom == m_zoom && t.range == m_range
                         && (t.range || (t.lowest == m_lowest && t.highest == m_highest));
  const bool grew = t.kind == LiveTake::Values && !before.isEmpty() && sameScale
                    && before.left() == r.left() && before.top() == r.top()
                    && before.height() == r.height() && r.right() >= before.right()
                    && !(t.recording && t.length > 0) && t.recording == m_recording;
  if(grew)
  {
    double from = before.right();
    if(t.changedFrom != std::numeric_limits<int64_t>::max())
      from = std::min(from, t.changedFrom / m_zoom);
    // A few pixels before: the last value held up to there is drawn again
    from = std::max(r.left(), from - 4.);
    update(QRectF{from, r.top(), r.right() - from + 1., r.height()});
    // The header follows the right of the take, its status right-aligned in
    // it: all of it, where it was and where it is
    if(status != m_status || r.width() != before.width())
      update(QRectF{r.left(), r.top(), std::max(r.width(), 160.) + 200., 20.});
  }
  else
  {
    update();
  }
  m_status = status;
  m_lowest = t.lowest;
  m_highest = t.highest;
  m_range = t.range;
  m_drawnZoom = m_zoom;
  m_recording = t.recording;
}

QRectF LiveTakeSpan::boundingRect() const
{
  return m_bounds;
}

void LiveTakeSpan::paint(QPainter* p, const QStyleOptionGraphicsItem* opt, QWidget*)
{
  if(!m_take || m_rect.isEmpty())
    return;
  auto& t = *m_take;
  const QRectF r = m_rect.adjusted(0.5, 0.5, -0.5, -0.5);
  // Over a curve it replaces: what it replaces is dimmed, the values drawn
  // at the curve's own scale
  const bool aligned = m_overlay && t.range;
  // Cosmetic: dashed along the part redrawn only, not around the whole take
  QPen border{recordRed(), 1., Qt::DashLine};
  border.setCosmetic(true);
  p->setPen(border);
  p->setBrush(
      aligned     ? takeFill(190, 0.)
      : m_overlay ? takeFill(90, 0.15)
                  : takeFill(200, 0.15));
  p->drawRect(r);
  // At the box's scale: what the take will be once placed
  const QRectF content
      = aligned ? m_rect : r.adjusted(1., 19., -1., -2.);
  p->save();
  p->setClipRect(m_rect);
  if(t.recording && t.length > 0 && t.turned)
  {
    // Turned: each loop's worth of what was recorded, where it will play
    const int64_t L = t.length;
    const auto cycle = [&](int64_t d) {
      const int64_t x = d - t.loopOrigin;
      return (x >= 0 ? x : x - L + 1) / L;
    };
    for(int64_t k = cycle(t.start); k <= cycle(std::max(t.start, t.end - 1)); k++)
    {
      const int64_t from = t.loopOrigin + k * L;
      t.paintContent(*p, content, from, from + L);
    }
  }
  else
  {
    // What is shown of it: the columns of the part redrawn
    QRectF shown = content;
    if(opt && !opt->exposedRect.isEmpty())
      shown = content.intersected(opt->exposedRect.adjusted(-1., 0., 1., 0.));
    if(!shown.isEmpty())
    {
      shown.setTop(content.top());
      shown.setBottom(content.bottom());
      const auto at = [&](double x) {
        return t.start + int64_t((x - content.left()) * m_zoom);
      };
      t.paintContent(*p, shown, at(shown.left()), at(shown.right()));
    }
  }
  p->restore();
  p->setRenderHint(QPainter::Antialiasing, true);
  paintHeader(*p, t, QRectF{r.left(), r.top(), r.width(), std::min(18., r.height())});
  p->setRenderHint(QPainter::Antialiasing, false);
}
}
