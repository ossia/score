#include "BusDialog.hpp"

#include <State/Widgets/AddressFragmentLineEdit.hpp>

#include <Audio/AudioDevice.hpp>

#include <score/graphics/widgets/QGraphicsToggleGrid.hpp>
#include <score/model/Skin.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/ApplicationStyle.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/SignalUtils.hpp>
#include <score/widgets/ValidationPalette.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QAbstractListModel>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStyledItemDelegate>

#include <algorithm>
#include <array>

namespace Audio
{
namespace
{
bool isSeparator(QChar c)
{
  return c == QLatin1Char(',') || c == QLatin1Char(';');
}

bool isDash(QChar c)
{
  return c == QLatin1Char('-') || c == QChar{0x2013};
}

std::optional<int> readChannel(QStringView text)
{
  bool ok{};
  const int c = text.trimmed().toInt(&ok);
  if(!ok || c < 1 || c > max_bus_channels)
    return std::nullopt;
  return c - 1;
}

//! Channels that follow each other from the first one, all of them connected.
bool isRun(const ossia::int_vector& m)
{
  for(int i = 0; i < int(m.size()); i++)
    if(m[i] == unrouted || m[i] != m[0] + i)
      return false;
  return !m.empty();
}

void trim(ossia::int_vector& m)
{
  while(!m.empty() && m.back() == unrouted)
    m.pop_back();
}
}

QString channelsText(const ossia::int_vector& m)
{
  QStringList res;
  const int n = int(m.size());
  for(int i = 0, end = 0; i < n; i = end)
  {
    end = i + 1;
    if(m[i] == unrouted)
    {
      res.push_back(QStringLiteral("-"));
      continue;
    }
    const int step = end < n && m[end] != unrouted ? m[end] - m[i] : 0;
    if(step == 1 || step == -1)
      while(end < n && m[end] != unrouted && m[end] == m[end - 1] + step)
        end++;
    res.push_back(
        end - i == 1 ? QString::number(m[i] + 1)
                     : QStringLiteral("%1–%2").arg(m[i] + 1).arg(m[end - 1] + 1));
  }
  return res.join(QStringLiteral(", "));
}

std::optional<ossia::int_vector> readChannels(QStringView text)
{
  ossia::int_vector res;
  text = text.trimmed();
  while(!text.isEmpty())
  {
    const auto sep = std::find_if(text.begin(), text.end(), isSeparator);
    const auto part = text.first(sep - text.begin()).trimmed();
    text = sep == text.end() ? QStringView{}
                             : text.sliced(sep - text.begin() + 1).trimmed();

    if(part.size() == 1 && isDash(part[0]))
    {
      res.push_back(unrouted);
    }
    else
    {
      const auto dash = std::find_if(part.begin(), part.end(), isDash);
      const auto first = readChannel(part.first(dash - part.begin()));
      const auto last
          = dash == part.end() ? first : readChannel(part.sliced(dash - part.begin() + 1));
      if(!first || !last)
        return std::nullopt;
      const int step = *last < *first ? -1 : 1;
      for(int c = *first; c != *last + step; c += step)
        res.push_back(c);
    }
    if(int(res.size()) > max_bus_channels)
      return std::nullopt;
  }
  return res;
}

namespace
{
//! The channels of the card on one side, and those of the bus.
struct PickerState
{
  bool input{};
  int card{};
  int open{};
  int busChannels{2};
  //! Those of the bus, up to the last one that is connected.
  ossia::int_vector channels;
  //! For each channel of the card, the other buses that use it.
  std::vector<QString> taken;

  //! The channels that the whole bus takes from there.
  ossia::int_vector runFrom(int first) const
  {
    const int end = std::min(first + busChannels, first < card ? card : max_bus_channels);
    ossia::int_vector res;
    res.reserve(std::max(end - first, 0));
    for(int c = first; c < end; c++)
      res.push_back(c);
    return res;
  }

