#include "SceneList.hpp"

#include <State/MessageListSerialization.hpp>

#include <Process/Scene/Scene.hpp>
#include <Process/Style/Blink.hpp>
#include <Process/Style/ScenarioStyle.hpp>

#include <Scenario/Application/Drops/DropAddress.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/SceneFlag.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>

#include <score/model/Skin.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/ApplicationStyle.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QApplication>
#include <QContextMenuEvent>
#include <QDropEvent>
#include <QHelpEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QStyledItemDelegate>

namespace Scenario
{
namespace
{
constexpr int swatch_size = 12;
constexpr int button_width = 24;

const Process::Scene* sceneAt(const IntervalModel& interval, int row)
{
  const auto s = interval.scenes();
  return s && ossia::valid_index(row, s->scenes) ? &s->scenes[row] : nullptr;
}

QRect partIn(const QRect& r, SceneList::Part part)
{
  const int left = r.left() + swatch_size + 10;
  const int right = r.right() + 1 - button_width;
  switch(part)
  {
    case SceneList::Part::Color:
      return {r.left(), r.top(), swatch_size + 8, r.height()};
    case SceneList::Part::Name:
      return {left, r.top(), std::max(0, right - left), r.height()};
    case SceneList::Part::Trigger:
      return {
          right - int(trigger_mark_width), r.top(), int(trigger_mark_width), r.height()};
    case SceneList::Part::Launch:
      return {right, r.top(), button_width, r.height()};
    case SceneList::Part::None:
      break;
  }
  return {};
}
}

class SceneList::Delegate final : public QStyledItemDelegate
{
public:
  explicit Delegate(SceneList& list)
      : QStyledItemDelegate{&list}
      , m_list{list}
  {
  }

private:
  QSize sizeHint(const QStyleOptionViewItem& o, const QModelIndex&) const override
  {
    return {80, std::max(20, o.fontMetrics.height() + 5)};
  }

  void updateEditorGeometry(
      QWidget* editor, const QStyleOptionViewItem& o, const QModelIndex&) const override
  {
    editor->setGeometry(partIn(o.rect, Part::Name).adjusted(-3, 0, 0, 0));
  }

