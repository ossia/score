#include "RoutingMatrix.hpp"

#include <State/Widgets/AddressFragmentLineEdit.hpp>

#include <score/graphics/widgets/QGraphicsToggleGrid.hpp>
#include <score/model/Skin.hpp>
#include <score/widgets/ApplicationStyle.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/SetIcons.hpp>
#include <score/widgets/ValidationPalette.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/math.hpp>
#include <ossia/detail/small_vector.hpp>

#include <QAbstractTableModel>
#include <QApplication>
#include <QContextMenuEvent>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStyledItemDelegate>
#include <QTableView>
#include <QToolButton>
#include <QToolTip>

#include <algorithm>
#include <array>
#include <limits>
#include <span>

namespace Audio
{
namespace
{
using Direction = RoutingMatrix::Direction;
constexpr int whole_bus = -1;

//! Past this many channels of the card, its columns fold.
constexpr int max_flat_columns = 32;
constexpr int max_folds = 16;

//! How many channels of the card a folded column holds, 0 when none folds.
constexpr int foldSize(int card) noexcept
{
  if(card <= max_flat_columns)
    return 0;
  int n = 8;
  while(card > n * max_folds)
    n *= 2;
  return n;
}

QString channelRange(int first, int last)
{
  return first == last ? QString::number(first + 1)
                       : QStringLiteral("%1–%2").arg(first + 1).arg(last + 1);
}

QString lastPart(const QString& path)
{
  return path.section(QLatin1Char('/'), -1);
}
}

struct RoutingState
{
  struct Row
  {
    int bus{};
    int channel{whole_bus};
  };

  //! A channel of the card, or several of them, folded.
  struct Column
  {
    int first{};
    int count{1};

    bool folded() const noexcept { return count > 1; }
    int last() const noexcept { return first + count - 1; }
    bool contains(int c) const noexcept { return c >= first && c <= last(); }
    bool operator==(const Column&) const noexcept = default;
  };

  std::vector<RoutingMatrix::Bus> buses;
  std::vector<bool> unfolded;
  std::vector<Row> rows;
  //! The channels of the card shown on each side: those it has, then those it
  //! lacks that a bus is routed to.
  std::array<std::vector<Column>, 2> columns;
  std::array<std::vector<bool>, 2> openFolds;
  std::array<int, 2> openFoldSize{};
  std::array<int, 2> card{};
  std::array<int, 2> open{
      std::numeric_limits<int>::max(), std::numeric_limits<int>::max()};
  std::array<int, 2> hoveredColumn{-1, -1};
  int hoveredRow{-1};

  static const ossia::int_vector& mapping(const BusSettings& s, Direction d) noexcept
  {
    return d == Direction::FromCard ? s.inputs : s.outputs;
  }
  static ossia::int_vector& mapping(BusSettings& s, Direction d) noexcept
  {
    return d == Direction::FromCard ? s.inputs : s.outputs;
  }

  bool lit(Direction d, int row, Column c) const
  {
    const auto [bus, ch] = rows[row];
    const auto& m = mapping(buses[bus].settings, d);
    return ch == whole_bus ? ossia::any_of(m, [c](int to) { return c.contains(to); })
                           : c.contains(m[ch]);
  }

  //! Whether the sound card has none of these channels open.
  bool closed(Direction d, Column c) const noexcept
  {
    return c.first >= std::min(card[int(d)], open[int(d)]);
  }

  //! A click there unfolds the column: which of its channels is meant is not known.
  bool unfolds(Direction d, Column c) const noexcept
  {
    return c.folded() && c.first < card[int(d)];
  }

  //! Whether a click on the hovered cell would route something here.
  bool offered(Direction d, int row, int column) const
  {
    const int from = hoveredColumn[int(d)];
    if(row != hoveredRow || from < 0 || column < from)
      return false;
    const auto& cols = columns[int(d)];
    const auto start = cols[from];
    if(cols[column].first >= card[int(d)] || lit(d, row, start) || unfolds(d, start))
      return false;
    const auto [bus, ch] = rows[row];
    return cols[column].first - start.first
           < (ch == whole_bus ? buses[bus].settings.channels : 1);
  }

  //! The channels of a column that the row is routed to.
  ossia::small_vector<int, 64> routed(Direction d, int row, Column c) const
  {
    const auto [bus, ch] = rows[row];
    const auto& m = mapping(buses[bus].settings, d);
    ossia::small_vector<int, 64> res;
    for(int i = 0; i < int(m.size()); i++)
      if((ch == whole_bus || i == ch) && c.contains(m[i]))
        res.push_back(m[i]);
    ossia::remove_duplicates(res);
    return res;
  }

  static QStringList ranges(std::span<const int> channels)
  {
    QStringList res;
    for(std::size_t i = 0, end = 0; i < channels.size(); i = end)
    {
      for(end = i + 1; end < channels.size(); end++)
        if(channels[end] != channels[end - 1] + 1)
          break;
      res.push_back(channelRange(channels[i], channels[end - 1]));
    }
    return res;
  }

  QString cellText(Direction d, int row, Column c) const
  {
    if(c.folded())
    {
      const auto to = routed(d, row, c);
      const auto text = ranges(to);
      return text.size() == 1 ? text.front()
                              : QStringLiteral("%1/%2").arg(to.size()).arg(c.count);
    }
    const int channel = c.first;
    const auto [bus, ch] = rows[row];
    if(ch != whole_bus)
      return QString::number(ch + 1);
    const auto& m = mapping(buses[bus].settings, d);
    const auto first = ossia::find(m, channel);
    if(first == m.end())
      return {};
    const auto text = QString::number(first - m.begin() + 1);
    return std::find(first + 1, m.end(), channel) == m.end() ? text : text + '+';
  }

  static QString columnsName(Direction d, const QString& channels)
  {
    return d == Direction::FromCard ? QObject::tr("Inputs %1").arg(channels)
                                    : QObject::tr("Outputs %1").arg(channels);
  }

  static QString columnName(Direction d, Column c)
  {
    const auto channels = channelRange(c.first, c.last());
    if(c.folded())
      return columnsName(d, channels);
    return d == Direction::FromCard ? QObject::tr("Input %1").arg(channels)
                                    : QObject::tr("Output %1").arg(channels);
  }