  QString cardName(int channel) const
  {
    return input ? QObject::tr("Input %1").arg(channel + 1)
                 : QObject::tr("Output %1").arg(channel + 1);
  }
};

class MapModel final : public QAbstractListModel
{
public:
  MapModel(const PickerState& s, QObject* parent)
      : QAbstractListModel{parent}
      , m_state{s}
  {
  }

  int rowCount(const QModelIndex& parent) const override
  {
    return parent.isValid() ? 0 : m_state.card;
  }

  QVariant data(const QModelIndex& index, int role) const override
  {
    if(!index.isValid())
      return {};
    const int c = index.row();
    switch(role)
    {
      case Qt::DisplayRole:
        return QString::number(c + 1);
      case Qt::CheckStateRole:
        return ossia::contains(m_state.channels, c) ? Qt::Checked : Qt::Unchecked;
      case Qt::ToolTipRole:
      case Qt::AccessibleTextRole: {
        auto res = m_state.cardName(c);
        for(int i = 0; i < int(m_state.channels.size()); i++)
          if(m_state.channels[i] == c)
            res += '\n' + QObject::tr("Channel %1 of this bus").arg(i + 1);
        if(!m_state.taken[c].isEmpty())
          res += '\n' + QObject::tr("Used by %1").arg(m_state.taken[c]);
        if(c >= m_state.open)
          res += '\n' + QObject::tr("Not open on the sound card");
        return res;
      }
    }
    return {};
  }

  Qt::ItemFlags flags(const QModelIndex& index) const override
  {
    return index.isValid() ? Qt::ItemIsEnabled : Qt::NoItemFlags;
  }

  void setCard(PickerState& s, int card, int open)
  {
    beginResetModel();
    s.card = card;
    s.open = open;
    s.taken.assign(card, {});
    endResetModel();
  }

private:
  const PickerState& m_state;
};

//! The channels of the card, numbered, in rows of 8, 16 or 32.
class ChannelMap final : public QListView
{
public:
  ChannelMap(const PickerState& s, QWidget* parent)
      : QListView{parent}
      , model{new MapModel{s, this}}
      , m_state{s}
  {
    setModel(model);
    setItemDelegate(new Delegate{*this});
    setFlow(QListView::LeftToRight);
    setWrapping(true);
    setResizeMode(QListView::Adjust);
    setUniformItemSizes(true);
    setSelectionMode(QAbstractItemView::NoSelection);
    setEditTriggers(QAbstractItemView::NoEditTriggers);
    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setFrameShape(QFrame::NoFrame);
    setMouseTracking(true);
    // What it does can be typed: Tab goes from a field to the next.
    setFocusPolicy(Qt::ClickFocus);
  }

  std::function<void(int)> onConnect;
  std::function<void(int)> onToggle;
  std::function<void()> onClear;

  int firstConnected() const
  {
    const auto& m = m_state.channels;
    const auto it = ossia::find_if(m, [](int c) { return c != unrouted; });
    return it != m.end() ? *it : -1;
  }

  bool isShown(int c) const
  {
    const int y = c / m_columns * gridSize().height() - verticalScrollBar()->value();
    return y >= 0 && y + gridSize().height() <= viewport()->height();
  }

  void showChannel(int c)
  {
    if(c >= 0 && c < m_state.card && !isShown(c))
      verticalScrollBar()->setValue(
          (c / m_columns - 1) * gridSize().height());
  }

  QSize sizeHint() const override
  {
    const int columns = m_state.card > 8 ? 16 : 8;
    const int rows = std::clamp((m_state.card + columns - 1) / columns, 1, 16);
    return {columns * cellWidth() + barWidth(), rows * cellHeight()};
  }
  QSize minimumSizeHint() const override
  {
    const int rows = std::clamp((m_state.card + 7) / 8, 1, 3);
    return {8 * cellWidth() + barWidth(), rows * cellHeight()};
  }

