#include "Editor.hpp"

#include <State/ValueClipboard.hpp>

#include <score/document/DocumentContext.hpp>
#include <score/model/Skin.hpp>
#include <score/tools/Bind.hpp>
#include <score/tools/ThreadPool.hpp>

#include <ossia-qt/invoke.hpp>
#include <ossia/math/safe_math.hpp>

#include <Process/Monitoring/Paint.hpp>

#include <QApplication>
#include <QButtonGroup>
#include <QComboBox>
#include <QDateTime>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QHelpEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTableView>
#include <QTimeZone>
#include <QToolButton>
#include <QToolTip>
#include <QVBoxLayout>
#include <QWidgetAction>

#include <Dataset/Commands/Commands.hpp>
#include <Dataset/Units.hpp>
#include <Dataset/DataView.hpp>
#include <Dataset/Model.hpp>
#include <Dataset/Segmented.hpp>
#include <Dataset/TableEdit.hpp>

#include <algorithm>
#include <cmath>

namespace Dataset
{
namespace
{
QString unitSuffix(TimeUnit u, bool hasTime)
{
  if(!hasTime)
    return QStringLiteral("s");
  switch(u)
  {
    case TimeUnit::Seconds:
      return QStringLiteral("s");
    case TimeUnit::Milliseconds:
      return QStringLiteral("ms");
    case TimeUnit::Microseconds:
      return QStringLiteral("µs");
    case TimeUnit::Nanoseconds:
      return QStringLiteral("ns");
    case TimeUnit::SampleIndex:
      return QObject::tr("sample");
    default:
      return QStringLiteral("UTC");
  }
}

QString typeText(const ColumnInfo& c)
{
  switch(c.storage)
  {
    case Storage::Numeric:
      switch(c.type)
      {
        case ossia::val_type::INT:
          return QObject::tr("int");
        case ossia::val_type::BOOL:
          return QObject::tr("bool");
        case ossia::val_type::VEC2F:
          return QObject::tr("vec2");
        case ossia::val_type::VEC3F:
          return QObject::tr("vec3");
        case ossia::val_type::VEC4F:
          return QObject::tr("vec4");
        case ossia::val_type::LIST:
          return QObject::tr("list of %1").arg(c.width);
        default:
          return QObject::tr("float");
      }
    case Storage::Ragged:
      return QObject::tr("lists");
    case Storage::Generic:
      switch(c.type)
      {
        case ossia::val_type::STRING:
          return QObject::tr("text");
        case ossia::val_type::MAP:
          return QObject::tr("maps");
        default:
          return QObject::tr("values");
      }
  }
  return {};
}

QString tierText(Storage s)
{
  switch(s)
  {
    case Storage::Numeric:
      return QObject::tr("numeric");
    case Storage::Ragged:
      return QObject::tr("ragged");
    case Storage::Generic:
      return QObject::tr("generic");
  }
  return {};
}

QString number(double v)
{
  return QString::number(v, 'g', 6);
}
}

QString timeText(const Table& t, int64_t row, TimeUnit unit)
{
  if(row < 0 || row >= t.rows)
    return {};
  if(t.time.empty())
  {
    const double rate = (t.rate > 0. && ossia::safe_isfinite(t.rate)) ? t.rate : 1.;
    return QString::number(double(row) / rate, 'g', 12);
  }

  const int64_t ns = t.time[row];
  switch(unit)
  {
    case TimeUnit::Seconds:
      return QString::number(double(ns) * 1e-9, 'g', 15);
    case TimeUnit::Milliseconds:
      return QString::number(double(ns) * 1e-6, 'g', 15);
    case TimeUnit::Microseconds:
      return QString::number(double(ns) * 1e-3, 'g', 15);
    case TimeUnit::Nanoseconds:
      return QString::number(ns);
    case TimeUnit::SampleIndex: {
      // The index the file wrote, as read at the table's rate
      const double rate = (t.rate > 0. && ossia::safe_isfinite(t.rate)) ? t.rate : 1.;
      return QString::number(std::llround(double(ns) * rate * 1e-9));
    }
    default:
      break;
  }

  // A date, to the precision of the unit
  int64_t ms = ns / 1'000'000;
  int64_t sub = ns % 1'000'000;
  if(sub < 0)
  {
    sub += 1'000'000;
    ms--;
  }
  QString s = QDateTime::fromMSecsSinceEpoch(ms, QTimeZone::utc())
                  .toString(QStringLiteral("yyyy-MM-ddTHH:mm:ss.zzz"));
  if(unit == TimeUnit::EpochMicroseconds)
    s += QStringLiteral("%1").arg(sub / 1000, 3, 10, QLatin1Char('0'));
  else if(unit == TimeUnit::EpochNanoseconds || (unit == TimeUnit::Iso8601 && sub != 0))
    s += QStringLiteral("%1").arg(sub, 6, 10, QLatin1Char('0'));
  return s + QLatin1Char('Z');
}

TableModel::TableModel(QObject* parent)
    : QAbstractTableModel{parent}
{
}

TableModel::~TableModel()
{
  retire();
}

void TableModel::retire()
{
  m_pending.clear();
  m_wanted.clear();
  m_current->store(++m_generation, std::memory_order_relaxed);
}

const Table* TableModel::shown() const noexcept
{
  if(m_stream)
    return &m_stream->schema;
  return m_table.get();
}

void TableModel::setStream(StreamPtr s, TimeUnit unit)
{
  beginResetModel();
  m_table.reset();
  m_stream = std::move(s);
  m_unit = unit;
  m_rows.reset();
  m_pages.clear();
  retire();
  endResetModel();
}

const TableModel::Page* TableModel::page(int64_t row) const
{
  const int64_t index = row / pageRows;
  for(std::size_t i = 0; i < m_pages.size(); i++)
  {
    if(m_pages[i].index == index)
    {
      // The most recent last
      if(i + 1 != m_pages.size())
        std::rotate(m_pages.begin() + i, m_pages.begin() + i + 1, m_pages.end());
      return &m_pages.back();
    }
  }
  if(std::find(m_pending.begin(), m_pending.end(), index) != m_pending.end())
    return nullptr;
  // The last asked is read first: what is shown now
  std::erase(m_wanted, index);
  m_wanted.push_back(index);
  if(m_wanted.size() > maxPages)
    m_wanted.erase(m_wanted.begin());
  readPages();
  return nullptr;
}

void TableModel::readPages() const
{
  struct Job
  {
    QPointer<TableModel> self;
    StreamPtr stream;
    std::shared_ptr<const std::atomic<uint64_t>> current;
    uint64_t generation{};
    int64_t index{};
  };
  while(m_pending.size() < maxReads && !m_wanted.empty())
  {
    const int64_t index = m_wanted.back();
    m_wanted.pop_back();
    m_pending.push_back(index);
    auto job = std::make_shared<Job>(
        Job{const_cast<TableModel*>(this), m_stream, m_current, m_generation, index});
    score::TaskPool::instance().post([job] {
      std::shared_ptr<Table> rows;
      // Not read for a stream that is no longer shown
      if(job->current->load(std::memory_order_relaxed) == job->generation)
      {
        const int64_t first = job->index * pageRows;
        const int64_t count = std::min(pageRows, job->stream->schema.rows - first);
        rows = std::make_shared<Table>();
        QString error;
        try
        {
          if(count <= 0 || !job->stream->source->read(first, count, *rows, error))
            rows.reset();
        }
        catch(...)
        {
          rows.reset();
        }
      }
      // Always answered: the page is no longer being read
      ossia::qt::run_async(qApp, [job, rows = std::move(rows)]() mutable {
        if(auto* self = job->self.data())
          self->received(job->generation, job->index, std::move(rows));
      });
    });
  }
}

void TableModel::received(
    uint64_t generation, int64_t index, std::shared_ptr<const Table> rows)
{
  if(generation != m_generation)
    return;
  std::erase(m_pending, index);
  readPages();
  if(!rows)
    return;
  if(m_pages.size() >= maxPages)
    m_pages.erase(m_pages.begin());
  m_pages.push_back({index, std::move(rows)});

  const int64_t first = index * pageRows;
  const int64_t last = std::min(first + pageRows, m_stream->schema.rows) - 1;
  if(!m_rows && last >= first)
    dataChanged(this->index(int(first), 1), this->index(int(last), columnCount() - 1));
  else if(m_rows)
    dataChanged(this->index(0, 1), this->index(rowCount() - 1, columnCount() - 1));
}

void TableModel::setTable(TablePtr t, TimeUnit unit)
{
  if(m_stream)
  {
    beginResetModel();
    m_stream.reset();
    m_pages.clear();
    retire();
    m_table = std::move(t);
    m_unit = unit;
    m_rows.reset();
    endResetModel();
    return;
  }
  const bool sameShape = m_table && t && m_table->rows == t->rows
                         && m_table->columns.size() == t->columns.size()
                         && m_table->time.empty() == t->time.empty();
  if(sameShape && unit == m_unit)
  {
    m_table = std::move(t);
    const int rows = rowCount();
    if(rows > 0)
      dataChanged(index(0, 0), index(rows - 1, columnCount() - 1));
    headerDataChanged(Qt::Horizontal, 0, columnCount() - 1);
    return;
  }

  beginResetModel();
  m_table = std::move(t);
  m_unit = unit;
  // Indices of another table
  if(!sameShape)
    m_rows.reset();
  endResetModel();
}

void TableModel::setRows(RowList rows)
{
  beginResetModel();
  m_rows = std::move(rows);
  endResetModel();
}

int64_t TableModel::tableRow(int row) const noexcept
{
  if(m_rows)
    return (row >= 0 && row < std::ssize(*m_rows)) ? (*m_rows)[row] : -1;
  return row;
}

int TableModel::rowCount(const QModelIndex& parent) const
{
  const Table* t = shown();
  if(parent.isValid() || !t)
    return 0;
  const int64_t n = m_rows ? std::ssize(*m_rows) : t->rows;
  return int(std::min<int64_t>(n, std::numeric_limits<int>::max()));
}

int TableModel::columnCount(const QModelIndex& parent) const
{
  const Table* t = shown();
  if(parent.isValid() || !t)
    return 0;
  return 1 + int(t->columns.size());
}

QVariant TableModel::data(const QModelIndex& index, int role) const
{
  const Table* t = shown();
  if(!t || !index.isValid())
    return {};
  const int64_t row = tableRow(index.row());
  if(row < 0 || row >= t->rows)
    return {};
  const int col = index.column() - 1;

  if(m_stream)
  {
    switch(role)
    {
      case Qt::DisplayRole:
      case Qt::EditRole: {
        if(col < 0)
          return timeText(*t, row, m_unit);
        const Page* p = page(row);
        if(!p)
          return QStringLiteral("...");
        return QString::fromStdString(
            detail::cellText(*p->rows, col, row - p->index * pageRows));
      }
      case Qt::TextAlignmentRole:
        if(col < 0 || t->columns[col].storage != Storage::Generic)
          return QVariant::fromValue(Qt::AlignRight | Qt::AlignVCenter);
        return QVariant::fromValue(Qt::AlignLeft | Qt::AlignVCenter);
      default:
        return {};
    }
  }

  switch(role)
  {
    case Qt::DisplayRole:
      if(col < 0)
        return timeText(*m_table, row, m_unit);
      return QString::fromStdString(detail::cellText(*m_table, col, row));
    case Qt::EditRole:
      if(col < 0)
        return timeText(*m_table, row, m_unit);
      if(m_table->columns[col].storage == Storage::Generic)
      {
        const auto& v = m_table->any(col, row);
        return v.valid() ? State::valueClipboardText(v) : QString{};
      }
      return QString::fromStdString(detail::cellText(*m_table, col, row));
    case Qt::TextAlignmentRole:
      if(col < 0 || m_table->columns[col].storage != Storage::Generic)
        return QVariant::fromValue(Qt::AlignRight | Qt::AlignVCenter);
      return QVariant::fromValue(Qt::AlignLeft | Qt::AlignVCenter);
    default:
      return {};
  }
}

QVariant TableModel::headerData(int section, Qt::Orientation o, int role) const
{
  const Table* t = shown();
  if(role != Qt::DisplayRole || !t)
    return {};
  if(o == Qt::Vertical)
    return QString::number(tableRow(section));
  if(section == 0)
    return QObject::tr("time (%1)").arg(unitSuffix(m_unit, !t->time.empty()));
  const int col = section - 1;
  if(col < 0 || col >= std::ssize(t->columns))
    return {};
  const auto& c = t->columns[col];
  QString name = QString::fromStdString(c.name);
  if(!c.unit.empty())
    name += QStringLiteral(" (%1)").arg(unitLabel(c.unit));
  return name;
}

Qt::ItemFlags TableModel::flags(const QModelIndex& index) const
{
  auto f = QAbstractTableModel::flags(index);
  if(index.isValid() && index.column() > 0 && onEdit && !m_stream)
    f |= Qt::ItemIsEditable;
  return f;
}

bool TableModel::setData(const QModelIndex& index, const QVariant& value, int role)
{
  if(role != Qt::EditRole || !index.isValid() || index.column() == 0 || !onEdit)
    return false;
  const int64_t row = tableRow(index.row());
  if(row < 0)
    return false;
  return onEdit(row, index.column() - 1, value.toString());
}

/**
 * @brief The DataView over the whole table, as the layer draws it; a drag
 * chooses the rows played, the others are dimmed, a click picks a column.
 */
class DataViewWidget final : public QWidget
{
public:
  explicit DataViewWidget(QWidget* parent)
      : QWidget{parent}
  {
    setMinimumHeight(120);
    setMouseTracking(true);
  }

