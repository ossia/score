#include "Editor.hpp"

#include <State/ValueClipboard.hpp>

#include <score/document/DocumentContext.hpp>
#include <score/model/Skin.hpp>
#include <score/tools/Bind.hpp>
#include <score/tools/ThreadPool.hpp>

#include <ossia-qt/invoke.hpp>
#include <ossia/math/safe_math.hpp>

#include <QApplication>
#include <QDateTime>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTableView>
#include <QTimeZone>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <Dataset/Commands/Commands.hpp>
#include <Dataset/Model.hpp>
#include <Dataset/Plot.hpp>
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
    name += QStringLiteral(" (%1)").arg(QString::fromStdString(c.unit));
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
 * @brief The lanes of the columns over the whole table; a drag chooses the
 * rows played, the others are dimmed.
 */
class PlotWidget final : public QWidget
{
public:
  explicit PlotWidget(QWidget* parent)
      : QWidget{parent}
  {
    setMinimumHeight(120);
    setMouseTracking(false);
  }

  void rebuild(TablePtr t, std::span<const int> columns)
  {
    m_plot.build(std::move(t), RowRange{}, columns);
    update();
  }
  void rebuild(StreamPtr s, std::span<const int> columns)
  {
    m_plot.build(std::move(s), RowRange{}, columns);
    update();
  }
  void setRange(RowRange r)
  {
    m_range = r;
    update();
  }
  void setPlayhead(double ns)
  {
    if(ns == m_playhead)
      return;
    m_playhead = ns;
    update();
  }

  //! The rows between two points of the plot; none when no row is there.
  std::optional<RowRange> rowsBetween(double x0, double x1) const
  {
    const double a = pxPerNs();
    if(!m_plot.hasRows() || !(a > 0.))
      return std::nullopt;
    const Rows rows = m_plot.rows();
    const auto& span = m_plot.span();
    const double ns0 = std::min(x0, x1) / a, ns1 = std::max(x0, x1) / a;
    const int64_t first = Playback::lowerBound(rows, span, ns0);
    const int64_t last = Playback::upperBound(rows, span, ns1) - 1;
    if(last < first)
      return std::nullopt;
    return RowRange{first, last};
  }

  std::function<void(RowRange)> onSelect;

private:
  double pxPerNs() const noexcept
  {
    const int64_t data = m_plot.dataNs();
    return data > 0 ? double(width()) / double(data) : 0.;
  }

  double xOfRow(int64_t row) const noexcept
  {
    return double(Playback::rowTime(m_plot.rows(), m_plot.span(), row)) * pxPerNs();
  }

  void paintEvent(QPaintEvent* e) override
  {
    const auto& skin = score::Skin::instance();
    QPainter p{this};
    const QRectF r = rect();
    p.fillRect(r, skin.Background1.main.brush);
    m_plot.paint(p, r, e->rect(), pxPerNs(), 0., m_playhead);

    const Rows rows = m_plot.rows();
    if(!m_plot.hasRows() || rows.rows <= 0 || !(pxPerNs() > 0.))
      return;

    // Dim what is not played
    const auto span = Playback::computeSpan(rows, m_range);
    if(!span.empty() && (span.first > 0 || span.last < rows.rows - 1))
    {
      const double x0 = xOfRow(span.first), x1 = xOfRow(span.last);
      QColor dim = skin.Dark.color();
      dim.setAlpha(150);
      p.fillRect(QRectF{r.left(), r.top(), x0 - r.left(), r.height()}, dim);
      p.fillRect(QRectF{x1, r.top(), r.right() - x1, r.height()}, dim);
      p.setPen(skin.Emphasis2.main.pen_cosmetic);
      p.drawLine(QPointF{x0, r.top()}, QPointF{x0, r.bottom()});
      p.drawLine(QPointF{x1, r.top()}, QPointF{x1, r.bottom()});
    }

    if(m_dragFrom >= 0.)
    {
      QColor sel = skin.Emphasis2.color();
      sel.setAlpha(60);
      p.fillRect(
          QRectF{std::min(m_dragFrom, m_dragTo), r.top(), std::abs(m_dragTo - m_dragFrom),
                 r.height()},
          sel);
    }
  }