  MapModel* const model{};

protected:
  void resizeEvent(QResizeEvent* e) override
  {
    const int columns = m_columns;
    const int h = std::max(gridSize().height(), 1);
    const int top = (verticalScrollBar()->value() + h - 1) / h * m_columns;
    const int first = firstConnected();
    const bool shown = first >= 0 && isShown(first);
    updateCells();
    QListView::resizeEvent(e);
    if(columns != m_columns || shown)
    {
      // The range of the scroll bar follows the cells once they are laid out.
      doItemsLayout();
      if(columns != m_columns)
        verticalScrollBar()->setValue(top / m_columns * gridSize().height());
      if(shown)
        showChannel(first);
    }
  }

  bool event(QEvent* e) override
  {
    // Delete also removes the selected objects of the score.
    if(e->type() == QEvent::ShortcutOverride)
    {
      const int key = static_cast<QKeyEvent*>(e)->key();
      if(key == Qt::Key_Delete || key == Qt::Key_Backspace || key == Qt::Key_Space)
      {
        e->accept();
        return true;
      }
    }
    return QListView::event(e);
  }

  void mousePressEvent(QMouseEvent* e) override
  {
    e->accept();
    const auto idx = indexAt(e->position().toPoint());
    if(e->button() != Qt::LeftButton || !idx.isValid())
      return;
    setCurrentIndex(idx);
    m_dragged = -1;
    if(e->modifiers() & Qt::ControlModifier)
    {
      onToggle(idx.row());
    }
    else
    {
      m_dragged = idx.row();
      click(idx.row());
    }
  }
  void mouseMoveEvent(QMouseEvent* e) override
  {
    const auto idx = indexAt(e->position().toPoint());
    setHovered(idx.isValid() ? idx.row() : -1);
    if(m_dragged >= 0 && idx.isValid() && idx.row() != m_dragged)
    {
      m_dragged = idx.row();
      onConnect(m_dragged);
    }
  }
  void mouseReleaseEvent(QMouseEvent* e) override
  {
    m_dragged = -1;
    e->accept();
  }
  // The second press would undo the first one.
  void mouseDoubleClickEvent(QMouseEvent* e) override { e->accept(); }
  void leaveEvent(QEvent* e) override
  {
    setHovered(-1);
    QListView::leaveEvent(e);
  }

  void keyPressEvent(QKeyEvent* e) override
  {
    const auto idx = currentIndex();
    switch(e->key())
    {
      case Qt::Key_Space:
        if(idx.isValid())
        {
          if(e->modifiers() & Qt::ControlModifier)
            onToggle(idx.row());
          else
            click(idx.row());
        }
        e->accept();
        return;
      case Qt::Key_Delete:
      case Qt::Key_Backspace:
        onClear();
        e->accept();
        return;
    }
    QListView::keyPressEvent(e);
  }

private:
  class Delegate final : public QStyledItemDelegate
  {
  public:
    explicit Delegate(ChannelMap& m)
        : QStyledItemDelegate{&m}
        , m_map{m}
    {
    }

    void paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& idx)
        const override
    {
      const auto& state = m_map.m_state;
      const auto& pal = opt.palette;
      const int c = idx.row();
      const bool on = ossia::contains(state.channels, c);
      const QRectF cell = QRectF(opt.rect).adjusted(1., 1., -1., -1.);
      p->save();
      p->setRenderHint(QPainter::Antialiasing);
      if(c >= state.open)
        p->setOpacity(0.5);
      score::drawToggleCell(*p, cell, on, {});
      p->setFont(opt.font);
      p->setPen(on ? QColor{Qt::black} : pal.color(QPalette::Text));
      p->drawText(cell, Qt::AlignCenter, QString::number(c + 1));
      if(!state.taken[c].isEmpty())
        p->fillRect(
            QRectF{cell.left(), cell.bottom() - 2., cell.width(), 2.},
            on ? QColor{Qt::black} : score::accent(pal));
      if(m_map.offered(c) || (opt.state & QStyle::State_HasFocus))
      {
        p->setPen(QPen{
            opt.state & QStyle::State_HasFocus ? score::accent(pal)
                                               : pal.color(QPalette::Highlight),
            1.});
        p->setBrush(Qt::NoBrush);
        p->drawRoundedRect(cell.adjusted(0.5, 0.5, -0.5, -0.5), 1., 1.);
      }
      p->restore();
    }

    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override
    {
      return m_map.gridSize();
    }

