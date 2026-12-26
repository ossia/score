#include "LayerView.hpp"

#include <Process/Dataflow/NodeItem.hpp>
#include <Process/Dataflow/NodeItemGeometry.hpp>
#include <Process/Dataflow/PortFactory.hpp>
#include <Process/Dataflow/PortItem.hpp>
#include <Process/Monitoring/ModeSwitch.hpp>
#include <Process/Monitoring/Paint.hpp>
#include <Process/ProcessContext.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/graphics/widgets/QGraphicsCombo.hpp>
#include <score/model/Skin.hpp>
#include <score/tools/Bind.hpp>

#include <ossia/math/safe_math.hpp>

#include <QApplication>
#include <QClipboard>
#include <QFileInfo>
#include <QGraphicsScene>
#include <QGraphicsSceneHoverEvent>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsTextItem>
#include <QGraphicsView>
#include <QKeyEvent>
#include <QMimeData>
#include <QPaintEngine>
#include <QMessageBox>
#include <QPainter>
#include <QScrollBar>
#include <QStyleOptionGraphicsItem>
#include <QTextCursor>
#include <QTextDocument>
#include <QTimer>

#include <Process/Dataflow/WidgetInlets.hpp>

#include <Dataset/Commands/Commands.hpp>
#include <Dataset/Model.hpp>
#include <Dataset/TableEdit.hpp>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Dataset::LayerView)

namespace Dataset
{
namespace M = Process::Monitoring;

/**
 * @brief The text typed in a cell of Rows, over it.
 *
 * Enter, Tab, Shift+Tab, the up and down arrows commit and move; Escape
 * cancels; the focus going elsewhere commits. Those keys are taken before
 * the score's shortcuts and the scene's focus chain.
 */
class CellEditor final : public QGraphicsTextItem
{
public:
  using Finish = std::function<void(int how, int rows, int columns)>;
  explicit CellEditor(QGraphicsItem* parent)
      : QGraphicsTextItem{parent}
  {
    setTextInteractionFlags(Qt::TextEditorInteraction);
    document()->setDocumentMargin(1.);
    setFont(M::smallFont());
    setDefaultTextColor(M::textColor());
    setZValue(80.);
  }

  Finish onFinish;
  bool done{};

  void finish(int how, int rows, int columns)
  {
    if(done)
      return;
    done = true;
    if(onFinish)
      onFinish(how, rows, columns);
  }

private:
  void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
      override
  {
    const auto& skin = score::Skin::instance();
    const QRectF r = boundingRect();
    painter->fillRect(r, M::background());
    painter->setPen(QPen{skin.Base2.color(), 1.});
    painter->setBrush(Qt::NoBrush);
    painter->drawRect(r.adjusted(0.5, 0.5, -0.5, -0.5));
    // Without the dashed frame QGraphicsTextItem draws around what has the
    // focus: the frame is the one above
    QStyleOptionGraphicsItem o{*option};
    o.state &= ~(QStyle::State_Selected | QStyle::State_HasFocus);
    QGraphicsTextItem::paint(painter, &o, widget);
  }

  bool sceneEvent(QEvent* e) override
  {
    if(e->type() == QEvent::ShortcutOverride || e->type() == QEvent::KeyPress)
    {
      const auto& k = static_cast<QKeyEvent&>(*e);
      const bool shift = k.modifiers() & Qt::ShiftModifier;
      int how = 1, rows = 0, columns = 0;
      switch(k.key())
      {
        case Qt::Key_Return:
        case Qt::Key_Enter:
          rows = shift ? -1 : 1;
          break;
        case Qt::Key_Tab:
          columns = shift ? -1 : 1;
          break;
        case Qt::Key_Backtab:
          columns = -1;
          break;
        case Qt::Key_Up:
          rows = -1;
          break;
        case Qt::Key_Down:
          rows = 1;
          break;
        case Qt::Key_Escape:
          how = 0;
          break;
        default:
          return QGraphicsTextItem::sceneEvent(e);
      }
      e->accept();
      if(e->type() == QEvent::KeyPress)
        finish(how, rows, columns);
      return true;
    }
    return QGraphicsTextItem::sceneEvent(e);
  }