  QString cellHelp(Direction d, int row, Column c) const
  {
    const auto [bus, ch] = rows[row];
    if(c.folded())
    {
      const auto to = ranges(routed(d, row, c));
      if(to.isEmpty())
        return columnName(d, c);
      auto name = buses[bus].name;
      if(ch != whole_bus)
        name += ' ' + QString::number(ch + 1);
      const auto card = columnsName(d, to.join(QStringLiteral(", ")));
      return d == Direction::FromCard ? QStringLiteral("%1 → %2").arg(card, name)
                                      : QStringLiteral("%1 → %2").arg(name, card);
    }
    const int channel = c.first;
    const auto& m = mapping(buses[bus].settings, d);
    QStringList chans;
    for(int i = 0; i < int(m.size()); i++)
      if(ch == whole_bus ? m[i] == channel : i == ch)
        chans.push_back(QString::number(i + 1));
    auto name = buses[bus].name;
    if(!chans.isEmpty())
      name += ' ' + chans.join(QStringLiteral(", "));
    const auto card = columnName(d, c);
    return d == Direction::FromCard ? QStringLiteral("%1 → %2").arg(card, name)
                                    : QStringLiteral("%1 → %2").arg(name, card);
  }

  void updateRows()
  {
    rows.clear();
    for(int b = 0; b < int(buses.size()); b++)
    {
      rows.push_back({b, whole_bus});
      if(unfolded[b])
        for(int ch = 0; ch < buses[b].settings.channels; ch++)
          rows.push_back({b, ch});
    }
  }

  void updateColumns()
  {
    for(auto d : {Direction::FromCard, Direction::ToCard})
    {
      auto& cols = columns[int(d)];
      cols.clear();
      const int channels = card[int(d)];
      const int fold = foldSize(channels);
      const int step = std::max(fold, 1);
      auto& open = openFolds[int(d)];
      if(const auto folds = std::size_t(fold ? (channels + fold - 1) / fold : 0);
         open.size() != folds || openFoldSize[int(d)] != fold)
      {
        openFoldSize[int(d)] = fold;
        open.assign(folds, false);
        // The first channels are used the most: they show if they fit.
        if(fold > 0 && fold <= 16)
          open[0] = true;
      }
      for(int c = 0; c < channels; c += step)
      {
        const int n = std::min(step, channels - c);
        if(fold == 0 || open[c / fold])
          for(int i = 0; i < n; i++)
            cols.push_back({c + i});
        else
          cols.push_back({c, n});
      }

      ossia::int_vector missing;
      for(const auto& bus : buses)
        for(int c : mapping(bus.settings, d))
          if(c >= channels)
            missing.push_back(c);
      ossia::remove_duplicates(missing);
      const bool runs = missing.size() > max_flat_columns;
      for(int c : missing)
      {
        if(runs && !cols.empty() && cols.back().first >= channels
           && cols.back().last() + 1 == c)
          cols.back().count++;
        else
          cols.push_back({c});
      }
    }
  }

  //! The fold a column is in or stands for, -1 if it is in none.
  int foldOf(Direction d, int column) const
  {
    const int channels = card[int(d)];
    const int fold = foldSize(channels);
    if(fold == 0 || !ossia::valid_index(column, columns[int(d)]))
      return -1;
    const int first = columns[int(d)][column].first;
    // One channel alone at the end is the same folded or not.
    if(first >= channels || (channels % fold == 1 && first == channels - 1))
      return -1;
    return first / fold;
  }

  int columnOf(Direction d, int channel) const
  {
    const auto& cols = columns[int(d)];
    const auto it
        = ossia::find_if(cols, [channel](Column c) { return c.contains(channel); });
    return it != cols.end() ? int(it - cols.begin()) : -1;
  }

  //! The row of a channel, or that of its bus when it is folded.
  int rowOf(int bus, int channel) const
  {
    int res = -1;
    for(int i = 0; i < int(rows.size()); i++)
    {
      if(rows[i].bus != bus)
        continue;
      if(rows[i].channel == channel)
        return i;
      if(rows[i].channel == whole_bus)
        res = i;
    }
    return res;
  }
};

namespace
{
class GridModel final : public QAbstractTableModel
{
public:
  GridModel(RoutingState& s, Direction d, QObject* parent)
      : QAbstractTableModel{parent}
      , m_state{s}
      , m_direction{d}
  {
  }

  int rowCount(const QModelIndex& parent) const override
  {
    return parent.isValid() ? 0 : int(m_state.rows.size());
  }
  int columnCount(const QModelIndex& parent) const override
  {
    return parent.isValid() ? 0 : int(columns().size());
  }

  QVariant data(const QModelIndex& index, int role) const override
  {
    if(!index.isValid())
      return {};
    const int row = index.row();
    const auto column = columns()[index.column()];
    const bool on = m_state.lit(m_direction, row, column);
    switch(role)
    {
      case Qt::DisplayRole:
        return on ? m_state.cellText(m_direction, row, column) : QString{};
      case Qt::CheckStateRole:
        return on ? Qt::Checked : Qt::Unchecked;
      case Qt::ToolTipRole:
      case Qt::AccessibleTextRole:
        return m_state.cellHelp(m_direction, row, column);
    }
    return {};
  }

  QVariant headerData(int section, Qt::Orientation o, int role) const override
  {
    if(o != Qt::Horizontal || !ossia::valid_index(section, columns()))
      return {};
    const auto column = columns()[section];
    switch(role)
    {
      case Qt::DisplayRole:
        return channelRange(column.first, column.last());
      case Qt::ToolTipRole: {
        auto name = m_state.columnName(m_direction, column);
        if(m_state.closed(m_direction, column))
          name += '\n' + QObject::tr("Not open on the sound card");
        if(m_state.foldOf(m_direction, section) < 0)
          return name;
        return column.folded() ? QObject::tr("%1\nClick to unfold").arg(name)
                               : QObject::tr("%1\nClick to fold").arg(name);
      }
      case Qt::FontRole:
        if(section == m_state.hoveredColumn[int(m_direction)])
        {
          QFont f;
          f.setBold(true);
          return f;
        }
        return {};
      case Qt::ForegroundRole:
        if(m_state.closed(m_direction, column))
          return QPalette{}.color(QPalette::PlaceholderText);
        return {};
    }
    return {};
  }