  private:
    ChannelMap& m_map;
  };

  int cellWidth() const
  {
    return fontMetrics().horizontalAdvance(QStringLiteral("0000"))
           + score::scaledPixels(6);
  }
  int cellHeight() const { return fontMetrics().height() + score::scaledPixels(5); }
  int barWidth() const { return verticalScrollBar()->sizeHint().width() + 1; }

  bool offered(int c) const
  {
    return m_hovered >= 0 && c >= m_hovered && c < m_hovered + m_state.busChannels;
  }

  void setHovered(int c)
  {
    if(std::exchange(m_hovered, c) != c)
      viewport()->update();
  }

  void click(int c)
  {
    if(m_state.channels == m_state.runFrom(c))
      onClear();
    else
      onConnect(c);
  }

  void updateCells()
  {
    const int available = contentsRect().width() - barWidth();
    m_columns = 4;
    for(int n : {32, 16, 8})
    {
      if(available >= n * cellWidth())
      {
        m_columns = n;
        break;
      }
    }
    const int width = std::min(available / m_columns, 2 * cellWidth());
    const QSize cell{std::max(width, 1), cellHeight()};
    // Exactly that many fit.
    const int left = std::max(available - m_columns * cell.width(), 0);
    if(viewportMargins().right() != left)
      setViewportMargins(0, 0, left, 0);
    if(gridSize() != cell)
      setGridSize(cell);
    verticalScrollBar()->setSingleStep(cell.height());
  }

  const PickerState& m_state;
  int m_columns{16};
  int m_hovered{-1};
  int m_dragged{-1};
};
}

//! The inputs or the outputs of a bus: a field, what is wrong with it, and a map.
class ChannelPicker final : public QWidget
{
public:
  ChannelPicker(bool input, QWidget* parent)
      : QWidget{parent}
      , m_field{new QLineEdit{this}}
      , m_status{new QLabel{this}}
      , m_map{new ChannelMap{m_state, this}}
  {
    m_state.input = input;
    const auto name = input ? QStringLiteral("inputs") : QStringLiteral("outputs");
    m_field->setObjectName(name);
    m_map->setObjectName(name);
    m_status->setObjectName(name);
    m_field->setClearButtonEnabled(true);
    auto title = new QLabel{input ? QObject::tr("&Inputs") : QObject::tr("O&utputs"), this};
    title->setBuddy(m_field);

    auto lay = new QGridLayout{this};
    lay->setContentsMargins(0, 0, 0, 0);
    lay->addWidget(title, 0, 0);
    lay->addWidget(m_field, 0, 1);
    lay->addWidget(m_status, 1, 0, 1, 2);
    lay->addWidget(m_map, 2, 0, 1, 2);
    lay->setColumnStretch(1, 1);
    lay->setRowStretch(2, 1);
    m_status->setMinimumHeight(m_status->fontMetrics().height());
    m_status->setTextInteractionFlags(Qt::LinksAccessibleByMouse);

    score::setHelp(
        m_field, {},
        QObject::tr("Channels of the sound card\nType the first one, such as 9, to "
                    "connect the whole bus from there. Type 1-8, 12 to choose each of "
                    "them, and - for a channel that is not connected."));
    score::setHelp(
        m_map, {},
        QObject::tr("Channels of the sound card\nClick one to connect the whole bus "
                    "from there, click it again to disconnect. Ctrl+click adds or "
                    "removes one channel. The underlined ones are used by another bus, "
                    "the dimmed ones are not open on the sound card."));

    connect(m_field, &QLineEdit::textEdited, this, [this](const QString& t) { type(t); });
    connect(m_field, &QLineEdit::editingFinished, this, [this] {
      if(m_valid)
        updateText();
    });
    connect(m_status, &QLabel::linkActivated, this, [this] {
      set(m_state.runFrom(m_state.card - m_state.busChannels));
    });
    m_map->onConnect = [this](int c) { set(m_state.runFrom(c)); };
    m_map->onToggle = [this](int c) { toggle(c); };
    m_map->onClear = [this] { set({}); };
  }