  void focusOutEvent(QFocusEvent* e) override
  {
    QGraphicsTextItem::focusOutEvent(e);
    // A dialog or a menu over the window: the edit goes on after it
    switch(e->reason())
    {
      case Qt::ActiveWindowFocusReason:
      case Qt::PopupFocusReason:
      case Qt::MenuBarFocusReason:
        return;
      default:
        finish(2, 0, 0);
    }
  }
};
LayerView::LayerView(
    const ProcessModel& m, const Process::Context& ctx, QGraphicsItem* parent)
    : Process::LayerView{parent}
    , m_model{m}
    , m_context{ctx}
    , m_inNode{parent && parent->type() == Process::NodeItem::Type}
{
  setFlag(ItemClipsToShape, true);
  // Moved in its slot by the start offset: what stays in the visible part
  // follows
  setFlag(ItemSendsGeometryChanges, true);
  setAcceptHoverEvents(true);

  // The mode switch: the combo box of the monitoring views
  const auto makeSwitch = [this](QStringList entries, int value) {
    auto* c = new score::QGraphicsCombo{std::move(entries), this};
    c->setRect(QRectF{0., 0., 0., Process::ModeSwitch::height});
    c->setFont(Process::ModeSwitch::font());
    c->init();
    c->setValue(value);
    c->setZValue(50.);
    return c;
  };
  m_mode = makeSwitch(
      {tr("Curves"), tr("Strip"), tr("Changes"), tr("Rows")},
      Reading{m_model.viewMode(), m_model.stripDelta()}.index());
  // Shown in the help panel when hovered, once rather than on every cell
  m_mode->setToolTip(
      tr("Curves too low for their lanes are shown as Strip.\nIn Rows, double-click "
         "a cell to edit it. Ctrl+C, Ctrl+V, Ctrl+D (fill down) and Delete also work."));

  connect(m_mode, &score::QGraphicsCombo::sliderReleased, this, [this] {
    const auto r = Reading::at(std::clamp(m_mode->value(), 0, Reading::count - 1));
    if(r != Reading{m_model.viewMode(), m_model.stripDelta()})
      CommandDispatcher<>{m_context.commandStack}.submit(new SetReading{m_model, r});
  });
  const auto readingChanged = [this] {
    if(m_model.viewMode() != ViewMode::Rows)
      clearCellSelection();
    m_mode->setValue(Reading{m_model.viewMode(), m_model.stripDelta()}.index());
    updateSwitches();
    placePorts();
    update();
  };
  con(m_model, &ProcessModel::viewModeChanged, this, readingChanged);
  con(m_model, &ProcessModel::stripDeltaChanged, this, readingChanged);
  con(m_model, &ProcessModel::playheadChanged, this, [this] {
    if(currentLayout().shown == ViewMode::Rows)
      update();
  });
  const auto repaint = [this] { update(); };
  con(m_model, &ProcessModel::interpolationChanged, this, repaint);
  con(m_model, &ProcessModel::missingChanged, this, repaint);
  con(m_model.maxGap(), &Process::ControlInlet::valueChanged, this, repaint);
  con(m_model, &ProcessModel::streamMissesChanged, this, repaint);
  con(m_model, &ProcessModel::sourceChanged, this, repaint);

  m_noticeTimer = new QTimer{this};
  m_noticeTimer->setSingleShot(true);
  m_noticeTimer->setInterval(5000);
  connect(m_noticeTimer, &QTimer::timeout, this, [this] {
    m_notice.clear();
    update();
  });
  m_confirmEmbed = [] {
    return QMessageBox::question(
               qApp->activeWindow(), tr("Embed data"),
               tr("Embed a copy in the document to edit it? The file is not changed."))
           == QMessageBox::Yes;
  };

  rebuild();
}

LayerView::~LayerView() = default;

void LayerView::rebuild()
{
  // The rows where they play: on the calendar when the time scale is
  auto src = viewSource(m_model);
  src.calendar = m_model.calendar();
  m_data.build(src);
  rebuildPorts();
  updateSwitches();
  clampSelection();
  update();
}

DataView::Options LayerView::options() const
{
  DataView::Options o;
  o.mode = m_model.viewMode();
  o.delta = m_model.stripDelta();
  o.visible = visibleRect();
  const double left = o.visible.left();
  o.chipWidth = m_mode && m_mode->isVisible()
                    ? m_mode->pos().x() + m_mode->boundingRect().width() - left
                    : 0.;
  o.name = QFileInfo{m_model.source()}.fileName();
  o.misses = m_model.streamMisses();
  o.notice = m_notice;
  if(hasCellSelection())
  {
    o.rowsTop = m_top;
    o.selection = m_sel;
  }
  if(m_inNode)
  {
    o.rightMargin
        = DataView::portColumn + (m_portColumns - 1) * Process::NodeItemGeometry::PortSpacing;
    o.bottomMargin = Process::NodeItemGeometry::ResizeCornerSize;
    int extra = 0;
    for(auto* outlet : m_model.outlets())
    {
      const int id = outlet->id().val();
      extra += ProcessModel::isExtraOutlet(id);
    }
    o.extraOutlets = extra;
  }
  return o;
}

DataView::Emit LayerView::playback() const noexcept
{
  return {
      m_model.interpolation(), m_model.missing(),
      ossia::convert<int>(m_model.maxGap().value())};
}

DataView::Playhead LayerView::playhead() const noexcept
{
  return {
      .row = m_model.playheadRow(),
      .groupFirst = m_model.playedFirst(),
      .groupLast = m_model.playedLast(),
      .lastRow = m_model.lastPlayedRow()};
}

DataView::Layout LayerView::currentLayout() const
{
  return m_data.layout(boundingRect(), options());
}

QRectF LayerView::visibleRect() const
{
  QRectF b = boundingRect();
  for(auto* p = parentItem(); p; p = p->parentItem())
    if(p->flags() & ItemClipsChildrenToShape)
    {
      const QRectF clipped = b & mapRectFromItem(p, p->boundingRect());
      if(clipped.width() > 0.)
        b = clipped;
      break;
    }
  auto* s = scene();
  if(!s)
    return b;
  for(auto* v : s->views())
  {
    if(!v->isVisible())
      continue;
    const QRectF shown
        = mapFromScene(v->mapToScene(v->viewport()->rect()).boundingRect()).boundingRect();
    const double l = std::max(b.left(), shown.left());
    const double r = std::min(b.right(), shown.right());
    if(r > l)
      return QRectF{l, b.top(), r - l, b.height()};
  }
  return b;
}

void LayerView::watchView() const
{
  auto* s = scene();
  if(!s || s->views().isEmpty())
    return;
  auto* v = s->views().front();
  if(v == m_view.data())
    return;
  if(m_view)
    QObject::disconnect(m_view->horizontalScrollBar(), nullptr, this, nullptr);
  m_view = v;
  auto* self = const_cast<LayerView*>(this);
  connect(v->horizontalScrollBar(), &QScrollBar::valueChanged, self, [self] {
    self->updateSwitches();
    self->placeEditor();
    self->update();
  });
}

std::vector<double> LayerView::grid(double left, double right) const
{
  std::vector<double> g;
  if(m_grid)
    m_grid(left, right, g);
  return g;
}

void LayerView::setScale(double pxPerNs, double periodPx)
{
  if(pxPerNs == m_map.pxPerNs && periodPx == m_map.periodPx)
    return;
  m_map.pxPerNs = pxPerNs;
  m_map.periodPx = periodPx;
  update();
}

void LayerView::setGrid(Grid g)
{
  m_grid = std::move(g);
  update();
}

void LayerView::setMessage(const QString& msg)
{
  if(msg == m_message)
    return;
  m_message = msg;
  updateSwitches();
  update();
}

void LayerView::heightChanged(qreal)
{
  updateSwitches();
  placePorts();
  clampSelection();
  placeEditor();
}

void LayerView::widthChanged(qreal)
{
  updateSwitches();
  placePorts();
  clampSelection();
  placeEditor();
}

QVariant LayerView::itemChange(GraphicsItemChange change, const QVariant& value)
{
  if(change == ItemPositionHasChanged)
  {
    updateSwitches();
    placeEditor();
    update();
  }
  return Process::LayerView::itemChange(change, value);
}

void LayerView::updateSwitches()
{
  using MS = Process::ModeSwitch;
  watchView();
  const QRectF vis = visibleRect();
  const QPointF at{vis.left() + (m_inNode ? 2. : 4.), MS::position.y()};
  const bool show = m_message.isEmpty() && m_data.laneCount() > 0
                    && MS::fits(vis.width(), height(), m_mode->boundingRect().width());
  m_mode->setPos(at);
  m_mode->setVisible(show);
}

void LayerView::rebuildPorts()
{
  if(!m_inNode)
    return;
  for(auto* p : m_ports)
    delete p;
  m_ports.clear();

  auto& factories = m_context.app.interfaces<Process::PortFactoryList>();
  m_ports.reserve(m_model.outlets().size());
  for(auto* outlet : m_model.outlets())
  {
    auto* f = factories.get(outlet->concreteKey());
    if(!f)
      continue;
    auto* item = f->makePortItem(*outlet, m_context, this, this);
    item->setZValue(60.);
    m_ports.push_back(item);
  }
  placePorts();
}

int LayerView::portPositions(const DataView::Layout& l, std::vector<QPointF>& out) const
{
  out.clear();
  const auto& outlets = m_model.outlets();
  const std::size_t n = std::min(m_ports.size(), outlets.size());
  constexpr double pitch = Process::NodeItemGeometry::PortSpacing;
  constexpr double corner = Process::NodeItemGeometry::ResizeCornerSize;
  // Clear of the node's resize corner
  const double lowest = height() - corner - Dataflow::PortItem::hitRadius;
  const double x = width() - DataView::portColumn / 2.;

  // Each at its lane, the extra ones under the lanes
  int lane = 0, extra = 0;
  bool apart = true;
  for(std::size_t i = 0; i < n; i++)
  {
    const int id = outlets[i]->id().val();
    double y{};
    if(ProcessModel::isExtraOutlet(id))
      y = l.footer.top() + 4. + (extra++ + 0.5) * DataView::extraOutletHeight;
    else if(lane < int(l.lanes.size()))
      y = l.lanes[lane++].rect.center().y();
    else
      y = l.body.top() + (lane++ + 0.5) * DataView::extraOutletHeight;
    apart = apart && y <= lowest && (out.empty() || y - out.back().y() >= pitch - 0.01);
    out.emplace_back(x, y);
  }
  if(apart)
    return 1;

  // Lanes too low for that: in columns from the right, each down from the
  // top of the lanes, score's port spacing apart. Short of room, half of the
  // node is columns of outlets, their spacing down to where their hit
  // circles would meet; then more columns, up to the node's width.
  constexpr double closest = 2. * Dataflow::PortItem::hitRadius + 1.;
  const double top = l.body.top() + pitch / 2.;
  const double height = std::max(0., lowest - top);
  const auto rowsAt = [&](double step) { return int(std::floor(height / step)) + 1; };
  const auto columnsFor = [&](int perColumn) { return int((n + perColumn - 1) / perColumn); };
  const int half = std::max(1, int((width() / 2. - DataView::portColumn) / pitch) + 1);
  const int all = std::max(1, int((width() - 2. * DataView::portColumn) / pitch) + 1);
  int columns = columnsFor(rowsAt(pitch));
  double step = pitch;
  if(columns > half)
  {
    columns = std::min(columnsFor(rowsAt(closest)), all);
    columns = std::max(columns, half);
    const int perColumn = int((n + columns - 1) / columns);
    step = perColumn > 1 ? std::clamp(height / (perColumn - 1), 0., pitch) : pitch;
  }
  const int perColumn = std::max(1, int((n + columns - 1) / columns));
  for(std::size_t i = 0; i < n; i++)
    out[i] = QPointF{
        x - double(int(i) / perColumn) * pitch, top + double(int(i) % perColumn) * step};
  return std::max(columns, 1);
}

void LayerView::placePorts()
{
  if(!m_inNode || m_ports.empty())
    return;
  // The columns decide how wide the data is, which does not move the lanes
  // up or down: placed for one column, then for the columns it needs
  m_portColumns = 1;
  std::vector<QPointF> at;
  m_portColumns = portPositions(currentLayout(), at);
  if(m_portColumns > 1)
    portPositions(currentLayout(), at);
  const QPointF c = Dataflow::PortItem::portCenter();
  for(std::size_t i = 0; i < at.size(); i++)
    m_ports[i]->setPos(at[i] - c);
  update();
}

void LayerView::hoverMoveEvent(QGraphicsSceneHoverEvent* event)
{
  const QRectF b = boundingRect();
  const auto o = options();
  std::vector<double> g;
  if(m_grid)
    m_grid(event->pos().x() - 1., event->pos().x() + 1., g);
  QString tip
      = m_message.isEmpty()
            ? m_data.describe(event->pos(), b, o, m_map, playback(), g, playhead())
            : QString{};
  int64_t row{};
  int column{};
  if(!tip.isEmpty() && m_model.stream() && cellAt(event->pos(), row, column))
    tip += QChar('\n') + streamedReadOnlyText();
  setToolTip(tip);
  Process::LayerView::hoverMoveEvent(event);
}

void LayerView::paint_impl(QPainter* painter) const
{
  // A device that cannot be painted on, as a GL viewport where GL is not
  // supported: every call would only warn, thousands a frame for a table of
  // hundreds of columns
  if(!painter->isActive())
    return;
  auto& p = *painter;
  const QRectF bounds = boundingRect();
  // The clip is the shape of the item, all of it: zoomed in, a layer is wider
  // than its view by a factor of a billion, and past the range of the view's
  // scroll bars its mapping of the viewport to the scene is wrong. What is
  // drawn is bounded by the device painted on: the window's backing store,
  // or an image.
  QRectF exposed = p.hasClipping() ? p.clipBoundingRect().intersected(bounds) : bounds;
  const QPaintDevice* target = p.paintEngine() ? p.paintEngine()->paintDevice() : p.device();
  if(target)
  {
    bool invertible{};
    const QTransform toItem = p.deviceTransform().inverted(&invertible);
    if(invertible)
    {
      const double dpr = std::max(1., target->devicePixelRatioF());
      exposed = exposed.intersected(
          toItem.mapRect(QRectF{0., 0., target->width() * dpr, target->height() * dpr}));
    }
  }
  if(exposed.isEmpty())
    return;
  watchView();

  if(!m_message.isEmpty())
  {
    const auto& skin = score::Skin::instance();
    p.setFont(skin.Medium10Pt);
    p.setPen(
        m_model.status() == ProcessModel::Status::Error ? skin.Warn1.main.pen_cosmetic
                                                        : skin.Gray.main.pen_cosmetic);
    p.drawText(
        bounds.adjusted(4., 4., -4., -4.), Qt::AlignCenter | Qt::TextWordWrap, m_message);
    return;
  }

  // No playhead: the timeline draws its own over the layer
  m_gridScratch.clear();
  if(m_grid)
    m_grid(exposed.left(), exposed.right(), m_gridScratch);
  m_data.paint(p, bounds, exposed, options(), m_map, playback(), m_gridScratch, playhead());
}

QGraphicsTextItem* LayerView::cellEditor() const noexcept
{
  return m_editor;
}

void LayerView::setEmbedConfirmation(std::function<bool()> f)
{
  m_confirmEmbed = std::move(f);
}

void LayerView::showNotice(const QString& s)
{
  m_notice = s;
  m_noticeTimer->start();
  update();
}

bool LayerView::cellAt(QPointF pos, int64_t& row, int& column) const
{
  if(!m_message.isEmpty())
    return false;
  return m_data.rowsCellAt(currentLayout(), playhead(), pos, row, column);
}

QPointF LayerView::cellCenter(int64_t row, int column) const
{
  const QRectF r = m_data.rowsCellRect(currentLayout(), playhead(), row, column);
  return r.isEmpty() ? QPointF{} : r.center();
}

void LayerView::selectCell(int64_t row, int column, bool extend)
{
  const auto l = currentLayout();
  if(l.shown != ViewMode::Rows || column < 0 || column >= std::ssize(l.columns)
     || !m_data.hasRows())
    return;
  const auto& span = m_data.span();
  row = std::clamp(row, span.first, span.last);
  if(!hasCellSelection())
  {
    // From here on the table stays where it is
    m_top = m_data.rowsShown(l, playhead()).first;
    extend = false;
  }
  if(extend)
  {
    m_sel.row1 = row;
    m_sel.col1 = column;
  }
  else
  {
    m_sel
        = {.row0 = row,
           .row1 = row,
           .col0 = column,
           .col1 = column,
           .row = row,
           .col = column};
  }
  setFlag(ItemIsFocusable, true);
  // Typing in a cell edits it; the view gives such an item the Tab key
  setFlag(ItemAcceptsInputMethod, true);
  if(!m_editor)
    setFocus(Qt::MouseFocusReason);
  reveal(row);
  update();
}

void LayerView::clearCellSelection()
{
  if(m_editor)
    finishEdit(Finish::Cancel, 0, 0);
  if(!hasCellSelection())
    return;
  m_sel = {};
  m_top = -1;
  m_dragging = false;
  if(hasFocus())
    clearFocus();
  setFlag(ItemAcceptsInputMethod, false);
  setFlag(ItemIsFocusable, false);
  update();
}

void LayerView::clampSelection()
{
  if(!hasCellSelection())
    return;
  const auto l = currentLayout();
  if(l.shown != ViewMode::Rows || l.columns.empty() || !m_data.hasRows()
     || !m_message.isEmpty())
  {
    clearCellSelection();
    return;
  }
  const auto& span = m_data.span();
  const int last = int(l.columns.size()) - 1;
  for(int64_t* r : {&m_sel.row0, &m_sel.row1, &m_sel.row})
    *r = std::clamp(*r, span.first, span.last);
  for(int* c : {&m_sel.col0, &m_sel.col1, &m_sel.col})
    *c = std::clamp(*c, 0, last);
}

void LayerView::reveal(int64_t row)
{
  const auto l = currentLayout();
  const int n = std::max(1, m_data.rowsFullyShown(l));
  if(row < m_top)
    m_top = row;
  else if(row >= m_top + n)
    m_top = row - n + 1;
}

void LayerView::moveCell(int64_t rows, int columns, bool extend)
{
  const auto l = currentLayout();
  if(!hasCellSelection() || l.columns.empty())
    return;
  const auto& span = m_data.span();
  const int last = int(l.columns.size()) - 1;
  if(extend)
  {
    m_sel.row1 = std::clamp(m_sel.row1 + rows, span.first, span.last);
    m_sel.col1 = std::clamp(m_sel.col1 + columns, 0, last);
    reveal(m_sel.row1);
  }
  else
  {
    const int64_t r = std::clamp(m_sel.row + rows, span.first, span.last);
    const int c = std::clamp(m_sel.col + columns, 0, last);
    m_sel = {.row0 = r, .row1 = r, .col0 = c, .col1 = c, .row = r, .col = c};
    reveal(r);
  }
  update();
}

bool LayerView::handlesKey(const QKeyEvent& e) const noexcept
{
  const auto mods = e.modifiers() & ~Qt::KeypadModifier;
  if(e.matches(QKeySequence::Copy) || e.matches(QKeySequence::Paste)
     || e.matches(QKeySequence::Cut))
    return true;
  if(mods == Qt::ControlModifier && e.key() == Qt::Key_D)
    return true;
  switch(e.key())
  {
    case Qt::Key_Up:
    case Qt::Key_Down:
    case Qt::Key_Left:
    case Qt::Key_Right:
    case Qt::Key_PageUp:
    case Qt::Key_PageDown:
    case Qt::Key_Tab:
    case Qt::Key_Backtab:
    case Qt::Key_Return:
    case Qt::Key_Enter:
    case Qt::Key_F2:
    case Qt::Key_Escape:
    case Qt::Key_Delete:
    case Qt::Key_Backspace:
      return (mods & ~Qt::ShiftModifier) == Qt::NoModifier;
    case Qt::Key_Home:
    case Qt::Key_End:
      return mods == Qt::ControlModifier;
    default:
      break;
  }
  // Typing starts an edit. Not the space bar: it plays.
  const QString t = e.text();
  return (mods & ~Qt::ShiftModifier) == Qt::NoModifier && !t.isEmpty() && t[0].isPrint()
         && !t[0].isSpace();
}

void LayerView::cellKey(const QKeyEvent& e)
{
  const bool shift = e.modifiers() & Qt::ShiftModifier;
  if(e.matches(QKeySequence::Copy))
    return copyCells();
  if(e.matches(QKeySequence::Cut))
  {
    copyCells();
    return clearCells();
  }
  if(e.matches(QKeySequence::Paste))
    return pasteCells();
  if((e.modifiers() & ~Qt::KeypadModifier) == Qt::ControlModifier
     && e.key() == Qt::Key_D)
    return fillDown();
  const int page = std::max(1, m_data.rowsFullyShown(currentLayout()) - 1);
  switch(e.key())
  {
    case Qt::Key_Up:
      return moveCell(-1, 0, shift);
    case Qt::Key_Down:
      return moveCell(1, 0, shift);
    case Qt::Key_Left:
      return moveCell(0, -1, shift);
    case Qt::Key_Right:
      return moveCell(0, 1, shift);
    case Qt::Key_PageUp:
      return moveCell(-page, 0, shift);
    case Qt::Key_PageDown:
      return moveCell(page, 0, shift);
    case Qt::Key_Home:
      return moveCell(m_data.span().first - m_sel.row, 0, false);
    case Qt::Key_End:
      return moveCell(m_data.span().last - m_sel.row, 0, false);
    case Qt::Key_Tab:
      return moveCell(0, shift ? -1 : 1, false);
    case Qt::Key_Backtab:
      return moveCell(0, -1, false);
    case Qt::Key_Return:
    case Qt::Key_Enter:
    case Qt::Key_F2:
      return startEdit(nullptr);
    case Qt::Key_Escape:
      return clearCellSelection();
    case Qt::Key_Delete:
    case Qt::Key_Backspace:
      return clearCells();
    default: {
      const QString t = e.text();
      return startEdit(&t);
    }
  }
}

bool LayerView::sceneEvent(QEvent* event)
{
  // Before the score's shortcuts, and before the scene's Tab focus chain
  if(hasCellSelection() && !m_editor
     && (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress))
  {
    const auto& k = static_cast<QKeyEvent&>(*event);
    if(handlesKey(k))
    {
      event->accept();
      if(event->type() == QEvent::KeyPress)
        cellKey(k);
      return true;
    }
  }
  return Process::LayerView::sceneEvent(event);
}

void LayerView::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
  int64_t row{};
  int column{};
  if(event->button() == Qt::LeftButton && cellAt(event->pos(), row, column))
  {
    Process::LayerView::mousePressEvent(event);
    selectCell(row, column, event->modifiers() & Qt::ShiftModifier);
    m_dragging = true;
    return;
  }
  clearCellSelection();
  Process::LayerView::mousePressEvent(event);
}