  void rebuild(const DataView::Source& src)
  {
    m_view.build(src);
    update();
  }
  void setRange(RowRange r)
  {
    m_range = r;
    update();
  }
  void setReading(ViewMode mode, bool delta, DataView::Emit em)
  {
    m_options.mode = mode;
    m_options.delta = delta;
    m_emit = em;
    update();
  }
  void setPlayhead(DataView::Playhead ph, double ns)
  {
    if(ns == m_playheadNs && ph.row == m_playhead.row && ph.lastRow == m_playhead.lastRow
       && ph.groupFirst == m_playhead.groupFirst && ph.groupLast == m_playhead.groupLast)
      return;
    m_playhead = ph;
    m_playheadNs = ns;
    update();
  }

  const DataView& view() const noexcept { return m_view; }
  DataView::Layout currentLayout() const { return m_view.layout(rect(), m_options); }
  DataView::TimeMap timeMap() const noexcept
  {
    const int64_t data = m_view.dataNs();
    return {data > 0 ? double(width()) / double(data) : 0., 0.};
  }

  //! The rows between two points of the view; none when no row is there.
  std::optional<RowRange> rowsBetween(double x0, double x1) const
  {
    const double a = timeMap().pxPerNs;
    if(!m_view.hasRows() || !(a > 0.))
      return std::nullopt;
    const Rows rows = m_view.rows();
    const auto& span = m_view.span();
    const double ns0 = std::min(x0, x1) / a, ns1 = std::max(x0, x1) / a;
    const int64_t first = Playback::lowerBound(rows, span, ns0);
    const int64_t last = Playback::upperBound(rows, span, ns1) - 1;
    if(last < first)
      return std::nullopt;
    return RowRange{first, last};
  }

