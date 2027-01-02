#include "HostLayer.hpp"

#include <Process/Commands/Properties.hpp>
#include <Process/Dataflow/NodeItem.hpp>
#include <Process/Drop/ProcessDropHandler.hpp>
#include <Process/ProcessHost.hpp>
#include <Process/PresetTree.hpp>
#include <Process/ProcessList.hpp>
#include <Process/ProcessMimeSerialization.hpp>
#include <Process/Style/ScenarioStyle.hpp>

#include <Scenario/Application/Drops/DropLayerInInterval.hpp>
#include <Scenario/Application/Drops/PresetDrop.hpp>
#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/Commands/ProcessHost/ChildProcessCommands.hpp>
#include <Scenario/DialogWidget/PickProcess.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <Dataflow/HostedNodes.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/command/Dispatchers/MacroCommandDispatcher.hpp>
#include <score/selection/Selection.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/selection/SelectionStack.hpp>
#include <score/tools/Bind.hpp>

#include <core/document/Document.hpp>

#include <QApplication>
#include <QGraphicsRectItem>
#include <QGraphicsSceneMouseEvent>
#include <QPointer>
#include <QTimer>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Dataflow::HostView)

namespace Dataflow
{
namespace
{
//! Holds the nodes, so that panning moves them all.
class HostContent final : public QGraphicsItem
{
public:
  using QGraphicsItem::QGraphicsItem;
  QRectF boundingRect() const override { return {}; }
  void paint(QPainter*, const QStyleOptionGraphicsItem*, QWidget*) override { }
};
}

HostView::HostView(QGraphicsItem* parent)
    : LayerView{parent}
{
  setFlag(ItemClipsChildrenToShape);
  m_content = new HostContent{this};

  m_selectionRect = new QGraphicsRectItem(this);
  m_selectionRect->setZValue(1000.);
  m_selectionRect->setAcceptedMouseButtons(Qt::NoButton);
  m_selectionRect->setVisible(false);

  auto& skin = score::Skin::instance();
  con(skin, &score::Skin::changed, this, &HostView::updateSelectionRectStyle);
  updateSelectionRectStyle();
}

HostView::~HostView() { }

void HostView::updateSelectionRectStyle()
{
  const QColor selColor = score::Skin::instance().Light.color();
  QColor selFill = selColor;
  selFill.setAlpha(40);

  m_selectionRect->setPen(QPen{selColor, 1, Qt::DashLine, Qt::SquareCap, Qt::BevelJoin});
  m_selectionRect->setBrush(selFill);
}

void HostView::paint_impl(QPainter*) const { }

void HostView::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
  if(event->button() == Qt::LeftButton && (event->modifiers() & Qt::ControlModifier))
  {
    m_rubberBanding = true;
    m_rubberBandOrigin = event->pos();
    m_rubberBandRect = QRectF{m_rubberBandOrigin, m_rubberBandOrigin};
    m_selectionRect->setVisible(true);
    m_selectionRect->setRect(QRectF{});
    event->accept();
  }
  else
  {
    if(event->button() == Qt::LeftButton && m_pannable)
    {
      m_panning = true;
      m_panOrigin = event->pos();
    }
    LayerView::mousePressEvent(event);
  }
}

void HostView::mouseMoveEvent(QGraphicsSceneMouseEvent* event)
{
  if(m_rubberBanding && (event->buttons() & Qt::LeftButton))
  {
    m_rubberBandRect = QRectF{m_rubberBandOrigin, event->pos()}.normalized();
    m_selectionRect->setRect(m_rubberBandRect);
    event->accept();
  }
  else if(m_panning && (event->buttons() & Qt::LeftButton))
  {
    m_content->moveBy(
        event->pos().x() - m_panOrigin.x(), event->pos().y() - m_panOrigin.y());
    m_panOrigin = event->pos();
    event->accept();
  }
  else
  {
    LayerView::mouseMoveEvent(event);
  }
}

void HostView::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
  m_panning = false;
  if(event->button() == Qt::LeftButton && m_rubberBanding)
  {
    m_rubberBanding = false;
    m_selectionRect->setVisible(false);
    m_selectionRect->setRect(QRectF{});
    const bool cumulation = event->modifiers() & Qt::ControlModifier;
    areaSelectRequested(m_rubberBandRect, cumulation);
    m_rubberBandRect = {};
    event->accept();
  }
  else
  {
    LayerView::mouseReleaseEvent(event);
  }
}