void LayerView::mouseMoveEvent(QGraphicsSceneMouseEvent* event)
{
  if(!m_dragging || !hasCellSelection())
    return Process::LayerView::mouseMoveEvent(event);
  // Out of the cells: the nearest one
  const auto l = currentLayout();
  const auto [top, count] = m_data.rowsShown(l, playhead());
  const double y0 = l.body.top() + DataView::rowHeight;
  const auto& span = m_data.span();
  const int64_t last
      = std::min(span.last, top + std::max(0, m_data.rowsFullyShown(l) - 1));
  const int64_t row = std::clamp(
      top + int64_t(std::floor((event->pos().y() - y0) / DataView::rowHeight)),
      std::max(span.first, top), std::max(span.first, last));
  int column = 0;
  for(std::size_t i = 0; i < l.columns.size(); i++)
    if(event->pos().x() >= l.columns[i].rect.left())
      column = int(i);
  if(row != m_sel.row1 || column != m_sel.col1)
  {
    m_sel.row1 = row;
    m_sel.col1 = column;
    update();
  }
  event->accept();
}

void LayerView::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
  m_dragging = false;
  Process::LayerView::mouseReleaseEvent(event);
}

void LayerView::mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event)
{
  int64_t row{};
  int column{};
  if(event->button() == Qt::LeftButton && cellAt(event->pos(), row, column))
  {
    selectCell(row, column);
    startEdit(nullptr);
    event->accept();
    return;
  }
  Process::LayerView::mouseDoubleClickEvent(event);
}