  //! The column of the table drawn at `pos`; -1 for none.
  int columnAt(QPointF pos) const
  {
    const auto l = currentLayout();
    if(l.shown == ViewMode::Rows)
    {
      for(const auto& c : l.columns)
        if(pos.x() >= c.rect.left() && pos.x() < c.rect.right())
          return m_view.column(c.lane);
      return -1;
    }
    for(std::size_t i = 0; i < l.lanes.size(); i++)
      if(l.lanes[i].rect.contains(pos))
        return m_view.column(i);
    return -1;
  }

  std::function<void(RowRange)> onSelect;
  std::function<void(int)> onPick;
  //! Its size changed: Curves may have become Strip
  std::function<void()> onResize;

private:
  void resizeEvent(QResizeEvent* e) override
  {
    QWidget::resizeEvent(e);
    if(onResize)
      onResize();
  }

  //! A cell of Strip every round number of seconds, at least 56 px wide
  void grid(std::vector<double>& out) const
  {
    out.clear();
    const double a = timeMap().pxPerNs;
    if(!(a > 0.))
      return;
    const double raw = 56. / (a * 1e9);
    const double mag = std::pow(10., std::floor(std::log10(raw)));
    double step = mag;
    for(double m : {1., 2., 5., 10.})
      if((step = m * mag) >= raw)
        break;
    const double px = step * 1e9 * a;
    out.reserve(std::size_t(width() / px) + 3);
    for(double x = -px; x <= width() + px; x += px)
      out.push_back(x);
  }

  double xOfRow(int64_t row) const noexcept
  {
    return double(Playback::rowTime(m_view.rows(), m_view.span(), row)) * timeMap().pxPerNs;
  }

  bool event(QEvent* e) override
  {
    if(e->type() == QEvent::ToolTip)
    {
      auto* he = static_cast<QHelpEvent*>(e);
      std::vector<double> g;
      grid(g);
      const QString s = m_view.describe(
          he->pos(), rect(), m_options, timeMap(), m_emit, g, m_playhead);
      if(s.isEmpty())
        QToolTip::hideText();
      else
        QToolTip::showText(he->globalPos(), s, this);
      return true;
    }
    return QWidget::event(e);
  }

  void paintEvent(QPaintEvent* e) override
  {
    const auto& skin = score::Skin::instance();
    QPainter p{this};
    const QRectF r = rect();
    p.fillRect(r, Process::Monitoring::background());
    grid(m_grid);
    m_view.paint(p, r, e->rect(), m_options, timeMap(), m_emit, m_grid, m_playhead);

    const Rows rows = m_view.rows();
    if(!m_view.hasRows() || rows.rows <= 0 || !(timeMap().pxPerNs > 0.))
      return;
    const auto l = currentLayout();
    const QRectF body = l.body;

    // Dim what is not played; along time, so not over the rows of Rows
    const auto span = Playback::computeSpan(rows, m_range);
    if(l.shown != ViewMode::Rows && !span.empty()
       && (span.first > 0 || span.last < rows.rows - 1))
    {
      const double x0 = xOfRow(span.first), x1 = xOfRow(span.last);
      QColor dim = skin.Dark.color();
      dim.setAlpha(150);
      p.fillRect(QRectF{body.left(), body.top(), x0 - body.left(), body.height()}, dim);
      p.fillRect(QRectF{x1, body.top(), body.right() - x1, body.height()}, dim);
      p.setPen(skin.Emphasis2.main.pen_cosmetic);
      p.drawLine(QPointF{x0, body.top()}, QPointF{x0, body.bottom()});
      p.drawLine(QPointF{x1, body.top()}, QPointF{x1, body.bottom()});
    }

    // Not under the timeline: its own playhead
    if(l.shown != ViewMode::Rows && m_playheadNs >= 0.)
    {
      const double x = m_playheadNs * timeMap().pxPerNs;
      p.setPen(QPen{skin.Light.main.brush.color(), 1.});
      p.drawLine(QPointF{x, body.top()}, QPointF{x, body.bottom()});
    }

    if(m_dragFrom >= 0.)
    {
      QColor sel = skin.Emphasis2.color();
      sel.setAlpha(60);
      p.fillRect(
          QRectF{std::min(m_dragFrom, m_dragTo), body.top(), std::abs(m_dragTo - m_dragFrom),
                 body.height()},
          sel);
    }
  }