  Qt::ItemFlags flags(const QModelIndex& index) const override
  {
    return index.isValid() ? Qt::ItemIsEnabled : Qt::NoItemFlags;
  }

  template <typename F>
  void reset(F&& f)
  {
    beginResetModel();
    f();
    endResetModel();
  }

  void updateAll()
  {
    if(!m_state.rows.empty() && !columns().empty())
      dataChanged(
          index(0, 0), index(int(m_state.rows.size()) - 1, int(columns().size()) - 1));
  }

private:
  const std::vector<RoutingState::Column>& columns() const
  {
    return m_state.columns[int(m_direction)];
  }

  RoutingState& m_state;
  Direction m_direction{};
};

class BusModel final : public QAbstractTableModel
{
public:
  enum Column
  {
    Name,
    Channels
  };

  BusModel(RoutingState& s, QObject* parent)
      : QAbstractTableModel{parent}
      , m_state{s}
  {
  }

  int rowCount(const QModelIndex& parent) const override
  {
    return parent.isValid() ? 0 : int(m_state.rows.size());
  }
  int columnCount(const QModelIndex& parent) const override
  {
    return parent.isValid() ? 0 : 2;
  }

  QVariant data(const QModelIndex& index, int role) const override
  {
    if(!index.isValid())
      return {};
    const auto [b, ch] = m_state.rows[index.row()];
    const auto& bus = m_state.buses[b];
    if(role == Qt::ToolTipRole || role == Qt::StatusTipRole)
    {
      if(bus.permanent)
        return QObject::tr("Cue bus\nThe metronome and the count-in play here.");
      return QObject::tr("Bus\nSums what processes send to it. With inputs and outputs, "
                         "it also monitors its inputs while the score plays.");
    }
    if(ch != whole_bus)
      return index.column() == Name && role == Qt::DisplayRole ? QVariant{ch + 1}
                                                               : QVariant{};
    if(index.column() == Channels)
    {
      if(role == Qt::DisplayRole || role == Qt::EditRole)
        return bus.settings.channels;
      if(role == Qt::TextAlignmentRole)
        return Qt::AlignCenter;
      return {};
    }
    if(role == Qt::DisplayRole)
      return bus.name;
    if(role == Qt::EditRole)
      return lastPart(bus.name);
    return {};
  }

  QVariant headerData(int section, Qt::Orientation o, int role) const override
  {
    if(o != Qt::Horizontal)
      return {};
    if(role == Qt::DisplayRole)
      return section == Name ? QObject::tr("Bus") : QObject::tr("Ch");
    if(role == Qt::ToolTipRole && section == Channels)
      return QObject::tr("Channels");
    return {};
  }

  Qt::ItemFlags flags(const QModelIndex& index) const override
  {
    if(!index.isValid())
      return Qt::NoItemFlags;
    Qt::ItemFlags f = Qt::ItemIsEnabled | Qt::ItemIsSelectable;
    const auto [b, ch] = m_state.rows[index.row()];
    if(ch == whole_bus
       && (index.column() == Channels || !m_state.buses[b].permanent))
      f |= Qt::ItemIsEditable;
    return f;
  }

  template <typename F>
  void reset(F&& f)
  {
    beginResetModel();
    f();
    endResetModel();
  }

  void updateAll()
  {
    if(!m_state.rows.empty())
      dataChanged(index(0, 0), index(int(m_state.rows.size()) - 1, 1));
  }

private:
  RoutingState& m_state;
};

void setupTable(QTableView& v)
{
  v.setTabKeyNavigation(false);
  v.setFocusPolicy(Qt::StrongFocus);
  v.setCornerButtonEnabled(false);
  v.setWordWrap(false);
  v.setShowGrid(false);
  v.setFrameShape(QFrame::NoFrame);
  v.setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
  v.setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
  v.verticalHeader()->hide();
  v.verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
  v.horizontalHeader()->setSectionsClickable(false);
  v.horizontalHeader()->setHighlightSections(false);
  v.horizontalHeader()->setMinimumSectionSize(1);
}

void setRowHeight(QTableView& v)
{
  v.verticalHeader()->setMinimumSectionSize(1);
  v.verticalHeader()->setDefaultSectionSize(score::scaledPixels(20));
}

void setCurrentCell(QTableView& v, int row, int column)
{
  if(row < 0 || column < 0)
    return;
  const bool scroll = v.hasAutoScroll();
  v.setAutoScroll(false);
  v.setCurrentIndex(v.model()->index(row, column));
  v.setAutoScroll(scroll);
}

// Delete also removes the selected objects of the score.
bool acceptDelete(QEvent* e)
{
  if(e->type() != QEvent::ShortcutOverride)
    return false;
  const int key = static_cast<QKeyEvent*>(e)->key();
  if(key != Qt::Key_Delete && key != Qt::Key_Backspace)
    return false;
  e->accept();
  return true;
}
}

class RoutingGrid final : public QTableView
{
public:
  RoutingGrid(RoutingMatrix& m, Direction d)
      : QTableView{&m}
      , m_matrix{m}
      , m_direction{d}
      , m_model{new GridModel{*m.m_state, d, this}}
  {
    setupTable(*this);
    setModel(m_model);
    setItemDelegate(new Delegate{*this});
    setSelectionMode(QAbstractItemView::NoSelection);
    setEditTriggers(QAbstractItemView::NoEditTriggers);
    setMouseTracking(true);
    horizontalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    horizontalHeader()->setDefaultAlignment(Qt::AlignCenter);
    score::setHelp(
        this, {},
        QObject::tr(
            "Audio routing\nClick a channel to route a bus from there on, click "
            "its first channel again to disconnect it. Unfold a bus to route its channels one by "
            "one. When the sound card has many channels, click a group of them to "
            "unfold it, and its numbers to fold it, or press + and -. The "
            "channels that the sound card does not have open are dimmed."));
    connect(horizontalHeader(), &QHeaderView::sectionClicked, this, [this](int column) {
      const auto& state = *m_matrix.m_state;
      m_matrix.setFoldOpen(
          m_direction, column, state.columns[int(m_direction)][column].folded());
    });
  }