void LayerView::focusOutEvent(QFocusEvent* event)
{
  Process::LayerView::focusOutEvent(event);
  switch(event->reason())
  {
    case Qt::ActiveWindowFocusReason:
    case Qt::PopupFocusReason:
    case Qt::MenuBarFocusReason:
      return;
    default:
      break;
  }
  // Once the focus has settled: still on the cells or their editor, they
  // stay selected
  QTimer::singleShot(0, this, [this] {
    auto* s = scene();
    if(!s || !s->isActive())
      return;
    auto* f = s->focusItem();
    if(f == this || (m_editor && f == m_editor))
      return;
    clearCellSelection();
  });
}

void LayerView::startEdit(const QString* typed)
{
  if(!hasCellSelection() || m_editor)
    return;
  if(m_model.stream())
    return showNotice(streamedReadOnlyText());
  const auto& t = m_model.table();
  const auto l = currentLayout();
  if(!t || m_sel.col < 0 || m_sel.col >= std::ssize(l.columns))
    return;
  // The edit is of the current cell only
  m_sel.row0 = m_sel.row1 = m_sel.row;
  m_sel.col0 = m_sel.col1 = m_sel.col;
  reveal(m_sel.row);

  const auto& col = l.columns[m_sel.col];
  const auto [column, k] = m_data.cellSource(col.lane, col.component);
  m_editor = new CellEditor{this};
  {
    // Aligned as the cells of its column
    QTextOption opt = m_editor->document()->defaultTextOption();
    opt.setAlignment(
        m_data.rowAlignment(std::size_t(col.lane)) & Qt::AlignHorizontal_Mask);
    opt.setWrapMode(QTextOption::NoWrap);
    m_editor->document()->setDefaultTextOption(opt);
  }
  m_editor->setPlainText(typed ? *typed : cellEditText(*t, column, k, m_sel.row));
  m_editor->onFinish = [this](int how, int rows, int columns) {
    finishEdit(Finish(how), rows, columns);
  };
  placeEditor();
  QTextCursor c = m_editor->textCursor();
  if(typed)
    c.movePosition(QTextCursor::End);
  else
    c.select(QTextCursor::Document);
  m_editor->setTextCursor(c);
  m_editor->setFocus(Qt::OtherFocusReason);
  update();
}