  //! Called when the user changes the channels.
  std::function<void()> onChange;

  const ossia::int_vector& channels() const noexcept { return m_state.channels; }
  bool valid() const noexcept { return m_valid; }

  void setCard(int card, int open)
  {
    m_map->model->setCard(m_state, card, open);
    m_map->setVisible(card > 0);
    m_map->updateGeometry();
    m_field->setPlaceholderText(
        card > 0          ? QObject::tr("None, or 1-8, 12")
        : m_state.input ? QObject::tr("The sound card has no inputs")
                          : QObject::tr("The sound card has no outputs"));
    updateStatus();
  }

  void setTaken(const std::vector<Bus>& buses)
  {
    auto& taken = m_state.taken;
    taken.assign(m_state.card, {});
    for(const auto& bus : buses)
    {
      auto used = m_state.input ? bus.settings.inputs : bus.settings.outputs;
      ossia::remove_duplicates(used);
      const auto name = bus.address.path.join(QLatin1Char('/'));
      for(int c : used)
        if(ossia::valid_index(c, taken))
          taken[c] += taken[c].isEmpty() ? name : QStringLiteral(", ") + name;
    }
    m_map->viewport()->update();
  }

  void load(ossia::int_vector channels, int busChannels)
  {
    m_state.busChannels = busChannels;
    m_state.channels = std::move(channels);
    trim(m_state.channels);
    updateText();
    updateStatus();
  }

  //! The bus has that many channels: a run of all of them goes on up to the
  //! last channel of the card, the channels added to others are not connected.
  void resizeBus(int busChannels)
  {
    auto& m = m_state.channels;
    const bool run = isRun(m) && int(m.size()) == m_state.busChannels;
    m_state.busChannels = busChannels;
    if(int(m.size()) > busChannels)
      m.resize(busChannels);
    else if(run && !m.empty())
      while(int(m.size()) < busChannels && m.back() + 1 < m_state.card)
        m.push_back(m.back() + 1);
    trim(m);
    m_valid = true;
    updateText();
    updateStatus();
  }

  //! The same, for a bus that a field made larger or smaller.
  void setBusChannels(int busChannels)
  {
    if(m_state.busChannels == busChannels)
      return;
    m_state.busChannels = busChannels;
    if(!m_field->hasFocus())
      updateText();
    updateStatus();
  }

  void showFirst() { m_map->showChannel(m_map->firstConnected()); }

private:
  void set(ossia::int_vector m)
  {
    m_state.channels = std::move(m);
    trim(m_state.channels);
    m_valid = true;
    if(onChange)
      onChange();
    updateText();
    updateStatus();
  }

  void toggle(int c)
  {
    auto m = m_state.channels;
    if(ossia::contains(m, c))
      std::replace(m.begin(), m.end(), c, unrouted);
    else if(auto free = ossia::find(m, unrouted); free != m.end())
      *free = c;
    else if(int(m.size()) < max_bus_channels)
      m.push_back(c);
    set(std::move(m));
  }

  void type(const QString& text)
  {
    auto m = readChannels(text);
    m_valid = bool(m);
    if(m)
    {
      const bool first = m->size() == 1 && m->front() != unrouted
                         && !ossia::any_of(text, isSeparator);
      m_state.channels = first ? m_state.runFrom(m->front()) : std::move(*m);
      trim(m_state.channels);
    }
    if(onChange)
      onChange();
    updateStatus();
    showFirst();
  }

  void updateText()
  {
    auto text = channelsText(m_state.channels);
    // Alone, it would be read as where the whole bus starts.
    if(m_state.channels.size() == 1 && m_state.busChannels > 1)
      text += QStringLiteral(", -");
    if(m_field->text() != text)
      m_field->setText(text);
  }