  void updateColumns()
  {
    const auto& state = *m_matrix.m_state;
    const auto& cols = state.columns[int(m_direction)];
    auto& header = *horizontalHeader();
    header.ensurePolished();
    auto font = header.font();
    font.setBold(true);
    const QFontMetrics fm{font};
    // What the style leaves around the text
    const int pad = cols.empty() ? 0
                                 : header.sectionSizeHint(0)
                                       - fm.horizontalAdvance(channelRange(
                                           cols[0].first, cols[0].last()));
    const auto width = [&](const RoutingState::Column& c) {
      return std::max(
          score::scaledPixels(24), fm.horizontalAdvance(channelRange(c.first, c.last())) + pad);
    };
    header.setDefaultSectionSize(
        cols.empty() ? score::scaledPixels(24) : width({cols.back().last()}));
    for(int i = 0; i < int(cols.size()); i++)
      header.resizeSection(
          i, cols[i].folded() ? width(cols[i]) : header.defaultSectionSize());
    const bool folds = foldSize(state.card[int(m_direction)]) > 0;
    header.setSectionsClickable(folds);
    header.viewport()->setCursor(folds ? Qt::PointingHandCursor : Qt::ArrowCursor);
  }

  void showColumn(int column)
  {
    // The range of the scroll bar follows the columns once they are laid out.
    updateGeometries();
    horizontalScrollBar()->setValue(horizontalHeader()->sectionPosition(column));
  }

  GridModel& gridModel() const noexcept { return *m_model; }

  int contentWidth() const { return horizontalHeader()->length(); }

protected:
  bool event(QEvent* e) override { return acceptDelete(e) || QTableView::event(e); }

  void mousePressEvent(QMouseEvent* e) override
  {
    const auto idx = indexAt(e->position().toPoint());
    m_pressUnfolded = false;
    if(e->button() == Qt::LeftButton && idx.isValid())
    {
      setCurrentIndex(idx);
      m_pressUnfolded = click(idx);
    }
    e->accept();
  }
  void mouseDoubleClickEvent(QMouseEvent* e) override
  {
    // Another channel is under the pointer since the first click.
    if(std::exchange(m_pressUnfolded, false))
      e->accept();
    else
      mousePressEvent(e);
  }

  void mouseMoveEvent(QMouseEvent* e) override
  {
    m_matrix.setHovered(m_direction, indexAt(e->position().toPoint()));
  }
  void leaveEvent(QEvent* e) override
  {
    m_matrix.setHovered(m_direction, {});
    QTableView::leaveEvent(e);
  }

  void wheelEvent(QWheelEvent* e) override
  {
    // With all the buses shown, a wheel that only turns one way goes sideways.
    if(verticalScrollBar()->maximum() == 0 && e->angleDelta().x() == 0)
      QApplication::sendEvent(horizontalScrollBar(), e);
    else
      QTableView::wheelEvent(e);
  }

  void keyPressEvent(QKeyEvent* e) override
  {
    if(const auto idx = currentIndex(); idx.isValid())
    {
      switch(e->key())
      {
        case Qt::Key_Space:
        case Qt::Key_Return:
        case Qt::Key_Enter:
          click(idx);
          e->accept();
          return;
        case Qt::Key_Delete:
        case Qt::Key_Backspace:
          m_matrix.clear(m_direction, idx.row());
          e->accept();
          return;
        case Qt::Key_Plus:
        case Qt::Key_Minus:
          m_matrix.setFoldOpen(m_direction, idx.column(), e->key() == Qt::Key_Plus);
          e->accept();
          return;
      }
    }
    QTableView::keyPressEvent(e);
  }

private:
  class Delegate final : public QStyledItemDelegate
  {
  public:
    explicit Delegate(RoutingGrid& g)
        : QStyledItemDelegate{&g}
        , m_grid{g}
    {
    }

    void paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& idx)
        const override
    {
      const auto& state = *m_grid.m_matrix.m_state;
      const auto d = m_grid.m_direction;
      const auto& pal = opt.palette;
      const auto column = state.columns[int(d)][idx.column()];
      p->save();
      p->setRenderHint(QPainter::Antialiasing);
      if(idx.row() == state.hoveredRow)
        p->fillRect(opt.rect, pal.color(QPalette::AlternateBase));
      if(idx.column() > 0 && column.first % 8 == 0)
      {
        p->setPen(QPen{pal.color(QPalette::Mid), 1.});
        p->drawLine(opt.rect.topLeft(), opt.rect.bottomLeft());
      }
      if(state.closed(d, column))
        p->setOpacity(0.5);

      const QRectF cell = QRectF(opt.rect).adjusted(2., 1.5, -1., -1.5);
      score::drawToggleCell(
          *p, cell, state.lit(d, idx.row(), column), idx.data().toString());
      if(state.offered(d, idx.row(), idx.column()) || (opt.state & QStyle::State_HasFocus))
      {
        p->setPen(QPen{
            opt.state & QStyle::State_HasFocus ? score::accent(pal)
                                               : pal.color(QPalette::Highlight),
            1.});
        p->setBrush(Qt::NoBrush);
        p->drawRoundedRect(cell, 1., 1.);
      }
      p->restore();
    }

  private:
    RoutingGrid& m_grid;
  };

  //! Returns whether it unfolded the column.
  bool click(const QModelIndex& idx)
  {
    const auto& state = *m_matrix.m_state;
    const auto column = state.columns[int(m_direction)][idx.column()];
    m_matrix.setCurrentBus(state.rows[idx.row()].bus);
    if(state.unfolds(m_direction, column))
    {
      m_matrix.setFoldOpen(m_direction, idx.column(), true);
      return true;
    }
    // The channels that the card lacks share a column: the one it is lit for.
    const auto routed = state.routed(m_direction, idx.row(), column);
    m_matrix.click(
        m_direction, idx.row(),
        column.folded() && !routed.empty() ? routed.front() : column.first);
    return false;
  }

  RoutingMatrix& m_matrix;
  GridModel* m_model{};
  Direction m_direction{};
  bool m_pressUnfolded{};
};