void LayerView::placeEditor()
{
  if(!m_editor)
    return;
  const QRectF r
      = m_data.rowsCellRect(currentLayout(), playhead(), m_sel.row, m_sel.col);
  if(r.isEmpty())
  {
    m_editor->hide();
    return;
  }
  const double h = m_editor->boundingRect().height();
  m_editor->setTextWidth(std::max(40., r.width()));
  m_editor->setPos(r.left(), r.center().y() - h / 2.);
  m_editor->show();
}

void LayerView::finishEdit(Finish how, int rows, int columns)
{
  auto* ed = m_editor;
  if(!ed)
    return;
  if(how != Finish::Cancel)
  {
    QString text = ed->toPlainText();
    text.replace(QChar('\n'), QChar(' '));
    if(!commitText(text) && how == Finish::Commit)
    {
      // Still being typed: what is wrong can be fixed
      ed->done = false;
      ed->setFocus(Qt::OtherFocusReason);
      QTextCursor c = ed->textCursor();
      c.select(QTextCursor::Document);
      ed->setTextCursor(c);
      return;
    }
  }
  m_editor = nullptr;
  ed->onFinish = {};
  ed->hide();
  ed->deleteLater();
  if(hasCellSelection())
  {
    setFocus(Qt::OtherFocusReason);
    if(rows != 0 || columns != 0)
      moveCell(rows, columns, false);
  }
  update();
}