  void mousePressEvent(QMouseEvent* e) override
  {
    if(e->button() != Qt::LeftButton)
      return QWidget::mousePressEvent(e);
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
    // A click is not a selection
    if(std::abs(to - from) < 3.)
      return;
    if(auto rows = rowsBetween(from, to); rows && onSelect)
      onSelect(*rows);
  }

  LanePlot m_plot;
  RowRange m_range;
  double m_playhead{-1.};
  double m_dragFrom{-1.}, m_dragTo{-1.};
};

Editor::Editor(ProcessModel& model, const score::DocumentContext& ctx, QWidget* parent)
    : QWidget{parent}
    , m_model{&model}
    , m_ctx{ctx}
    , m_disp{ctx.commandStack}
{
  setWindowTitle(model.metadata().getName());
  setAttribute(Qt::WA_DeleteOnClose);
  resize(1000, 640);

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
  auto* split = new QSplitter{Qt::Horizontal, this};
  lay->addWidget(split);

  m_columns = new QTreeWidget{split};
  m_columns->setObjectName(QStringLiteral("columns"));
  m_columns->setRootIsDecorated(false);
  m_columns->setHeaderLabels(
      {tr("Column"), tr("Unit"), tr("Type"), tr("Min"), tr("Max"), tr("Mean"),
       tr("Missing")});
  m_columns->headerItem()->setToolTip(0, tr("Checked: the column has an outlet"));
  m_columns->headerItem()->setToolTip(
      6, tr("Cells that are not a finite number, or are empty"));
  split->addWidget(m_columns);

  auto* right = new QSplitter{Qt::Vertical, split};
  split->addWidget(right);
  split->setStretchFactor(1, 3);

  {
    auto* top = new QWidget{right};
    auto* tl = new QVBoxLayout{top};
    tl->setContentsMargins(0, 0, 0, 0);

    auto* filterRow = new QHBoxLayout;
    m_filter = new QLineEdit{top};
    m_filter->setObjectName(QStringLiteral("filter"));
    m_filter->setPlaceholderText(tr("Filter (speed > 0.5 and time < 10)"));
    m_filter->setClearButtonEnabled(true);
    m_filter->setToolTip(
        tr("<column> <op> <number>, joined by \"and\". Ops: < <= > >= == !=. "
           "A float of a vector: name.0, name.1... time: the row's time in seconds. "
           "A missing cell matches nothing."));
    filterRow->addWidget(m_filter, 1);
    m_status = new QLabel{top};
    m_status->setObjectName(QStringLiteral("status"));
    filterRow->addWidget(m_status);
    tl->addLayout(filterRow);
    connect(m_filter, &QLineEdit::editingFinished, this, [this] { applyFilter(); });

    auto* plotRow = new QHBoxLayout;
    m_plot = new PlotWidget{top};
    m_plot->setObjectName(QStringLiteral("plot"));
    m_plot->setToolTip(tr("Drag to choose the rows played"));
    plotRow->addWidget(m_plot, 1);
    m_clearRange = new QToolButton{top};
    m_clearRange->setObjectName(QStringLiteral("clearRange"));
    m_clearRange->setText(tr("All rows"));
    m_clearRange->setToolTip(tr("Play every row again"));
    plotRow->addWidget(m_clearRange, 0, Qt::AlignTop);
    tl->addLayout(plotRow, 1);
    right->addWidget(top);

    m_plot->onSelect = [this](RowRange r) {
      if(m_model && r != m_model->range())
        m_disp.submit(new SetRange{*m_model, r});
    };
    connect(m_clearRange, &QToolButton::clicked, this, [this] {
      if(m_model && m_model->range() != RowRange{})
        m_disp.submit(new SetRange{*m_model, RowRange{}});
    });
  }

  m_tableModel = new TableModel{this};
  m_tableModel->onEdit = [this](int64_t row, int column, const QString& text) {
    return editCell(row, column, text);
  };
  m_view = new QTableView{right};
  m_view->setObjectName(QStringLiteral("table"));
  m_view->setModel(m_tableModel);
  m_view->setWordWrap(false);
  // Fixed heights: millions of rows without measuring any of them
  m_view->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
  m_view->verticalHeader()->setDefaultSectionSize(fontMetrics().height() + 4);
  m_view->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
  m_view->horizontalHeader()->setDefaultSectionSize(110);
  right->addWidget(m_view);
  right->setStretchFactor(1, 3);

  connect(m_columns, &QTreeWidget::itemChanged, this, [this] { submitColumns(); });

  con(model, &ProcessModel::tableChanged, this, [this] {
    updateTable();
    updateColumns();
    updatePlot();
    applyFilter();
  });
  con(model, &ProcessModel::recipeChanged, this, [this] { updateTable(); });
  con(model, &ProcessModel::selectedColumnsChanged, this, [this] {
    updateColumns();
    updatePlot();
  });
  con(model, &ProcessModel::rangeChanged, this, [this](RowRange r) {
    m_plot->setRange(r);
    m_clearRange->setEnabled(r != RowRange{});
  });
  con(model, &ProcessModel::playheadChanged, this, [this] {
    if(!m_model || !m_model->table() || m_model->playheadRow() < 0)
    {
      m_plot->setPlayhead(-1.);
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
        m_model->playheadTime() * 1e9 + double(Playback::rowTime(t, all, played.first)));
  });
  con(model.metadata(), &score::ModelMetadata::NameChanged, this,
      [this](const QString& name) { setWindowTitle(name); });

  updateTable();
  updateColumns();
  updatePlot();
  m_plot->setRange(model.range());
  m_clearRange->setEnabled(model.range() != RowRange{});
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
  const auto cols = m_model->outputColumns();
  if(const auto& s = m_model->stream())
    m_plot->rebuild(s, cols);
  else
    m_plot->rebuild(m_model->table(), cols);
}