  void paint(QPainter* p, const QStyleOptionViewItem& o, const QModelIndex& index)
      const override
  {
    const auto scene = sceneAt(m_list.m_interval, index.row());
    if(!scene)
      return;

    QStyleOptionViewItem opt{o};
    opt.state &= ~QStyle::State_HasFocus;
    const auto style = m_list.style();
    style->drawPrimitive(QStyle::PE_PanelItemViewItem, &opt, p, &m_list);

    const auto& status = m_list.m_interval.sceneStatus();
    const bool current = status.running && status.current == scene->id;
    const bool pending = status.pending == scene->id;
    const bool selected = opt.state & QStyle::State_Selected;
    const auto text = opt.palette.color(
        QPalette::Active, selected ? QPalette::HighlightedText : QPalette::Text);
    const auto ground = opt.palette.color(
        QPalette::Active, selected ? QPalette::Highlight : QPalette::Base);
    const auto playing = score::readable(score::accent(opt.palette), ground, 3.);
    const auto waiting = score::readable(
        Process::Style::instance().EventPending().main.brush.color(), ground, 3.);
    const auto over = [&](Part part) { return m_list.m_hovered == Hit{index.row(), part}; };

    p->save();
    const auto color = partIn(o.rect, Part::Color);
    QRect swatch{0, 0, swatch_size, swatch_size};
    swatch.moveCenter(color.center());
    p->fillRect(swatch, scene->color.getBrush().color());
    if(over(Part::Color))
    {
      p->setPen(text);
      p->drawRect(swatch.adjusted(-2, -2, 1, 1));
    }

    auto font = opt.font;
    font.setBold(current);
    font.setItalic(pending);
    p->setFont(font);
    p->setPen(text);
    auto name = partIn(o.rect, Part::Name);
    if(m_list.m_interval.scenes()->onPlay == scene->id)
    {
      paintOnPlay(*p, {double(name.left()), QRectF{name}.center().y()}, text);
      name.setLeft(name.left() + int(scene_on_play_width) + 1);
      p->setPen(text);
    }
    if(const auto look = m_list.trigger(index.row()); look != TriggerLook::None)
    {
      const auto mark = partIn(o.rect, Part::Trigger);
      name.setRight(mark.left() - 2);
      paintTriggerMark(*p, QRectF{mark}.center(), look);
    }
    {
      auto bold = font;
      bold.setBold(true);
      const auto number = QString::number(index.row());
      p->setFont(bold);
      p->setPen(
          selected ? text
                   : score::readable(scene->color.getBrush().color(), ground, 4.5));
      p->drawText(name, Qt::AlignVCenter | Qt::AlignLeft, number);
      name.setLeft(name.left() + QFontMetrics{bold}.horizontalAdvance(number) + 6);
      p->setFont(font);
      p->setPen(text);
    }
    p->drawText(
        name, Qt::AlignVCenter | Qt::AlignLeft,
        QFontMetrics{font}.elidedText(scene->name, Qt::ElideRight, name.width() - 2));

    p->setRenderHint(QPainter::Antialiasing, true);
    const QRectF button = partIn(o.rect, Part::Launch);
    if(status.running && over(Part::Launch))
    {
      p->setPen(Qt::NoPen);
      p->setBrush(QColor{text.red(), text.green(), text.blue(), 50});
      p->drawRoundedRect(button.adjusted(2., 1., -2., -1.), 2., 2.);
    }
    auto play = pending ? waiting : current ? playing : text;
    if(pending ? !Process::blink() : !status.running)
    {
      play = text;
      play.setAlpha(80);
    }
    const QPointF c = button.center();
    p->setPen(QPen{play, 1.2});
    p->setBrush(play);
    p->drawPolygon(QPolygonF{
        {c + QPointF{-3.5, -4.5}, c + QPointF{4.5, 0.}, c + QPointF{-3.5, 4.5}}});
    if(index.row() == m_list.m_dropRow)
    {
      p->setRenderHint(QPainter::Antialiasing, false);
      p->setBrush(Qt::NoBrush);
      p->setPen(score::Skin::instance().Base2.main.pen2_dotted_square_miter);
      p->drawRect(o.rect.adjusted(1, 1, -1, -1));
    }
    p->restore();
  }

  bool helpEvent(
      QHelpEvent* event, QAbstractItemView*, const QStyleOptionViewItem&,
      const QModelIndex& index) override
  {
    const auto scene = sceneAt(m_list.m_interval, index.row());
    if(!scene)
      return false;
    const auto name = Process::sceneText(index.row(), scene->name);
    const auto what = [&] {
      switch(m_list.hit(event->pos()).part)
      {
        case Part::Color:
          return tr("Color");
        case Part::Launch:
          return m_list.m_interval.sceneStatus().running
                     ? tr("Launch %1").arg(name)
                     : tr("Not playing");
        default: {
          const auto help = triggerHelp(
              scene->trigger, m_list.trigger(index.row()), m_list.m_interval.context());
          return help.isEmpty() ? name : name + '\n' + help;
        }
      }
    }();
    if(m_list.tell)
      m_list.tell(what);
    return true;
  }