bool LayerView::commitText(const QString& text)
{
  const auto& t = m_model.table();
  const auto l = currentLayout();
  if(!t || m_sel.col < 0 || m_sel.col >= std::ssize(l.columns))
    return false;
  const auto& col = l.columns[m_sel.col];
  const auto [column, k] = m_data.cellSource(col.lane, col.component);
  // Unchanged: no step in the history
  if(text == cellEditText(*t, column, k, m_sel.row))
    return true;

  const int columns[]{column};
  CellRange range = cellsOf(*t, m_sel.row, 1, columns);
  if(range.columns.empty())
    return false;
  const auto& info = t->columns[column];
  QString error;
  if(k >= 0)
  {
    const auto f = parseComponent(*t, column, text, error);
    if(!f)
    {
      showNotice(error);
      return false;
    }
    range.columns[0].floats[k] = *f;
  }
  else
  {
    const auto cell = parseCell(*t, column, text, error);
    if(!cell || !setCell(range.columns[0], info, 0, *cell))
    {
      showNotice(error);
      return false;
    }
  }
  return submit(std::move(range));
}

bool LayerView::submit(CellRange range)
{
  const auto why
      = submitCells(m_model, m_context.commandStack, std::move(range), m_confirmEmbed);
  if(!why.isEmpty())
  {
    showNotice(why);
    return false;
  }
  m_notice.clear();
  m_noticeTimer->stop();
  update();
  return true;
}