void HostView::mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event)
{
  // Nodes take their own double clicks: this one is on the background
  if(event->button() != Qt::LeftButton || event->modifiers() != Qt::NoModifier)
  {
    event->ignore();
    return;
  }
  event->accept();
  doubleClicked(m_content->mapFromParent(event->pos()));
}

void HostView::dragEnterEvent(QGraphicsSceneDragDropEvent*) { }
void HostView::dragLeaveEvent(QGraphicsSceneDragDropEvent*) { }
void HostView::dragMoveEvent(QGraphicsSceneDragDropEvent*) { }

void HostView::dropEvent(QGraphicsSceneDragDropEvent* event)
{
  dropReceived(m_content->mapFromParent(event->pos()), *event->mimeData());
}

HostPresenter::HostPresenter(
    const Process::ProcessModel& host, HostView* view, const Process::Context& ctx,
    QObject* parent)
    : Process::LayerPresenter{host, view, ctx, parent}
    , m_host{host}
    , m_view{view}
{
  m_nodes = new HostedNodes{host, ctx, view->content(), this};

  connect(view, &HostView::dropReceived, this, &HostPresenter::on_drop);
  connect(view, &HostView::areaSelectRequested, this, &HostPresenter::on_areaSelect);
  connect(view, &HostView::doubleClicked, this, &HostPresenter::openProcessPicker);
}

HostPresenter::~HostPresenter() { }

void HostPresenter::setWidth(qreal val, qreal)
{
  m_view->setWidth(val);
  m_nodes->setParentDuration(m_host.duration());
}

void HostPresenter::setHeight(qreal val)
{
  m_view->setHeight(val);
}

void HostPresenter::putToFront()
{
  m_view->setOpacity(1);
}

void HostPresenter::putBehind()
{
  m_view->setOpacity(0.2);
}

void HostPresenter::on_zoomRatioChanged(ZoomRatio)
{
  m_nodes->setParentDuration(m_host.duration());
}

void HostPresenter::parentGeometryChanged() { }