  SceneList& m_list;
};

SceneList::SceneList(const IntervalModel& interval, QWidget* parent)
    : QListWidget{parent}
    , m_interval{interval}
{
  setItemDelegate(new Delegate{*this});
  setMouseTracking(true);
  setUniformItemSizes(true);
  setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  setDragDropMode(QAbstractItemView::InternalMove);
  setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
  m_blinking.setInterval(Process::blink_period);
  connect(&m_blinking, &QTimer::timeout, viewport(), qOverload<>(&QWidget::update));
  con(interval, &IntervalModel::sceneStatusChanged, this, [this] { refreshStatus(); });
  refreshStatus();
  con(interval, &IntervalModel::triggerStatesChanged, this, [this] { refreshTriggers(); });
  onTriggerAddressesChanged(interval.context(), *this, [this](const QObject* holder) {
    if(!holder || holder == &m_interval)
      refreshTriggers();
  });
}

SceneList::~SceneList() = default;

void SceneList::refresh()
{
  constexpr int max_rows = 10;
  const auto s = m_interval.scenes();
  const int n = s ? int(s->scenes.size()) : 0;
  while(count() > n)
    delete takeItem(count() - 1);
  for(int i = 0; i < n; i++)
  {
    auto it = item(i);
    if(!it)
    {
      it = new QListWidgetItem{this};
      it->setFlags(it->flags() | Qt::ItemIsEditable);
    }
    it->setText(s->scenes[i].name);
  }
  refreshTriggers();
  setFixedHeight(
      std::clamp(n, 1, max_rows) * std::max(20, sizeHintForRow(0)) + 2 * frameWidth());
  viewport()->update();
}

void SceneList::refreshStatus()
{
  if(!m_interval.sceneStatus().pending)
    m_blinking.stop();
  else if(!m_blinking.isActive())
    m_blinking.start();
  viewport()->update();
}

void SceneList::refreshTriggers()
{
  const auto s = m_interval.scenes();
  std::vector<TriggerLook> now;
  if(s)
    now.reserve(s->scenes.size());
  for(int i = 0; s && i < std::ssize(s->scenes); i++)
  {
    now.push_back(triggerLook(m_interval, s->scenes[i]));
    if(now.back() != trigger(i))
      viewport()->update(visualItemRect(item(i)));
  }
  m_triggers = std::move(now);
}

TriggerLook SceneList::trigger(int row) const
{
  return ossia::valid_index(row, m_triggers) ? m_triggers[row] : TriggerLook::None;
}

QRect SceneList::partRect(int row, Part part) const
{
  return partIn(visualItemRect(item(row)), part);
}

SceneList::Hit SceneList::hit(QPoint pos) const
{
  const auto index = indexAt(pos);
  if(!index.isValid())
    return {};
  for(auto part : {Part::Color, Part::Launch})
    if(partRect(index.row(), part).contains(pos))
      return {index.row(), part};
  return {index.row(), Part::Name};
}

void SceneList::setHovered(int row, Part part)
{
  if(const Hit h{row, part}; m_hovered != h)
  {
    m_hovered = h;
    viewport()->update();
    if(tell)
      tell({});
  }
}

//! Elsewhere than in the list, what launches the scene
QMimeData* SceneList::mimeData(const QList<QListWidgetItem*>& items) const
{
  auto* mime = QListWidget::mimeData(items);
  const auto* scene = items.isEmpty() ? nullptr : sceneAt(m_interval, row(items[0]));
  if(!mime || !scene)
    return mime;
  if(const auto launch = launchMessages(m_interval, scene->id); !launch.empty())
    Mime<::State::MessageList>::Serializer{*mime}.serialize(launch);
  return mime;
}

bool SceneList::event(QEvent* event)
{
  // Else they are for what is selected in the score
  if(event->type() == QEvent::ShortcutOverride)
  {
    switch(static_cast<QKeyEvent*>(event)->key())
    {
      case Qt::Key_Delete:
      case Qt::Key_F2:
        event->accept();
        return true;
      default:
        break;
    }
  }
  return QListWidget::event(event);
}

bool SceneList::viewportEvent(QEvent* event)
{
  if(event->type() == QEvent::Leave)
    setHovered(-1, Part::None);
  return QListWidget::viewportEvent(event);
}

void SceneList::keyPressEvent(QKeyEvent* event)
{
  // The editor of a name lets go of the Enter that ends it
  if(state() == EditingState)
  {
    event->accept();
    return;
  }

  switch(event->key())
  {
    case Qt::Key_Delete:
      if(remove && currentRow() >= 0)
        remove(currentRow());
      event->accept();
      return;
    default:
      QListWidget::keyPressEvent(event);
  }
}

void SceneList::mousePressEvent(QMouseEvent* event)
{
  const auto h = hit(event->pos());
  m_pressed = {};
  if(event->button() == Qt::LeftButton && isButton(h.part))
  {
    m_pressed = h;
    event->accept();
    return;
  }
  QListWidget::mousePressEvent(event);
}

void SceneList::mouseMoveEvent(QMouseEvent* event)
{
  const auto h = hit(event->pos());
  setHovered(h.row, h.part);
  viewport()->setCursor(
      isButton(h.part) ? score::Skin::instance().CursorPointingHand : Qt::ArrowCursor);
  if(!isButton(m_pressed.part))
    QListWidget::mouseMoveEvent(event);
}

void SceneList::mouseReleaseEvent(QMouseEvent* event)
{
  if(!isButton(m_pressed.part))
    return QListWidget::mouseReleaseEvent(event);

  const auto pressed = std::exchange(m_pressed, {});
  event->accept();
  if(hit(event->pos()) != pressed)
    return;
  if(pressed.part == Part::Color)
  {
    if(color)
      color(
          pressed.row, viewport()->mapToGlobal(
                           partRect(pressed.row, pressed.part).bottomLeft()));
  }
  else if(m_interval.sceneStatus().running)
  {
    if(launch)
      launch(pressed.row);
  }
  else if(tell)
  {
    tell(tr("Not playing"));
  }
}

void SceneList::mouseDoubleClickEvent(QMouseEvent* event)
{
  if(event->button() == Qt::LeftButton && isButton(hit(event->pos()).part))
    return event->accept();
  QListWidget::mouseDoubleClickEvent(event);
}

void SceneList::contextMenuEvent(QContextMenuEvent* event)
{
  event->accept();
  if(menu)
    menu(indexAt(event->pos()).row(), event->globalPos());
}

void SceneList::setDropRow(int row)
{
  if(std::exchange(m_dropRow, row) != row)
    viewport()->update();
}

void SceneList::dragEnterEvent(QDragEnterEvent* event)
{
  if(event->source() == this)
    return QListWidget::dragEnterEvent(event);
  m_droppable
      = drop && (draggedTrigger(*event->mimeData()) || canDropInSceneState(*event->mimeData()));
  event->setAccepted(m_droppable);
}

void SceneList::dragMoveEvent(QDragMoveEvent* event)
{
  if(event->source() == this)
    return QListWidget::dragMoveEvent(event);
  setDropRow(m_droppable ? indexAt(event->position().toPoint()).row() : -1);
  if(m_dropRow >= 0)
    event->acceptProposedAction();
  else
    event->ignore();
}

void SceneList::dragLeaveEvent(QDragLeaveEvent* event)
{
  setDropRow(-1);
  QListWidget::dragLeaveEvent(event);
}

void SceneList::dropEvent(QDropEvent* event)
{
  if(event->source() != this)
  {
    const int row = indexAt(event->position().toPoint()).row();
    setDropRow(-1);
    if(row < 0 || !drop)
      return event->ignore();
    event->acceptProposedAction();
    drop(row, *event->mimeData());
    return;
  }
  const int from = currentRow();
  const auto index = indexAt(event->position().toPoint());
  int to = index.isValid() ? index.row() : count();
  if(index.isValid()
     && event->position().y() > visualRect(index).center().y())
    to++;
  if(to > from)
    to--;

  // The rows follow the scenes: the view moves none itself
  event->setDropAction(Qt::CopyAction);
  event->accept();
  setState(NoState);
  viewport()->update();
  if(from >= 0 && from != to && move)
    QMetaObject::invokeMethod(
        this, [this, from, to] { move(from, to); }, Qt::QueuedConnection);
}
}