bool LayerView::rangeOf(
    int64_t r0, int64_t r1, int c0, int c1, CellRange& range,
    std::vector<std::pair<int, int>>& targets) const
{
  const auto& t = m_model.table();
  const auto l = currentLayout();
  if(!t || c0 < 0 || c1 >= std::ssize(l.columns) || c1 < c0 || r1 < r0)
    return false;
  std::vector<int> columns;
  columns.reserve(c1 - c0 + 1);
  targets.clear();
  targets.reserve(c1 - c0 + 1);
  for(int c = c0; c <= c1; c++)
  {
    const auto [column, k]
        = m_data.cellSource(l.columns[c].lane, l.columns[c].component);
    auto it = std::find(columns.begin(), columns.end(), column);
    if(it == columns.end())
    {
      columns.push_back(column);
      it = columns.end() - 1;
    }
    targets.emplace_back(int(it - columns.begin()), k);
  }
  range = cellsOf(*t, r0, r1 - r0 + 1, columns);
  return !range.columns.empty();
}

namespace
{
//! Sets a cell of a block, or the float k of it, from cell `i` of row `r` of
//! what was copied: false with `error` set when it does not fit.
bool setFromClipboard(
    CellRange::Block& b, const Table& t, int k, int64_t row, const ClipboardCells& from,
    std::size_t r, std::size_t i, QString& error)
{
  const auto& info = t.columns[b.column];
  if(k >= 0)
  {
    const auto f = from.exact ? componentFromValue(t, b.column, from.values[r][i], error)
                              : parseComponent(t, b.column, from.text[r][i], error);
    if(!f)
      return false;
    b.floats[row * info.width + k] = *f;
    return true;
  }
  const auto cell = from.exact ? cellFromValue(
                                     t, b.column, from.values[r][i], error,
                                     from.integer(r, i))
                               : parseCell(t, b.column, from.text[r][i], error);
  if(!cell)
    return false;
  if(!setCell(b, info, row, *cell))
  {
    error = QObject::tr("%1 expects %2 numbers per row")
                .arg(QString::fromStdString(info.name))
                .arg(info.width);
    return false;
  }
  return true;
}
}

void LayerView::copyCells()
{
  if(!hasCellSelection())
    return;
  if(m_model.stream())
    return showNotice(streamedReadOnlyText());
  const auto& t = m_model.table();
  const auto l = currentLayout();
  if(!t)
    return;
  const int64_t r0 = std::min(m_sel.row0, m_sel.row1),
                r1 = std::max(m_sel.row0, m_sel.row1);
  const int c0 = std::min(m_sel.col0, m_sel.col1), c1 = std::max(m_sel.col0, m_sel.col1);
  std::vector<std::pair<int, int>> sources;
  sources.reserve(c1 - c0 + 1);
  for(int c = c0; c <= c1; c++)
    sources.push_back(m_data.cellSource(l.columns[c].lane, l.columns[c].component));
  QGuiApplication::clipboard()->setMimeData(cellsMimeData(*t, sources, r0, r1));
}