  void mousePressEvent(QMouseEvent* e) override
  {
    if(e->button() != Qt::LeftButton)
      return QWidget::mousePressEvent(e);
    m_pressed = e->position();
    m_dragFrom = m_dragTo = std::clamp(e->position().x(), 0., double(width()));
    update();
  }

  void mouseMoveEvent(QMouseEvent* e) override
  {
    if(m_dragFrom < 0.)
      return QWidget::mouseMoveEvent(e);
    m_dragTo = std::clamp(e->position().x(), 0., double(width()));
    update();
  }

  void mouseReleaseEvent(QMouseEvent* e) override
  {
    if(m_dragFrom < 0. || e->button() != Qt::LeftButton)
      return QWidget::mouseReleaseEvent(e);
    m_dragTo = std::clamp(e->position().x(), 0., double(width()));
    const double from = m_dragFrom, to = m_dragTo;
    m_dragFrom = m_dragTo = -1.;
    update();
    // A click is not a selection: it picks the column under it
    if(std::abs(to - from) < 3.)
    {
      if(const int c = columnAt(m_pressed); c >= 0 && onPick)
        onPick(c);
      return;
    }
    if(currentLayout().shown == ViewMode::Rows)
      return;
    if(auto rows = rowsBetween(from, to); rows && onSelect)
      onSelect(*rows);
  }

  DataView m_view;
  DataView::Options m_options;
  DataView::Emit m_emit;
  DataView::Playhead m_playhead;
  mutable std::vector<double> m_grid;
  RowRange m_range;
  double m_playheadNs{-1.};
  QPointF m_pressed;
  double m_dragFrom{-1.}, m_dragTo{-1.};
};

/**
 * @brief The values of a column: their histogram, then their course over
 * the rows as a sparkline.
 */
class ColumnChart final : public QWidget
{
public:
  explicit ColumnChart(QWidget* parent)
      : QWidget{parent}
  {
    setMinimumHeight(96);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
  }

  QSize sizeHint() const override { return {200, 110}; }

  void clear()
  {
    m_bins.clear();
    m_spark.clear();
    update();
  }

  //! From a sample of `n` values in row order, missing ones NaN.
  template <typename F>
  void build(int64_t n, F&& value, QColor c)
  {
    m_color = c;
    m_bins.assign(24, 0);
    m_spark.assign(n > 0 ? std::size_t(std::min<int64_t>(n, 160)) : 0, {});
    float lo = std::numeric_limits<float>::max(), hi = std::numeric_limits<float>::lowest();
    for(int64_t i = 0; i < n; i++)
    {
      const float v = value(i);
      if(ossia::safe_isfinite(v))
      {
        lo = std::min(lo, v);
        hi = std::max(hi, v);
      }
    }
    if(!(lo <= hi))
    {
      clear();
      return;
    }
    m_lo = lo;
    m_hi = hi;
    const double range = hi > lo ? double(hi) - lo : 1.;
    for(auto& s : m_spark)
      s = {std::numeric_limits<float>::max(), std::numeric_limits<float>::lowest()};
    for(int64_t i = 0; i < n; i++)
    {
      const float v = value(i);
      if(!ossia::safe_isfinite(v))
        continue;
      const int b = std::clamp(int((double(v) - lo) / range * 24.), 0, 23);
      m_bins[b]++;
      auto& s = m_spark[std::size_t(i * std::ssize(m_spark) / n)];
      s.first = std::min(s.first, v);
      s.second = std::max(s.second, v);
    }
    update();
  }

  int binCount() const noexcept { return int(m_bins.size()); }
  int bin(int i) const noexcept { return m_bins[i]; }

private:
  void paintEvent(QPaintEvent*) override
  {
    namespace M = Process::Monitoring;
    QPainter p{this};
    const QRectF r = QRectF{rect()}.adjusted(1., 1., -1., -1.);
    p.fillRect(r, M::background());
    if(m_bins.empty())
    {
      M::drawLabel(p, r, Qt::AlignCenter, tr("No numbers"));
      return;
    }
    const QRectF hist{r.left(), r.top() + 2., r.width(), r.height() * 0.55 - 4.};
    const QRectF spark{r.left(), hist.bottom() + 6., r.width(), r.bottom() - hist.bottom() - 8.};
    const int most = *std::max_element(m_bins.begin(), m_bins.end());
    const double bw = hist.width() / double(m_bins.size());
    QColor fill = m_color;
    fill.setAlpha(170);
    for(std::size_t i = 0; i < m_bins.size(); i++)
    {
      if(m_bins[i] == 0 || most == 0)
        continue;
      const double h = std::max(1., hist.height() * m_bins[i] / most);
      p.fillRect(QRectF{hist.left() + i * bw + 0.5, hist.bottom() - h, bw - 1., h}, fill);
    }
    p.setPen(M::gridColor());
    p.drawLine(spark.topLeft(), spark.topRight());
    const double range = m_hi > m_lo ? double(m_hi) - m_lo : 1.;
    const auto Y = [&](float v) { return spark.bottom() - (double(v) - m_lo) / range * spark.height(); };
    const double sw = spark.width() / double(m_spark.size());
    p.setPen(QPen{m_color, 1.});
    for(std::size_t i = 0; i < m_spark.size(); i++)
    {
      const auto [a, b] = m_spark[i];
      if(!(a <= b))
        continue;
      const double x = spark.left() + (i + 0.5) * sw;
      p.drawLine(QPointF{x, Y(a)}, QPointF{x, std::min(Y(b), Y(a) - 1.)});
    }
  }