void Editor::updateColumns()
{
  const QSignalBlocker b{m_columns};
  m_columns->clear();
  if(!m_model || !m_model->table())
    return;
  const auto& t = *m_model->table();
  const auto out = m_model->outputColumns();
  QList<QTreeWidgetItem*> items;
  items.reserve(std::ssize(t.columns));
  for(std::size_t i = 0; i < t.columns.size(); i++)
  {
    const auto& c = t.columns[i];
    auto* item = new QTreeWidgetItem;
    item->setText(0, QString::fromStdString(c.name));
    item->setText(1, QString::fromStdString(c.unit));
    item->setText(2, QStringLiteral("%1 (%2)").arg(typeText(c), tierText(c.storage)));
    if(c.storage != Storage::Generic)
    {
      item->setText(3, number(c.min));
      item->setText(4, number(c.max));
      item->setText(5, number(c.mean));
    }
    item->setText(6, QString::number(c.nonFinite));
    for(int k = 3; k <= 6; k++)
      item->setTextAlignment(k, Qt::AlignRight | Qt::AlignVCenter);
    item->setFlags(Qt::ItemIsUserCheckable | Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    item->setCheckState(
        0, std::find(out.begin(), out.end(), int(i)) != out.end() ? Qt::Checked
                                                                  : Qt::Unchecked);
    items.push_back(item);
  }
  m_columns->addTopLevelItems(items);
  for(int k = 0; k < m_columns->columnCount(); k++)
    m_columns->resizeColumnToContents(k);
}

void Editor::submitColumns()
{
  if(!m_model)
    return;
  const int n = m_columns->topLevelItemCount();
  std::vector<int> cols;
  cols.reserve(n);
  for(int i = 0; i < n; i++)
    if(m_columns->topLevelItem(i)->checkState(0) == Qt::Checked)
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