void LayerView::pasteCells()
{
  if(!hasCellSelection())
    return;
  if(m_model.stream())
    return showNotice(streamedReadOnlyText());
  const auto& t = m_model.table();
  const auto l = currentLayout();
  if(!t || l.columns.empty())
    return;
  const auto grid = clipboardCells(QGuiApplication::clipboard()->mimeData());
  if(!grid || grid->rows() == 0)
    return showNotice(tr("Nothing to paste"));

  const auto& span = m_data.span();
  int64_t r0 = std::min(m_sel.row0, m_sel.row1);
  int c0 = std::min(m_sel.col0, m_sel.col1);
  int64_t r1{};
  int c1{};
  int64_t clippedRows = 0;
  int clippedColumns = 0;
  // One value over several cells: in each of them
  const bool fill = grid->rows() == 1 && grid->columns(0) == 1;
  if(fill)
  {
    r1 = std::max(m_sel.row0, m_sel.row1);
    c1 = std::max(m_sel.col0, m_sel.col1);
  }
  else
  {
    std::size_t width = 0;
    for(std::size_t r = 0; r < grid->rows(); r++)
      width = std::max(width, grid->columns(r));
    const int64_t wantRows = int64_t(grid->rows());
    const int wantColumns = int(width);
    r1 = std::min(span.last, r0 + wantRows - 1);
    c1 = std::min(int(l.columns.size()) - 1, c0 + wantColumns - 1);
    clippedRows = wantRows - (r1 - r0 + 1);
    clippedColumns = wantColumns - (c1 - c0 + 1);
  }

  CellRange range;
  std::vector<std::pair<int, int>> targets;
  if(!rangeOf(r0, r1, c0, c1, range, targets))
    return;
  for(int64_t r = r0; r <= r1; r++)
  {
    const std::size_t line = fill ? 0 : std::size_t(r - r0);
    for(int c = c0; c <= c1; c++)
    {
      const std::size_t i = fill ? 0 : std::size_t(c - c0);
      if(i >= grid->columns(line))
        continue;
      const auto [b, k] = targets[c - c0];
      QString error;
      if(!setFromClipboard(range.columns[b], *t, k, r - r0, *grid, line, i, error))
        return showNotice(tr("Row %1, column %2: %3").arg(r).arg(c - c0 + 1).arg(error));
    }
  }
  if(!submit(std::move(range)))
    return;
  m_sel = {.row0 = r0, .row1 = r1, .col0 = c0, .col1 = c1, .row = r0, .col = c0};
  if(clippedRows > 0 || clippedColumns > 0)
    showNotice(tr("%1 rows and %2 columns did not fit")
                   .arg(clippedRows)
                   .arg(clippedColumns));
  update();
}

void LayerView::fillDown()
{
  if(!hasCellSelection())
    return;
  if(m_model.stream())
    return showNotice(streamedReadOnlyText());
  const int64_t r0 = std::min(m_sel.row0, m_sel.row1),
                r1 = std::max(m_sel.row0, m_sel.row1);
  const int c0 = std::min(m_sel.col0, m_sel.col1), c1 = std::max(m_sel.col0, m_sel.col1);
  if(r1 == r0)
    return showNotice(tr("Select rows to fill down"));
  const auto& t = m_model.table();
  CellRange range;
  std::vector<std::pair<int, int>> targets;
  if(!t || !rangeOf(r0, r1, c0, c1, range, targets))
    return;
  for(const auto [b, k] : targets)
  {
    auto& block = range.columns[b];
    const auto& info = t->columns[block.column];
    if(k >= 0)
    {
      for(int64_t r = 1; r < range.rows; r++)
        block.floats[r * info.width + k] = block.floats[k];
      continue;
    }
    const Cell first = cellOf(block, info, 0);
    for(int64_t r = 1; r < range.rows; r++)
      setCell(block, info, r, first);
  }
  submit(std::move(range));
}

void LayerView::clearCells()
{
  if(!hasCellSelection())
    return;
  if(m_model.stream())
    return showNotice(streamedReadOnlyText());
  const int64_t r0 = std::min(m_sel.row0, m_sel.row1),
                r1 = std::max(m_sel.row0, m_sel.row1);
  const int c0 = std::min(m_sel.col0, m_sel.col1), c1 = std::max(m_sel.col0, m_sel.col1);
  const auto& t = m_model.table();
  CellRange range;
  std::vector<std::pair<int, int>> targets;
  if(!t || !rangeOf(r0, r1, c0, c1, range, targets))
    return;
  for(const auto [b, k] : targets)
  {
    auto& block = range.columns[b];
    const auto& info = t->columns[block.column];
    switch(info.storage)
    {
      case Storage::Numeric:
        for(int64_t r = 0; r < range.rows; r++)
          for(uint32_t j = 0; j < info.width; j++)
            if(k < 0 || int(j) == k)
              ossia::safe_set_nan(block.floats[r * info.width + j]);
        // Kept exactly as well, of a width of 1: cleared as the floats
        std::fill(block.integers.begin(), block.integers.end(), missingInteger);
        break;
      case Storage::Ragged:
        for(int64_t r = 0; r < range.rows; r++)
          setCell(block, info, r, Cell{});
        break;
      case Storage::Generic:
        for(auto& v : block.values)
          v = ossia::value{};
        break;
    }
  }
  submit(std::move(range));
}
}