  std::vector<int> m_bins;
  std::vector<std::pair<float, float>> m_spark;
  float m_lo{}, m_hi{};
  QColor m_color;
};

namespace
{
QLabel* cardValue(QWidget* parent, const char* name)
{
  auto* l = new QLabel{parent};
  l->setObjectName(QString::fromLatin1(name));
  l->setTextInteractionFlags(Qt::TextSelectableByMouse);
  return l;
}

//! The time of a row in seconds from the start of the file's clock
double rowSeconds(const Table& t, int64_t row)
{
  if(row < 0 || row >= t.rows)
    return 0.;
  if(!t.time.empty())
    return double(t.time[row]) * 1e-9;
  const double rate = (t.rate > 0. && ossia::safe_isfinite(t.rate)) ? t.rate : 1.;
  return double(row) / rate;
}
}

Editor::Editor(ProcessModel& model, const score::DocumentContext& ctx, QWidget* parent)
    : QWidget{parent}
    , m_model{&model}
    , m_ctx{ctx}
    , m_disp{ctx.commandStack}
{
  setWindowTitle(model.prettyName());
  setAttribute(Qt::WA_DeleteOnClose);
  resize(1000, 640);
  // Not the minimum of the wide layout: narrow, the parts are stacked
  setMinimumSize(300, 240);

  model.externalUI = this;
  model.externalUIVisible(true);

  m_confirmEmbed = [this] {
    return QMessageBox::question(
               this, tr("Embed data"),
               tr("Embed a copy in the document to edit it? The file is not changed."))
           == QMessageBox::Yes;
  };

  auto* lay = new QVBoxLayout{this};
  lay->setContentsMargins(4, 4, 4, 4);
  lay->setSpacing(4);

  // Toolbar: the filter, then the controls; on two lines when narrow
  {
    m_bar = new QBoxLayout{QBoxLayout::LeftToRight};
    m_bar->setSpacing(4);
    lay->addLayout(m_bar);
    auto* filterRow = new QHBoxLayout;
    filterRow->setSpacing(4);
    auto* bar = new QHBoxLayout;
    bar->setSpacing(4);
    m_bar->addLayout(filterRow, 1);
    m_bar->addLayout(bar);

    m_filter = new QLineEdit{this};
    m_filter->setObjectName(QStringLiteral("filter"));
    m_filter->setPlaceholderText(tr("Filter (speed > 0.5 and time < 10)"));
    m_filter->setClearButtonEnabled(true);
    m_filter->setToolTip(
        tr("<column> <op> <number>, joined by \"and\". Ops: < <= > >= == !=. "
           "A float of a vector: name.0, name.1... time: the row's time in seconds. "
           "A missing cell matches nothing."));
    filterRow->addWidget(m_filter, 2);
    connect(m_filter, &QLineEdit::editingFinished, this, [this] { applyFilter(); });

    m_status = new QLabel{this};
    m_status->setObjectName(QStringLiteral("status"));
    // A long message does not make the editor wider: it is in its tooltip
    m_status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    filterRow->addWidget(m_status, 1);

    auto* rangeChip = new ChipButton{QString{}, this};
    rangeChip->setCloseMark(true);
    m_rangeChip = rangeChip;
    m_rangeChip->setObjectName(QStringLiteral("rangeChip"));
    m_rangeChip->setToolTip(tr("Click to play all rows"));
    bar->addWidget(m_rangeChip);
    connect(m_rangeChip, &QToolButton::clicked, this, [this] {
      if(m_model && m_model->range() != RowRange{})
        m_disp.submit(new SetRange{*m_model, RowRange{}});
    });

    // The reading of the view: the layer's own, switched by the same command
    auto* modes = new QButtonGroup{this};
    const std::pair<const char*, QString> names[3]{
        {"modeCurves", tr("Curves")}, {"modeStrip", tr("Strip")}, {"modeRows", tr("Rows")}};
    for(int i = 0; i < 3; i++)
    {
      auto* b = new ChipButton{names[i].second, this};
      b->setObjectName(QString::fromLatin1(names[i].first));
      b->setCheckable(true);
      modes->addButton(b, i);
      bar->addWidget(b);
      m_modes[i] = b;
      connect(b, &QToolButton::clicked, this, [this, i] {
        if(m_model && ViewMode(i) != m_model->viewMode())
          m_disp.submit(new SetViewMode{*m_model, ViewMode(i)});
        updateMode();
      });
    }
    m_modes[0]->setToolTip(tr("A lane per column along time"));
    m_modes[1]->setToolTip(tr("The values played at regular times, as cells"));
    m_modes[2]->setToolTip(tr("The rows as a table"));
    m_delta = new ChipButton{QStringLiteral("Δ"), this};
    m_delta->setObjectName(QStringLiteral("delta"));
    m_delta->setCheckable(true);
    m_delta->setToolTip(tr("Show in each cell how it changed since the cell before"));
    bar->addWidget(m_delta);
    connect(m_delta, &QToolButton::clicked, this, [this](bool on) {
      if(m_model && on != m_model->stripDelta())
        m_disp.submit(new SetStripDelta{*m_model, on});
    });

    bar->addSpacing(8);
    auto* columnsButton = new ChipButton{tr("Columns"), this};
    columnsButton->setObjectName(QStringLiteral("columnsButton"));
    columnsButton->setPopupMode(QToolButton::InstantPopup);
    bar->addWidget(columnsButton);
    {
      auto* menu = new QMenu{columnsButton};
      auto* chooser = new QWidget{menu};
      auto* cl = new QVBoxLayout{chooser};
      cl->setContentsMargins(4, 4, 4, 4);
      m_columnSearch = new QLineEdit{chooser};
      m_columnSearch->setObjectName(QStringLiteral("columnSearch"));
      m_columnSearch->setPlaceholderText(tr("Search"));
      m_columnSearch->setClearButtonEnabled(true);
      cl->addWidget(m_columnSearch);
      auto* allNone = new QHBoxLayout;
      auto* all = new ChipButton{tr("All"), chooser};
      all->setObjectName(QStringLiteral("allColumns"));
      auto* none = new ChipButton{tr("None"), chooser};
      none->setObjectName(QStringLiteral("noColumns"));
      none->setToolTip(tr("Uncheck the listed columns"));
      allNone->addWidget(all);
      allNone->addWidget(none);
      allNone->addStretch(1);
      cl->addLayout(allNone);
      m_columns = new QListWidget{chooser};
      m_columns->setObjectName(QStringLiteral("columns"));
      m_columns->setMinimumWidth(240);
      m_columns->setMaximumHeight(360);
      cl->addWidget(m_columns);
      auto* act = new QWidgetAction{menu};
      act->setDefaultWidget(chooser);
      menu->addAction(act);
      columnsButton->setMenu(menu);

      connect(m_columnSearch, &QLineEdit::textChanged, this, [this](const QString& text) {
        for(int i = 0; i < m_columns->count(); i++)
          m_columns->item(i)->setHidden(
              !text.isEmpty() && !m_columns->item(i)->text().contains(text, Qt::CaseInsensitive));
      });
      const auto checkShown = [this](Qt::CheckState state) {
        {
          const QSignalBlocker b{m_columns};
          for(int i = 0; i < m_columns->count(); i++)
            if(!m_columns->item(i)->isHidden())
              m_columns->item(i)->setCheckState(state);
        }
        // None leaves nothing to submit until a column is checked again
        bool any = false;
        for(int i = 0; i < m_columns->count() && !any; i++)
          any = m_columns->item(i)->checkState() == Qt::Checked;
        if(any)
          submitColumns();
      };
      connect(all, &QToolButton::clicked, this, [checkShown] { checkShown(Qt::Checked); });
      connect(none, &QToolButton::clicked, this, [checkShown] { checkShown(Qt::Unchecked); });
      connect(menu, &QMenu::aboutToHide, this, [this] { updateColumns(); });
      connect(m_columns, &QListWidget::itemChanged, this, [this] { submitColumns(); });
    }

    m_cardToggle = new ChipButton{tr("Stats"), this};
    m_cardToggle->setObjectName(QStringLiteral("cardToggle"));
    m_cardToggle->setCheckable(true);
    m_cardToggle->setChecked(true);
    m_cardToggle->setToolTip(tr("Click a lane or cell to choose the column"));
    bar->addWidget(m_cardToggle);
  }

  // The data, its rows, the card
  m_split = new QSplitter{Qt::Horizontal, this};
  m_split->setObjectName(QStringLiteral("split"));
  m_split->setChildrenCollapsible(false);
  lay->addWidget(m_split, 1);

  auto* center = new QSplitter{Qt::Vertical, m_split};
  center->setObjectName(QStringLiteral("centerSplit"));
  center->setChildrenCollapsible(false);
  m_split->addWidget(center);

  m_plot = new DataViewWidget{center};
  m_plot->setObjectName(QStringLiteral("plot"));
  center->addWidget(m_plot);
  m_plot->onSelect = [this](RowRange r) {
    if(m_model && r != m_model->range())
      m_disp.submit(new SetRange{*m_model, r});
  };
  m_plot->onPick = [this](int c) { setCardColumn(c); };
  m_plot->onResize = [this] { updateMode(); };

  m_tableModel = new TableModel{this};
  m_tableModel->onEdit = [this](int64_t row, int column, const QString& text) {
    return editCell(row, column, text);
  };
  m_view = new QTableView{center};
  m_view->setObjectName(QStringLiteral("table"));
  m_view->setModel(m_tableModel);
  m_view->setWordWrap(false);
  // Fixed heights: millions of rows without measuring any of them
  m_view->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
  m_view->verticalHeader()->setDefaultSectionSize(fontMetrics().height() + 4);
  m_view->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
  m_view->horizontalHeader()->setDefaultSectionSize(110);
  center->addWidget(m_view);
  center->setStretchFactor(0, 3);
  center->setStretchFactor(1, 2);
  connect(
      m_view->selectionModel(), &QItemSelectionModel::currentChanged, this,
      [this](const QModelIndex& cur) {
    if(cur.isValid() && cur.column() > 0)
      setCardColumn(cur.column() - 1);
  });

  // The card of a column
  {
    m_card = new QWidget{m_split};
    m_card->setObjectName(QStringLiteral("card"));
    auto* cl = new QVBoxLayout{m_card};
    cl->setContentsMargins(4, 0, 0, 0);
    m_cardColumnBox = new QComboBox{m_card};
    m_cardColumnBox->setObjectName(QStringLiteral("cardColumn"));
    cl->addWidget(m_cardColumnBox);
    auto* form = new QFormLayout;
    form->setContentsMargins(0, 0, 0, 0);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    m_cardUnit = cardValue(m_card, "cardUnit");
    m_cardType = cardValue(m_card, "cardType");
    m_cardMin = cardValue(m_card, "cardMin");
    m_cardMax = cardValue(m_card, "cardMax");
    m_cardMean = cardValue(m_card, "cardMean");
    m_cardMissing = cardValue(m_card, "cardMissing");
    m_cardMissing->setToolTip(tr("Empty or non-finite cells"));
    form->addRow(tr("Unit"), m_cardUnit);
    form->addRow(tr("Type"), m_cardType);
    form->addRow(tr("Min"), m_cardMin);
    form->addRow(tr("Max"), m_cardMax);
    form->addRow(tr("Mean"), m_cardMean);
    form->addRow(tr("Missing"), m_cardMissing);
    cl->addLayout(form);
    m_cardChart = new ColumnChart{m_card};
    m_cardChart->setObjectName(QStringLiteral("cardChart"));
    cl->addWidget(m_cardChart);
    cl->addStretch(1);
    m_card->setMinimumWidth(180);
    m_card->setMaximumWidth(280);
    m_split->addWidget(m_card);
    m_split->setStretchFactor(0, 1);
    m_split->setStretchFactor(1, 0);
    connect(m_cardColumnBox, &QComboBox::currentIndexChanged, this, [this](int i) {
      setCardColumn(i);
    });
    connect(m_cardToggle, &QToolButton::toggled, m_card, &QWidget::setVisible);
  }

  con(model, &ProcessModel::tableChanged, this, [this] {
    updateTable();
    updateColumns();
    updatePlot();
    updateCard();
    updateRangeChip();
    applyFilter();
  });
  con(model, &ProcessModel::recipeChanged, this, [this] { updateTable(); });
  con(model, &ProcessModel::selectedColumnsChanged, this, [this] {
    updateColumns();
    updatePlot();
    updateCard();
  });
  con(model, &ProcessModel::groupsChanged, this, [this] { updatePlot(); });
  con(model, &ProcessModel::rangeChanged, this, [this](RowRange r) {
    m_plot->setRange(r);
    updateRangeChip();
  });
  con(model, &ProcessModel::viewModeChanged, this, [this] { updateMode(); });
  con(model, &ProcessModel::stripDeltaChanged, this, [this] { updateMode(); });
  con(model, &ProcessModel::interpolationChanged, this, [this] { updateMode(); });
  con(model, &ProcessModel::missingChanged, this, [this] { updateMode(); });
  con(model, &ProcessModel::playheadChanged, this, [this] {
    if(!m_model || !m_model->table())
      return;
    DataView::Playhead ph{
        .row = m_model->playheadRow(),
        .groupFirst = m_model->playedFirst(),
        .groupLast = m_model->playedLast(),
        .lastRow = m_model->lastPlayedRow()};
    if(m_model->playheadRow() < 0)
    {
      m_plot->setPlayhead(ph, -1.);
      return;
    }
    // From the first row played to the first row of the table
    const Rows t = m_model->stream() ? m_model->stream()->rows(nullptr, 0)
                                     : Rows{*m_model->table()};
    const auto all = Playback::computeSpan(t, {});
    const auto played = Playback::computeSpan(t, m_model->range());
    if(all.empty() || played.empty())
      return;
    m_plot->setPlayhead(
        ph, m_model->playheadTime() * 1e9 + double(Playback::rowTime(t, all, played.first)));
  });
  con(model, &ProcessModel::prettyNameChanged, this, [this] {
    if(m_model)
      setWindowTitle(m_model->prettyName());
  });

  updateTable();
  updateColumns();
  updatePlot();
  updateCard();
  updateMode();
  m_plot->setRange(model.range());
  updateRangeChip();
  updateOrientation();
}

Editor::~Editor()
{
  if(m_filterCancel)
    m_filterCancel->store(true);
  if(m_model && m_model->externalUI == this)
  {
    m_model->externalUI = nullptr;
    m_model->externalUIVisible(false);
  }
}

bool Editor::event(QEvent* e)
{
  // Out of a dock into a window: the size of a window, not of the dock
  if(e->type() == QEvent::ParentChange && isWindow())
    resize(1000, 640);
  return QWidget::event(e);
}

void Editor::resizeEvent(QResizeEvent* e)
{
  QWidget::resizeEvent(e);
  updateOrientation();
  updateMode();
}

void Editor::updateOrientation()
{
  const auto o = width() < narrowWidth ? Qt::Vertical : Qt::Horizontal;
  m_bar->setDirection(
      o == Qt::Vertical ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
  if(m_split->orientation() == o)
    return;
  m_split->setOrientation(o);
  m_card->setMaximumWidth(o == Qt::Horizontal ? 280 : QWIDGETSIZE_MAX);
}

void Editor::setEmbedConfirmation(std::function<bool()> f)
{
  m_confirmEmbed = std::move(f);
}

void Editor::updateTable()
{
  if(!m_model)
    return;
  if(const auto& s = m_model->stream())
  {
    if(m_tableModel->stream() != s)
      m_tableModel->setStream(s, m_model->recipe().timeUnit);
  }
  else
  {
    m_tableModel->setTable(m_model->table(), m_model->recipe().timeUnit);
  }
}

void Editor::updatePlot()
{
  if(!m_model)
    return;
  // All the rows: the range is chosen on them
  auto src = viewSource(*m_model);
  src.range = {};
  m_plot->rebuild(src);
}

void Editor::updateMode()
{
  if(!m_model)
    return;
  const auto mode = m_model->viewMode();
  for(int i = 0; i < 3; i++)
    m_modes[i]->setChecked(int(mode) == i);
  m_delta->setChecked(m_model->stripDelta());
  m_plot->setReading(mode, m_model->stripDelta(), {m_model->interpolation(), m_model->missing()});
  m_status->setToolTip(m_status->text());
  // The changes are a reading of Strip
  m_delta->setVisible(m_plot->currentLayout().shown == ViewMode::Strip);
}

void Editor::updateRangeChip()
{
  if(!m_model)
    return;
  const RowRange r = m_model->range();
  const auto& t = m_model->table();
  const bool set = r != RowRange{} && t;
  m_rangeChip->setVisible(set);
  if(!set)
    return;
  const int64_t rows = m_model->stream() ? m_model->stream()->schema.rows : t->rows;
  const int64_t last = r.last < 0 ? rows - 1 : std::min(r.last, rows - 1);
  double t0 = 0., t1 = 0.;
  if(!m_model->stream())
  {
    t0 = rowSeconds(*t, r.first);
    t1 = rowSeconds(*t, last);
  }
  else
  {
    const Rows sr = m_model->stream()->rows(nullptr, 0);
    const auto all = Playback::computeSpan(sr, {});
    t0 = double(Playback::rowTime(sr, all, r.first)) * 1e-9;
    t1 = double(Playback::rowTime(sr, all, last)) * 1e-9;
  }
  m_rangeChip->setText(
      QStringLiteral("%1-%2 s")
          .arg(QString::number(t0, 'g', 4), QString::number(t1, 'g', 4)));
}

void Editor::updateColumns()
{
  const QSignalBlocker b{m_columns};
  m_columns->clear();
  {
    const QSignalBlocker cb{m_cardColumnBox};
    m_cardColumnBox->clear();
  }
  if(!m_model || !m_model->table())
    return;
  const auto& t = *m_model->table();
  const auto out = m_model->outputColumns();
  const QString search = m_columnSearch->text();
  for(std::size_t i = 0; i < t.columns.size(); i++)
  {
    const auto& c = t.columns[i];
    QString label = QString::fromStdString(c.name);
    if(!c.unit.empty())
      label += QStringLiteral(" (%1)").arg(unitLabel(c.unit));
    auto* item = new QListWidgetItem{label, m_columns};
    item->setFlags(Qt::ItemIsUserCheckable | Qt::ItemIsEnabled);
    item->setCheckState(
        std::find(out.begin(), out.end(), int(i)) != out.end() ? Qt::Checked
                                                               : Qt::Unchecked);
    item->setHidden(!search.isEmpty() && !label.contains(search, Qt::CaseInsensitive));
  }
  const QSignalBlocker cb{m_cardColumnBox};
  for(const auto& c : t.columns)
    m_cardColumnBox->addItem(QString::fromStdString(c.name));
  // None yet (opened before the file was read), or one the table no longer has
  if(m_cardColumn < 0 || m_cardColumn >= m_cardColumnBox->count())
    m_cardColumn = !out.empty() ? out.front() : m_cardColumnBox->count() > 0 ? 0 : -1;
  m_cardColumnBox->setCurrentIndex(m_cardColumn);
}

void Editor::setCardColumn(int column)
{
  if(!m_model || !m_model->table())
    return;
  const int n = int(m_model->table()->columns.size());
  if(n == 0)
    return;
  column = std::clamp(column, 0, n - 1);
  if(column == m_cardColumn && m_cardColumnBox->currentIndex() == column)
    return;
  m_cardColumn = column;
  {
    const QSignalBlocker b{m_cardColumnBox};
    m_cardColumnBox->setCurrentIndex(column);
  }
  updateCard();
}

void Editor::updateCard()
{
  const QString dash;
  const auto clear = [&] {
    for(auto* l : {m_cardUnit, m_cardType, m_cardMin, m_cardMax, m_cardMean, m_cardMissing})
      l->setText(dash);
    m_cardChart->clear();
  };
  if(!m_model || !m_model->table())
    return clear();
  const auto& t = *m_model->table();
  if(m_cardColumn < 0 || m_cardColumn >= std::ssize(t.columns))
    return clear();
  const int column = m_cardColumn;
  const auto& c = t.columns[column];
  m_cardUnit->setText(c.unit.empty() ? dash : unitLabel(c.unit));
  // Mapped to an ossia unit: what the file says too
  m_cardUnit->setToolTip(
      unitFromText(c.unit)
          ? tr("In the file: %1. The outlet converts to the unit of what it is sent to.")
                .arg(QString::fromStdString(c.unit))
          : QString{});
  m_cardType->setText(QStringLiteral("%1 (%2)").arg(typeText(c), tierText(c.storage)));
  const bool numbers = c.storage != Storage::Generic;
  m_cardMin->setText(numbers ? number(c.min) : dash);
  m_cardMax->setText(numbers ? number(c.max) : dash);
  m_cardMean->setText(numbers ? number(c.mean) : dash);
  m_cardMissing->setText(QString::number(c.nonFinite));

  // Its lane's colour when it has one
  QColor colour = Process::Monitoring::textColor();
  {
    const auto out = m_model->outputColumns();
    if(auto it = std::find(out.begin(), out.end(), column); it != out.end())
      colour = m_plot->view().laneCount() > std::size_t(it - out.begin())
                   ? m_plot->view().color(std::size_t(it - out.begin()))
                   : colour;
  }

  // A sample of at most 100000 rows: the card stays immediate
  if(!numbers || t.rows <= 0)
  {
    m_cardChart->clear();
    return;
  }
  const int64_t stride = std::max<int64_t>(1, t.rows / 100'000);
  const int64_t n = (t.rows + stride - 1) / stride;
  if(c.storage == Storage::Numeric)
  {
    m_cardChart->build(
        n, [&](int64_t i) { return t.numeric(column, i * stride)[0]; }, colour);
  }
  else
  {
    m_cardChart->build(
        n,
        [&](int64_t i) {
      const auto l = t.list(column, i * stride);
      double sum = 0.;
      int count = 0;
      for(float v : l)
        if(ossia::safe_isfinite(v))
        {
          sum += v;
          count++;
        }
      return count > 0 ? float(sum / count) : std::numeric_limits<float>::quiet_NaN();
    },
        colour);
  }
}

void Editor::submitColumns()
{
  if(!m_model)
    return;
  const int n = m_columns->count();
  std::vector<int> cols;
  cols.reserve(n);
  for(int i = 0; i < n; i++)
    if(m_columns->item(i)->checkState() == Qt::Checked)
      cols.push_back(i);

  // Empty means all: at least one has to stay
  if(cols.empty())
  {
    updateColumns();
    return;
  }
  if(std::ssize(cols) == n)
    cols.clear();
  if(cols == m_model->selectedColumns())
    return;
  m_disp.submit(new SetSelectedColumns{*m_model, std::move(cols), m_ctx});
}

bool Editor::editCell(int64_t row, int column, const QString& text)
{
  if(!m_model || !m_model->table())
    return false;
  if(m_model->stream())
  {
    m_status->setText(
        tr("The data is streamed from its file, being larger than the memory budget "
           "(Settings > Data): it cannot be edited"));
    return false;
  }
  const auto& t = *m_model->table();
  QString error;
  auto cell = parseCell(t, column, text, error);
  if(!cell || !cellFits(t, row, column, *cell))
  {
    m_status->setText(error);
    return false;
  }

  if(m_model->storage() != StorageMode::Embedded)
  {
    if(!m_confirmEmbed || !m_confirmEmbed())
    {
      m_status->setText(tr("Embed the table in the document to edit it"));
      return false;
    }
    m_disp.submit(new SetStorage{*m_model, StorageMode::Embedded});
  }
  m_disp.submit(new EditCell{*m_model, row, column, std::move(*cell)});
  m_status->clear();
  return true;
}

void Editor::setFilter(const QString& text)
{
  m_filter->setText(text);
  applyFilter();
}

void Editor::applyFilter()
{
  if(m_filterCancel)
    m_filterCancel->store(true);
  m_filterCancel.reset();
  m_filtering = false;
  const uint64_t token = ++m_filterToken;

  const QString text = m_filter->text().trimmed();
  const auto& t = m_tableModel->table();
  if(m_tableModel->stream() && !text.isEmpty())
  {
    m_status->setText(tr("The rows of streamed data cannot be filtered"));
    if(m_tableModel->rows())
      m_tableModel->setRows(nullptr);
    return;
  }
  if(text.isEmpty() || !t)
  {
    m_status->clear();
    if(m_tableModel->rows())
      m_tableModel->setRows(nullptr);
    return;
  }

  QString error;
  auto f = parseFilter(*t, text, error);
  if(!f)
  {
    m_status->setText(error);
    if(m_tableModel->rows())
      m_tableModel->setRows(nullptr);
    return;
  }

  if(t->rows < asyncFilterRows)
  {
    showRows(std::make_shared<const std::vector<int64_t>>(filterRows(*t, *f)));
    return;
  }

  struct Job
  {
    QPointer<Editor> self;
    TablePtr table;
    RowFilter filter;
    uint64_t token{};
    std::shared_ptr<std::atomic_bool> cancel;
  };
  auto job = std::make_shared<Job>(
      Job{this, t, std::move(*f), token, std::make_shared<std::atomic_bool>(false)});
  m_filterCancel = job->cancel;
  m_filtering = true;
  m_status->setText(tr("Filtering…"));

  score::TaskPool::instance().post([job] {
    auto rows = std::make_shared<const std::vector<int64_t>>(
        filterRows(*job->table, job->filter, job->cancel.get()));
    ossia::qt::run_async(qApp, [job, rows = std::move(rows)]() mutable {
      auto* self = job->self.data();
      if(!self || self->m_filterToken != job->token || job->cancel->load())
        return;
      self->m_filtering = false;
      self->m_filterCancel.reset();
      self->showRows(std::move(rows));
    });
  });
}

void Editor::showRows(TableModel::RowList rows)
{
  const auto n = rows->size();
  m_tableModel->setRows(std::move(rows));
  if(const auto& t = m_tableModel->table())
    m_status->setText(tr("%1 of %2 rows").arg(n).arg(t->rows));
}
}