  void updateStatus()
  {
    score::setInputValidity(
        *m_field, m_valid ? score::InputValidity::Valid : score::InputValidity::Invalid);
    m_status->setText(status());
    m_map->viewport()->update();
  }

  QString status() const
  {
    const auto& [input, card, open, busChannels, m, taken] = m_state;
    if(!m_valid)
      return QObject::tr("Type channels such as 1-8, 12");
    if(m.empty())
      return {};
    const int last = *std::max_element(m.begin(), m.end());
    if(last >= card && card > 0)
      return input ? QObject::tr("The sound card has %1 inputs").arg(card)
                   : QObject::tr("The sound card has %1 outputs").arg(card);
    if(last >= card)
      return input ? QObject::tr("The sound card has no inputs")
                   : QObject::tr("The sound card has no outputs");
    const int connected
        = int(ossia::count_if(m, [](int c) { return c != unrouted; }));
    if(connected < busChannels)
    {
      auto res = QObject::tr("%1 of %2 channels connected").arg(connected).arg(busChannels);
      if(isRun(m) && last == card - 1 && busChannels <= card)
        res += QStringLiteral(". <a href=\"fit\">%1</a>")
                   .arg(QObject::tr("Start at %1 to fit").arg(card - busChannels + 1));
      return res;
    }
    if(last >= open)
      return QObject::tr("Not all open on the sound card");
    return {};
  }

  PickerState m_state;
  QLineEdit* m_field{};
  QLabel* m_status{};
  ChannelMap* m_map{};
  bool m_valid{true};
};

BusDialog::BusDialog(
    const Device::AddressSettings& addr, bool adding, const Dataflow::AudioDevice& dev,
    std::vector<Bus> buses, QWidget* parent)
    : Device::AddressDialog{parent}
    , m_device{dev}
    , m_buses{std::move(buses)}
    , m_original{addr}
    , m_name{new State::AddressFragmentLineEdit{this}}
    , m_nameProblem{new QLabel{this}}
    , m_channels{new QSpinBox{this}}
    , m_inputs{new ChannelPicker{true, this}}
    , m_outputs{new ChannelPicker{false, this}}
    , m_buttons{new QDialogButtonBox{QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this}}
    , m_adding{adding}
    // A channel of the card has a name and a gain only.
    , m_bus{adding || isBus(addr.extendedAttributes)}
{
  setWindowTitle(adding ? tr("Add bus") : tr("Edit bus"));

  auto form = new QFormLayout;
  form->addRow(tr("&Name"), m_name);
  form->addRow(tr("&Channels"), m_channels);
  auto pickers = new QHBoxLayout;
  pickers->setSpacing(score::scaledPixels(16));
  pickers->addWidget(m_inputs, 1);
  pickers->addWidget(m_outputs, 1);
  auto lay = new QVBoxLayout{this};
  lay->addLayout(form);
  lay->addLayout(pickers, 1);
  auto bottom = new QHBoxLayout;
  bottom->addWidget(m_nameProblem, 1);
  bottom->addWidget(m_buttons);
  lay->addLayout(bottom);
  m_nameProblem->setObjectName(QStringLiteral("nameProblem"));
  m_nameProblem->setWordWrap(true);

  m_channels->setRange(1, max_bus_channels);
  // Typing 12 over 8 does not go through 1, which would drop the channels.
  m_channels->setKeyboardTracking(false);
  m_channels->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
  m_channels->setEnabled(m_bus);
  m_inputs->setVisible(m_bus);
  m_outputs->setVisible(m_bus);

  const auto settings = readBus(addr.extendedAttributes);
  const auto [in, out] = routableChannels();
  const auto [openIn, openOut] = openChannels();
  m_asked = settings.channels;
  m_name->setText(addr.name);
  m_channels->setValue(settings.channels);
  m_inputs->setCard(in, openIn);
  m_outputs->setCard(out, openOut);
  m_inputs->load(settings.inputs, settings.channels);
  m_outputs->load(settings.outputs, settings.channels);
  updateTaken();

  connect(m_buttons, &QDialogButtonBox::accepted, this, [this] {
    m_channels->interpretText();
    accept();
  });
  connect(m_buttons, &QDialogButtonBox::rejected, this, &BusDialog::reject);
  connect(m_name, &QLineEdit::textChanged, this, [this] { updateButtons(); });
  connect(m_channels, SignalUtils::QSpinBox_valueChanged_int(), this, [this](int n) {
    m_asked = n;
    m_inputs->resizeBus(n);
    m_outputs->resizeBus(n);
    updateButtons();
  });
  for(auto picker : {m_inputs, m_outputs})
    picker->onChange = [this] {
      updateChannels();
      updateButtons();
    };
  if(adding)
    proposeName();
  updateButtons();
}