class RoutingBusTable final : public QTableView
{
public:
  explicit RoutingBusTable(RoutingMatrix& m)
      : QTableView{&m}
      , m_matrix{m}
      , m_model{new BusModel{*m.m_state, this}}
  {
    setupTable(*this);
    setModel(m_model);
    setItemDelegate(new Delegate{*this});
    setSelectionMode(QAbstractItemView::SingleSelection);
    setSelectionBehavior(QAbstractItemView::SelectRows);
    setEditTriggers(
        QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    horizontalHeader()->setSectionResizeMode(BusModel::Name, QHeaderView::Stretch);
    horizontalHeader()->setSectionResizeMode(BusModel::Channels, QHeaderView::Fixed);
  }

  BusModel& busModel() const noexcept { return *m_model; }

  int arrowWidth() const { return score::scaledPixels(14); }

protected:
  bool event(QEvent* e) override { return acceptDelete(e) || QTableView::event(e); }

  void mousePressEvent(QMouseEvent* e) override
  {
    const auto idx = indexAt(e->position().toPoint());
    if(e->button() == Qt::LeftButton && onArrow(idx, *e))
    {
      const int bus = m_matrix.m_state->rows[idx.row()].bus;
      m_matrix.setUnfolded(bus, !m_matrix.m_state->unfolded[bus]);
      e->accept();
      return;
    }
    QTableView::mousePressEvent(e);
  }
  void mouseDoubleClickEvent(QMouseEvent* e) override
  {
    if(onArrow(indexAt(e->position().toPoint()), *e))
      mousePressEvent(e);
    else
      QTableView::mouseDoubleClickEvent(e);
  }

  void keyPressEvent(QKeyEvent* e) override
  {
    if(const int bus = m_matrix.currentBus(); bus >= 0)
    {
      switch(e->key())
      {
        case Qt::Key_Left:
        case Qt::Key_Right:
          m_matrix.setUnfolded(bus, e->key() == Qt::Key_Right);
          e->accept();
          return;
        case Qt::Key_Delete:
        case Qt::Key_Backspace:
          m_matrix.removeCurrent();
          e->accept();
          return;
      }
    }
    QTableView::keyPressEvent(e);
  }

  void contextMenuEvent(QContextMenuEvent* e) override
  {
    const int bus = m_matrix.removableBus(
        e->reason() == QContextMenuEvent::Mouse ? indexAt(e->pos()) : currentIndex());
    if(bus < 0)
      return;
    QMenu menu;
    auto rename = menu.addAction(QObject::tr("Rename"));
    rename->setShortcut(Qt::Key_F2);
    auto remove = menu.addAction(QObject::tr("Remove"));
    remove->setShortcut(Qt::Key_Delete);
    const auto chosen = menu.exec(e->globalPos());
    if(chosen == rename)
      m_matrix.editName(bus);
    else if(chosen == remove)
      m_matrix.remove(bus);
  }

private:
  bool onArrow(const QModelIndex& idx, const QMouseEvent& e) const
  {
    return idx.isValid() && idx.column() == BusModel::Name
           && m_matrix.m_state->rows[idx.row()].channel == whole_bus
           && e.position().x() - visualRect(idx).x() < arrowWidth();
  }

  class Delegate final : public QStyledItemDelegate
  {
  public:
    explicit Delegate(RoutingBusTable& t)
        : QStyledItemDelegate{&t}
        , m_table{t}
    {
    }

    void paint(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& idx)
        const override
    {
      const auto& state = *m_table.m_matrix.m_state;
      QStyleOptionViewItem opt = option;
      if(idx.row() == state.hoveredRow && !(opt.state & QStyle::State_Selected))
        p->fillRect(opt.rect, opt.palette.color(QPalette::AlternateBase));
      if(idx.column() == BusModel::Name)
      {
        const auto [bus, ch] = state.rows[idx.row()];
        const int w = m_table.arrowWidth();
        QStyleOptionViewItem side = opt;
        side.rect.setWidth(ch == whole_bus ? w : 2 * w);
        if(opt.state & QStyle::State_Selected)
          p->fillRect(side.rect, opt.palette.color(QPalette::Highlight));
        if(ch == whole_bus)
        {
          side.state |= QStyle::State_Children;
          side.state.setFlag(QStyle::State_Open, state.unfolded[bus]);
          m_table.style()->drawPrimitive(
              QStyle::PE_IndicatorBranch, &side, p, &m_table);
        }
        opt.rect.setLeft(opt.rect.left() + (ch == whole_bus ? w : 2 * w));
      }
      QStyledItemDelegate::paint(p, opt, idx);
    }

    QWidget* createEditor(
        QWidget* parent, const QStyleOptionViewItem& opt,
        const QModelIndex& idx) const override
    {
      if(idx.column() == BusModel::Channels)
      {
        auto w = new QSpinBox{parent};
        w->setRange(1, max_bus_channels);
        w->setFrame(false);
        w->setButtonSymbols(QAbstractSpinBox::NoButtons);
        return w;
      }
      auto w = new ::State::AddressFragmentLineEdit{parent};
      auto& m = m_table.m_matrix;
      const int bus = m.m_state->rows[idx.row()].bus;
      connect(w, &QLineEdit::textChanged, &m, [&m, w, bus](const QString& t) {
        const auto problem = m.nameProblem ? m.nameProblem(bus, t) : QString{};
        score::setInputValidity(
            *w, problem.isEmpty() ? score::InputValidity::Valid
                                  : score::InputValidity::Invalid);
        if(problem.isEmpty())
          QToolTip::hideText();
        else if(w->isVisible())
          QToolTip::showText(w->mapToGlobal(QPoint{0, w->height() / 2}), problem, w);
      });
      return w;
    }

    void setEditorData(QWidget* editor, const QModelIndex& idx) const override
    {
      // An update of the buses leaves what is being typed, and the selection of
      // what is about to be.
      if(auto line = qobject_cast<QLineEdit*>(editor);
         line
         && (line->isModified()
             || (!line->text().isEmpty() && line->text() == idx.data(Qt::EditRole))))
        return;
      if(auto spin = qobject_cast<QSpinBox*>(editor))
        if(auto line = spin->findChild<QLineEdit*>(); line && line->isModified())
          return;
      QStyledItemDelegate::setEditorData(editor, idx);
    }

    void updateEditorGeometry(
        QWidget* editor, const QStyleOptionViewItem& opt,
        const QModelIndex& idx) const override
    {
      auto r = opt.rect;
      if(idx.column() == BusModel::Name)
        r.setLeft(r.left() + m_table.arrowWidth());
      editor->setGeometry(r);
    }

    void setModelData(
        QWidget* editor, QAbstractItemModel*, const QModelIndex& idx) const override
    {
      auto& m = m_table.m_matrix;
      const int bus = m.m_state->rows[idx.row()].bus;
      if(auto spin = qobject_cast<QSpinBox*>(editor))
      {
        spin->interpretText();
        auto s = m.m_state->buses[bus].settings;
        s.setChannels(spin->value());
        m.change(bus, s);
      }
      else if(auto line = qobject_cast<QLineEdit*>(editor))
      {
        m.rename(bus, line->text().trimmed());
      }
    }

  private:
    RoutingBusTable& m_table;
  };

  RoutingMatrix& m_matrix;
  BusModel* m_model{};
};

RoutingMatrix::RoutingMatrix(QWidget* parent)
    : QWidget{parent}
    , m_state{std::make_unique<RoutingState>()}
{
  m_table = new RoutingBusTable{*this};
  for(auto d : {Direction::FromCard, Direction::ToCard})
  {
    m_grids[int(d)] = new RoutingGrid{*this, d};
    m_titles[int(d)] = new QLabel{
        d == Direction::FromCard ? QObject::tr("Inputs") : QObject::tr("Outputs"), this};
    auto find = m_finds[int(d)] = new QLineEdit{this};
    find->setPlaceholderText(QObject::tr("Go to"));
    find->setMaxLength(4);
    find->setFixedWidth(score::scaledPixels(60));
    score::setHelp(find, QObject::tr("Type a channel of the sound card to go to it"));
    connect(find, &QLineEdit::returnPressed, this, [this, d, find] {
      bool ok{};
      const int channel = find->text().toInt(&ok);
      if(ok && channel >= 1 && channel <= cardChannels(d))
        showChannel(d, channel - 1);
      find->selectAll();
    });
  }

  auto lay = new QGridLayout{this};
  lay->setContentsMargins(0, 0, 0, 0);
  lay->setHorizontalSpacing(12);
  lay->setVerticalSpacing(2);
  for(int i : {0, 1})
  {
    auto top = new QHBoxLayout;
    top->addWidget(m_titles[i]);
    top->addWidget(m_finds[i]);
    top->addStretch(1);
    lay->addLayout(top, 0, 2 * i);
  }
  lay->addWidget(m_grids[0], 1, 0);
  lay->addWidget(m_table, 1, 1);
  lay->addWidget(m_grids[1], 1, 2);
  lay->setRowStretch(1, 1);

  auto buttons = new QHBoxLayout;
  buttons->setSpacing(0);
  auto add = [&](const QString& icon, const QString& help) {
    auto b = new QToolButton{this};
    b->setIcon(makeIcons(
        QStringLiteral(":/icons/%1_on.png").arg(icon),
        QStringLiteral(":/icons/%1_off.png").arg(icon),
        QStringLiteral(":/icons/%1_disabled.png").arg(icon)));
    b->setAutoRaise(true);
    b->setFocusPolicy(Qt::NoFocus);
    score::setHelp(b, help);
    buttons->addWidget(b);
    return b;
  };
  m_add = add(QStringLiteral("add"), QObject::tr("Add a bus"));
  m_remove = add(QStringLiteral("condition_remove"), QObject::tr("Remove the bus"));
  buttons->addStretch(1);
  lay->addLayout(buttons, 0, 1);
  connect(m_add, &QToolButton::clicked, this, [this] {
    // The name being typed is that of its bus, before the rows change.
    if(const auto w = QApplication::focusWidget(); w && m_table->isAncestorOf(w))
      m_table->setFocus();
    if(onAdd)
      onAdd();
  });
  connect(m_remove, &QToolButton::clicked, this, [this] { removeCurrent(); });

  // One list: the three views scroll together.
  const std::array<QTableView*, 3> views{m_grids[0], m_table, m_grids[1]};
  for(auto from : views)
    for(auto to : views)
      if(from != to)
        connect(
            from->verticalScrollBar(), &QScrollBar::valueChanged,
            to->verticalScrollBar(), &QScrollBar::setValue);
  m_grids[0]->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  connect(
      m_table->selectionModel(), &QItemSelectionModel::currentRowChanged, this,
      [this] { updateButtons(); });

  score::onSkinChange(this, [this, views] {
    for(auto v : views)
      setRowHeight(*v);
    for(auto g : m_grids)
      g->updateColumns();
    m_table->setColumnWidth(BusModel::Channels, score::scaledPixels(38));
    updateLayout();
  });
  updateButtons();
}

RoutingMatrix::~RoutingMatrix()
{
  // The views read the state: they go first.
  delete m_table;
  for(auto g : m_grids)
    delete g;
}

QTableView* RoutingMatrix::grid(Direction d) const noexcept
{
  return m_grids[int(d)];
}

int RoutingMatrix::cardChannels(Direction d) const noexcept
{
  return m_state->card[int(d)];
}

const std::vector<RoutingMatrix::Bus>& RoutingMatrix::buses() const noexcept
{
  return m_state->buses;
}

void RoutingMatrix::setCardChannels(int inputs, int outputs)
{
  const std::array card{std::max(inputs, 0), std::max(outputs, 0)};
  if(card == m_state->card)
    return;
  m_state->card = card;
  // Not the table: a name may be being typed there.
  rebuildGrids();
}

void RoutingMatrix::setOpenChannels(int inputs, int outputs)
{
  const std::array open{std::max(inputs, 0), std::max(outputs, 0)};
  if(open == m_state->open)
    return;
  m_state->open = open;
  for(auto g : m_grids)
  {
    g->horizontalHeader()->viewport()->update();
    g->viewport()->update();
  }
}

void RoutingMatrix::setBuses(std::vector<Bus> buses)
{
  for(auto& bus : buses)
    bus.settings.setChannels(std::max(bus.settings.channels, 1));

  auto& s = *m_state;
  auto previous = std::move(s.buses);
  const auto columns = s.columns;
  s.buses = std::move(buses);
  s.updateColumns();

  // A name being typed, the current cell and the scrolling stay, unless the
  // buses have another order.
  const auto moved = [&] {
    for(std::size_t i = 0; i < previous.size(); i++)
      if(previous[i].name != s.buses[i].name
         && ossia::any_of(
             previous, [&](const Bus& b) { return b.name == s.buses[i].name; }))
        return true;
    return false;
  };
  if(columns == s.columns && previous.size() == s.buses.size() && !moved()
     && std::equal(
         previous.begin(), previous.end(), s.buses.begin(),
         [](const Bus& a, const Bus& b) {
           return a.settings.channels == b.settings.channels;
         }))
  {
    for(auto g : m_grids)
      g->gridModel().updateAll();
    m_table->busModel().updateAll();
    updateButtons();
    updateLayout();
    return;
  }

  // Where each bus was.
  std::vector<int> now(previous.size(), -1);
  std::vector<bool> unfolded(s.buses.size());
  for(std::size_t i = 0; i < s.buses.size(); i++)
  {
    const auto it = ossia::find_if(
        previous, [&](const Bus& b) { return b.name == s.buses[i].name; });
    if(it == previous.end())
      continue;
    now[it - previous.begin()] = int(i);
    unfolded[i] = s.unfolded[it - previous.begin()];
  }
  s.unfolded = std::move(unfolded);
  for(auto& row : s.rows)
    row.bus = now[row.bus];
  s.columns = columns;
  rebuild();
}

void RoutingMatrix::rebuild()
{
  const auto idx = m_table->currentIndex();
  const auto row = ossia::valid_index(idx.row(), m_state->rows)
                       ? m_state->rows[idx.row()]
                       : RoutingState::Row{-1, whole_bus};
  // The editor that a channel count was typed in goes away with its focus.
  const auto focused = QApplication::focusWidget();
  const bool editing = focused && m_table->isAncestorOf(focused);
  m_table->busModel().reset([&] { rebuildGrids(); });
  setCurrentCell(*m_table, m_state->rowOf(row.bus, row.channel), idx.column());
  if(editing)
    m_table->setFocus();
  updateButtons();
}

void RoutingMatrix::rebuildGrids()
{
  auto& s = *m_state;

  // The current cells stay on the same channels.
  struct Cell
  {
    RoutingState::Row row{-1, whole_bus};
    int channel{-1};
  };
  std::array<Cell, 2> cells;
  for(int i : {0, 1})
  {
    const auto idx = m_grids[i]->currentIndex();
    if(ossia::valid_index(idx.row(), s.rows)
       && ossia::valid_index(idx.column(), s.columns[i]))
      cells[i] = {s.rows[idx.row()], s.columns[i][idx.column()].first};
  }

  m_grids[0]->gridModel().reset([&] {
    m_grids[1]->gridModel().reset([&] {
      s.updateColumns();
      s.updateRows();
      s.hoveredRow = -1;
      s.hoveredColumn = {-1, -1};
    });
  });
  for(auto g : m_grids)
    g->updateColumns();

  for(auto d : {Direction::FromCard, Direction::ToCard})
  {
    const auto& [row, channel] = cells[int(d)];
    setCurrentCell(
        *m_grids[int(d)], s.rowOf(row.bus, row.channel), s.columnOf(d, channel));
  }
  updateLayout();
}

int RoutingMatrix::currentBus() const
{
  const auto idx = m_table->currentIndex();
  return ossia::valid_index(idx.row(), m_state->rows) ? m_state->rows[idx.row()].bus : -1;
}

void RoutingMatrix::setCurrentBus(int bus)
{
  if(bus >= 0 && bus == currentBus())
    return;
  const auto it = ossia::find_if(m_state->rows, [bus](const RoutingState::Row& r) {
    return r.bus == bus && r.channel == whole_bus;
  });
  m_table->setCurrentIndex(
      it != m_state->rows.end()
          ? m_table->model()->index(int(it - m_state->rows.begin()), BusModel::Name)
          : QModelIndex{});
}

void RoutingMatrix::editName(int bus)
{
  setCurrentBus(-1);
  setCurrentBus(bus);
  if(const auto idx = m_table->currentIndex();
     idx.isValid() && (idx.flags() & Qt::ItemIsEditable))
  {
    m_table->setFocus();
    m_table->edit(idx);
  }
}

void RoutingMatrix::setUnfolded(int bus, bool b)
{
  if(!ossia::valid_index(bus, m_state->unfolded) || m_state->unfolded[bus] == b)
    return;
  const int scroll = m_table->verticalScrollBar()->value();
  m_state->unfolded[bus] = b;
  setCurrentBus(bus);
  rebuild();
  m_table->verticalScrollBar()->setValue(scroll);
}

void RoutingMatrix::setFoldOpen(Direction d, int column, bool open)
{
  auto& s = *m_state;
  const int fold = s.foldOf(d, column);
  if(fold < 0 || s.openFolds[int(d)][fold] == open)
    return;
  const int scroll = m_table->verticalScrollBar()->value();
  const int first = fold * foldSize(s.card[int(d)]);
  s.openFolds[int(d)][fold] = open;
  rebuildGrids();
  m_table->verticalScrollBar()->setValue(scroll);
  m_grids[int(d)]->showColumn(s.columnOf(d, first));
}

void RoutingMatrix::showRoutes(int bus)
{
  if(!ossia::valid_index(bus, m_state->buses))
    return;
  for(auto d : {Direction::FromCard, Direction::ToCard})
  {
    const auto& m = RoutingState::mapping(m_state->buses[bus].settings, d);
    const auto& cols = m_state->columns[int(d)];
    const auto it = ossia::find_if(cols, [&](const auto& c) {
      return ossia::any_of(m, [&c](int to) { return c.contains(to); });
    });
    if(it != cols.end())
      m_grids[int(d)]->showColumn(int(it - cols.begin()));
  }
}

void RoutingMatrix::showChannel(Direction d, int channel)
{
  if(channel < 0 || channel >= m_state->card[int(d)])
    return;
  setFoldOpen(d, m_state->columnOf(d, channel), true);
  const int column = m_state->columnOf(d, channel);
  auto& grid = *m_grids[int(d)];
  setCurrentCell(grid, m_state->rowOf(std::max(currentBus(), 0), whole_bus), column);
  grid.showColumn(column);
  grid.setFocus();
}

void RoutingMatrix::click(Direction d, int row, int channel)
{
  if(!ossia::valid_index(row, m_state->rows) || channel < 0)
    return;
  const auto [bus, ch] = m_state->rows[row];
  const int card = m_state->card[int(d)];
  auto s = m_state->buses[bus].settings;
  auto& m = RoutingState::mapping(s, d);
  if(m_state->lit(d, row, {channel}))
  {
    // Inside what a whole bus covers, the click moves it.
    const auto start = ossia::find_if(m, [](int to) { return to >= 0; });
    if(ch != whole_bus || channel >= card || *start == channel)
    {
      clear(d, row);
      return;
    }
  }
  if(channel >= card)
    return;
  if(ch == whole_bus)
    for(int i = 0; i < int(m.size()); i++)
      m[i] = channel + i < card ? channel + i : unrouted;
  else
    m[ch] = channel;
  change(bus, s);
}

void RoutingMatrix::clear(Direction d, int row)
{
  if(!ossia::valid_index(row, m_state->rows))
    return;
  const auto [bus, ch] = m_state->rows[row];
  auto s = m_state->buses[bus].settings;
  auto& m = RoutingState::mapping(s, d);
  if(ch == whole_bus)
    std::ranges::fill(m, unrouted);
  else
    m[ch] = unrouted;
  change(bus, s);
}

void RoutingMatrix::change(int bus, const BusSettings& s)
{
  if(s == m_state->buses[bus].settings)
    return;
  if(onChange)
  {
    onChange(bus, s);
    return;
  }
  auto buses = m_state->buses;
  buses[bus].settings = s;
  setBuses(std::move(buses));
}

void RoutingMatrix::rename(int bus, const QString& name)
{
  const auto& current = m_state->buses[bus].name;
  if(name == lastPart(current) || (nameProblem && !nameProblem(bus, name).isEmpty()))
    return;
  if(onRename)
    onRename(bus, name);
}

void RoutingMatrix::removeCurrent()
{
  remove(removableBus(m_table->currentIndex()));
}

int RoutingMatrix::removableBus(const QModelIndex& idx) const
{
  if(!ossia::valid_index(idx.row(), m_state->rows))
    return -1;
  const auto [bus, ch] = m_state->rows[idx.row()];
  return ch == whole_bus && !m_state->buses[bus].permanent ? bus : -1;
}

void RoutingMatrix::remove(int bus)
{
  if(onRemove && ossia::valid_index(bus, m_state->buses)
     && !m_state->buses[bus].permanent)
    onRemove(bus);
}

void RoutingMatrix::setHovered(Direction d, const QModelIndex& idx)
{
  auto& s = *m_state;
  const int row = idx.isValid() ? idx.row() : -1;
  const int column = idx.isValid() ? idx.column() : -1;
  const int previous = std::exchange(s.hoveredColumn[int(d)], column);
  if(std::exchange(s.hoveredRow, row) == row && previous == column)
    return;
  auto model = m_grids[int(d)]->model();
  for(int c : {previous, column})
    if(c >= 0 && c < model->columnCount())
      model->headerDataChanged(Qt::Horizontal, c, c);
  m_table->viewport()->update();
  for(auto g : m_grids)
    g->viewport()->update();
}

void RoutingMatrix::updateButtons()
{
  if(!m_remove)
    return;
  m_remove->setEnabled(removableBus(m_table->currentIndex()) >= 0);
}

void RoutingMatrix::updateLayout()
{
  if(!m_table || !m_grids[1])
    return;
  const int bar = m_grids[1]->verticalScrollBar()->sizeHint().width();
  for(int i : {0, 1})
  {
    const bool any = !m_state->columns[i].empty();
    m_grids[i]->setVisible(any);
    m_titles[i]->setVisible(any);
    m_finds[i]->setVisible(any && foldSize(m_state->card[i]) > 0);
    m_grids[i]->setMaximumWidth(m_grids[i]->contentWidth() + (i == 1 ? bar : 0));
    static_cast<QGridLayout*>(layout())->setColumnStretch(
        2 * i, m_grids[i]->contentWidth());
  }
  m_table->setMinimumWidth(score::scaledPixels(140));
  m_table->setMaximumWidth(score::scaledPixels(260));
  updateGeometry();

  // The same height for the three, or the last rows would not line up.
  layout()->activate();
  bool scrolls = false;
  for(auto g : m_grids)
    scrolls |= !g->isHidden() && g->contentWidth() > g->viewport()->width();
  for(QTableView* v : {(QTableView*)m_grids[0], (QTableView*)m_table, (QTableView*)m_grids[1]})
    v->setHorizontalScrollBarPolicy(
        scrolls ? Qt::ScrollBarAlwaysOn : Qt::ScrollBarAlwaysOff);
}

QSize RoutingMatrix::sizeHint() const
{
  int w = score::scaledPixels(180);
  for(auto g : m_grids)
    if(!g->isHidden())
      w += g->contentWidth() + 12;
  w += m_grids[1]->verticalScrollBar()->sizeHint().width();
  const int rows = std::max(int(m_state->rows.size()), 1);
  const int h = m_titles[0]->sizeHint().height() + score::scaledPixels(26)
                + m_table->horizontalHeader()->sizeHint().height()
                + rows * m_table->verticalHeader()->defaultSectionSize();
  return {w, h};
}

void RoutingMatrix::showEvent(QShowEvent* e)
{
  QWidget::showEvent(e);
  updateLayout();
  showRoutes(std::max(currentBus(), 0));
}

void RoutingMatrix::resizeEvent(QResizeEvent* e)
{
  QWidget::resizeEvent(e);
  updateLayout();
}
}