void HostPresenter::on_drop(const QPointF& dropPos, const QMimeData& mime)
{
  QPointF pos = dropPos;
  const auto& ctx = context().context;
  auto host = Process::asHost(&m_host);
  if(!host)
    return;
  if(mime.hasFormat(score::mime::layerdata()))
  {
    auto json = readJson(mime.data(score::mime::layerdata()));
    CommandDispatcher<> d{ctx.commandStack};
    if(auto copy = Scenario::draggedCopy(json))
    {
      // A preset button's drag: copies of the processes and their cables.
      d.submit(new Scenario::Command::PasteChildProcesses{*copy, m_host, pos});
    }
    else if(auto proc = Scenario::draggedFromHere(json, ctx))
    {
      // A node keeps the point it was held by under the cursor.
      if(json.HasMember("GrabX") && json.HasMember("GrabY") && json["GrabX"].IsNumber()
         && json["GrabY"].IsNumber())
        pos -= QPointF{json["GrabX"].GetDouble(), json["GrabY"].GetDouble()};
      // A slot or a node of this document: it moves here. The move can remove
      // the slot this layer is in, and this layer with it: it happens once the
      // drop is over.
      if(proc->parent() == &m_host)
      {
        // Out of its view and back: it moves where it was dropped.
        d.submit(new Process::MoveNodes{{proc}, pos - proc->position()});
      }
      else if(Scenario::Command::ReparentProcess::canMove(*proc, m_host))
      {
        QTimer::singleShot(
            0, &ctx.document,
            [&ctx, from = QPointer<const Process::ProcessModel>{proc},
             to = QPointer<const Process::ProcessModel>{&m_host}, pos,
             slot = Scenario::isSlotDrag(mime)] {
          if(!from || !to || !Scenario::Command::ReparentProcess::canMove(*from, *to))
            return;
          Scenario::Command::Macro m{new Scenario::Command::DropChildProcesses, ctx};
          auto itv = qobject_cast<const Scenario::IntervalModel*>(from->parent());
          m.submit(new Scenario::Command::ReparentProcess{*from, *to, pos});
          if(itv && slot)
            Scenario::removeEmptiedBox(m, *itv);
          m.commit();
          ctx.selectionStack.pushNewSelection(
              {const_cast<Process::ProcessModel*>(from.data())});
        });
      }
    }
    else if(auto copy = Scenario::draggedAsCopy(json); copy.IsObject())
    {
      // From another document: pasted, with the cables inside it.
      d.submit(new Scenario::Command::PasteChildProcesses{copy, m_host, pos});
    }
  }
  else if(mime.hasFormat(score::mime::processdata()))
  {
    Mime<Process::ProcessData>::Deserializer des{mime};
    Process::ProcessData p = des.deserialize();

    CommandDispatcher<> d{ctx.commandStack};
    d.submit(new Scenario::Command::AddChildProcess(m_host, p.key, p.customData, pos));
  }
  else if(mime.hasFormat(score::mime::processpreset()))
  {
    const auto preset = Process::Preset::fromJson(
        ctx.app.interfaces<Process::ProcessFactoryList>(),
        mime.data(score::mime::processpreset()));
    if(!preset)
      return;
    if(preset->key.key == m_host.concreteKey())
    {
      const QPointer self{this};
      const auto drop = Scenario::chooseSameKindDrop(
          {Scenario::SameKindDrop::AddInside, Scenario::SameKindDrop::ReplaceContent});
      if(!self || !drop)
        return;
      if(drop == Scenario::SameKindDrop::ReplaceContent)
      {
        Process::loadPreset(m_host, *preset, ctx);
        return;
      }
    }
    Scenario::Command::Macro m{new Scenario::Command::DropChildProcesses, ctx};
    if(auto child = m.loadChildProcessFromPreset(m_host, *preset, pos))
    {
      m.commit();
      ctx.selectionStack.pushNewSelection({child});
    }
  }
  else
  {
    const auto& handlers = ctx.app.interfaces<Process::ProcessDropHandlerList>();
    if(auto res = handlers.getDrop(mime, ctx, Process::dropChooserMenu(ctx)); !res.empty())
    {
      RedoMacroCommandDispatcher<Scenario::Command::DropChildProcesses> cmd{
          ctx.commandStack};
      score::Dispatcher_T disp{cmd};
      for(const auto& proc : res)
      {
        auto& p = proc.creation;
        auto create
            = new Scenario::Command::AddChildProcess(m_host, p.key, p.customData, pos);
        cmd.submit(create);
        auto& children = const_cast<Process::ProcessHost*>(host)->childProcesses();
        if(auto fx = children.find(create->processId()); fx != children.end())
          if(proc.setup)
            proc.setup(*fx, disp);
      }
      cmd.commit();
    }
  }
}

void HostPresenter::openProcessPicker(QPointF pos)
{
  // The document may be closed before a process is picked.
  QPointer<HostPresenter> self = this;
  Scenario::pickProcess(
      context().context.app, Process::ProcessFlags::SupportsTemporal,
      [self, pos](const Library::PickedProcess& p) {
    if(!self)
      return;
    const auto& ctx = self->context().context;
    Scenario::Command::Macro m{new Scenario::Command::DropChildProcesses, ctx};
    // With the preset picked with it
    const auto child
        = p.preset ? m.loadChildProcessFromPreset(self->m_host, *p.preset, pos)
                   : m.createChildProcess(self->m_host, p.key, p.customData, pos);
    if(!child)
      return;
    m.commit();
    ctx.selectionStack.pushNewSelection({child});
  });
}

void HostPresenter::on_areaSelect(QRectF rect, bool cumulation)
{
  Selection sel;
  m_nodes->forEach([&](Process::NodeItem& node) {
    const QRectF nodeRect = m_view->mapRectFromScene(node.sceneBoundingRect());
    if(rect.intersects(nodeRect))
      sel.append(node.model());
  });
  sel = filterSelections(
      sel, m_context.context.selectionStack.currentSelection(), cumulation);
  score::SelectionDispatcher{m_context.context.selectionStack}.select(sel);
}
}