int BusDialog::channels() const
{
  return std::max(
      {m_asked, int(m_inputs->channels().size()), int(m_outputs->channels().size())});
}

void BusDialog::proposeName()
{
  const auto base = m_original.name;
  auto name = base;
  for(int i = 1; !nameProblem(name).isEmpty() && i < 1000; i++)
    name = QStringLiteral("%1.%2").arg(base).arg(i);
  m_name->setText(name);
  m_name->selectAll();
}

void BusDialog::updateChannels()
{
  const int n = channels();
  const QSignalBlocker block{m_channels};
  m_channels->setValue(n);
  m_inputs->setBusChannels(n);
  m_outputs->setBusChannels(n);
}

void BusDialog::updateTaken()
{
  auto others = m_buses;
  if(!m_adding)
    ossia::remove_erase_if(
        others, [this](const Bus& b) { return b.address.path == m_address.path; });
  m_inputs->setTaken(others);
  m_outputs->setTaken(others);
}

QString BusDialog::nameProblem(const QString& name) const
{
  const auto current = m_adding ? QString{} : m_original.name;
  if(!name.isEmpty() && name == current)
    return {};
  if(auto problem = m_device.busNameProblem(name, m_parentPath, current);
     !problem.isEmpty())
    return problem;

  // The device does not have the buses of the document when no sound card is open.
  const auto path = m_parentPath + QStringList{name};
  const bool used = ossia::any_of(m_buses, [&path](const Bus& bus) {
    return bus.address.path.first(std::min(path.size(), bus.address.path.size())) == path;
  });
  return used ? tr("This name is already used") : QString{};
}

void BusDialog::updateButtons()
{
  const auto problem = nameProblem(m_name->text().trimmed());
  const bool ok = problem.isEmpty();
  m_nameProblem->setText(problem);
  score::setInputValidity(
      *m_name, ok ? score::InputValidity::Valid : score::InputValidity::Invalid);
  m_buttons->button(QDialogButtonBox::Ok)
      ->setEnabled(ok && m_inputs->valid() && m_outputs->valid());
}

void BusDialog::setAddress(const State::Address& address)
{
  m_address = address;
  m_parentPath = address.path;
  if(!m_parentPath.isEmpty())
    m_parentPath.removeLast();
  m_name->setEnabled(m_device.canRenameNode(address));
  updateTaken();
  updateButtons();
}

void BusDialog::setParentAddress(const State::Address& address)
{
  m_parentPath = address.path;
  if(m_adding)
    proposeName();
  updateButtons();
}

Device::AddressSettings BusDialog::getSettings() const
{
  auto addr = m_original;
  addr.name = m_name->text().trimmed();
  if(m_bus)
    describeBus(addr, {channels(), m_inputs->channels(), m_outputs->channels()});
  return addr;
}

void BusDialog::showEvent(QShowEvent* e)
{
  if(!e->spontaneous())
  {
    // Before its position is chosen, and with room for the title bar.
    const auto area = screen()->availableSize();
    resize(sizeHint().boundedTo({area.width() * 19 / 20, area.height() * 17 / 20}));
  }
  Device::AddressDialog::showEvent(e);
  m_inputs->showFirst();
  m_outputs->showFirst();
}
}
