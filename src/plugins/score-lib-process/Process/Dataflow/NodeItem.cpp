#include <Process/DragPicture.hpp>
#include <Process/Commands/Properties.hpp>
#include <Process/Dataflow/CableItem.hpp>
#include <Process/Dataflow/NodeItem.hpp>
#include <Process/Dataflow/PortFactory.hpp>
#include <Process/Dataflow/PortItem.hpp>
#include <Process/Dataflow/PortVisibility.hpp>
#include <Process/DocumentPlugin.hpp>
#include <Process/Drop/FileDrop.hpp>
#include <Process/Focus/FocusDispatcher.hpp>
#include <Process/LiveTake.hpp>
#include <Process/NodeStateButton.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessFactory.hpp>
#include <Process/ProcessHost.hpp>
#include <Process/ProcessList.hpp>
#include <Process/ProcessMimeSerialization.hpp>
#include <Process/Style/Pixmaps.hpp>
#include <Process/Style/ScenarioStyle.hpp>

#include <Control/DefaultEffectItem.hpp>
#include <Effect/EffectLayer.hpp>
#include <Effect/EffectPainting.hpp>

#include <Process/ApplicationPlugin.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/command/Dispatchers/RuntimeDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <score/graphics/GraphicWidgets.hpp>
#include <score/graphics/GraphicsLayout.hpp>
#include <score/graphics/TextItem.hpp>
#include <score/model/Skin.hpp>
#include <score/selection/Selection.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/selection/SelectionStack.hpp>
#include <score/tools/Bind.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/ssize.hpp>

#include <ossia-qt/invoke.hpp>

#include <QCoreApplication>
#include <QCursor>
#include <QDrag>
#include <QMimeData>
#include <QGraphicsScene>
#include <Process/Dataflow/NodeItemGeometry.hpp>

#include <QGraphicsSceneMouseEvent>
#include <QGraphicsView>
#include <QKeyEvent>
#include <QMenu>
#include <QPainter>
#include <QTimer>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Process::NodeItem)
namespace Process
{

static const constexpr qreal TitleHeight = NodeItemGeometry::TitleHeight;
//static const constexpr qreal TitleX0 = 15;
static const constexpr qreal TitleY0 = -TitleHeight + 2.;
static const constexpr qreal FoldX0 = 2;
static const constexpr qreal IconY0 = TitleY0;
static const constexpr qreal UiX0 = 16;
static const constexpr qreal SpacingIcon = 3;

static const constexpr qreal FooterHeight = 0.;
static const constexpr qreal Corner = 2.;
static const constexpr qreal PortSpacing = NodeItemGeometry::PortSpacing;
static const constexpr qreal InletX0 = -10.;
static const constexpr qreal InletY0 = 0;
static const constexpr qreal OutletX0 = -2.;
static const constexpr qreal OutletY0 = InletY0; // Add to height
static const constexpr qreal TopButtonX0 = -12.;
static const constexpr qreal TopButtonY0 = TitleY0 + 2.;
static const constexpr qreal LeftSideWidth = NodeItemGeometry::SideWidth;
static const constexpr qreal RightSideWidth = LeftSideWidth;

NodeItem::NodeItem(
    const Process::ProcessModel& process, const Process::Context& ctx, TimeVal parentDur,
    QGraphicsItem* parent)
    : QGraphicsItem{parent}
    , m_model{process}
    , m_context{ctx}
    , m_dispatcher{ctx.commandStack}
    , m_parentDuration{parentDur}
{
  setObjectName("NodeItem");
  setAcceptedMouseButtons(Qt::LeftButton | Qt::RightButton);
  setAcceptHoverEvents(true);
  setAcceptDrops(true);
  setFlag(ItemIsFocusable, true);
  setFlag(ItemClipsChildrenToShape, true);
  const auto& pf
      = ctx.app.interfaces<Process::ProcessFactoryList>().get(process.concreteKey());
  setData(0xF1, pf->descriptor(process).documentationLink);

  if(process.flags() & Process::ProcessFlags::FullyCustomItem)
  {
    createWithoutDecorations();
  }
  else
  {
    createWithDecorations();
  }

  initConnections();
}

void NodeItem::createWithDecorations()
{
  auto& process = m_model;
  auto& ctx = m_context;

  m_folded = process.folded();

  // Title
  m_fold = Process::makeFoldButton(this);
  m_fold->setState(!m_folded);

  // The ports of its host are always there and hold no settings
  const bool ports = Process::ownedByHost(process);
  if(!ports)
    m_stateButton = new Process::NodeStateItem{process, ctx, this};
  m_scriptButton = Process::makeScriptButton(
      const_cast<Process::ProcessModel&>(process), ctx, this, this);
  m_uiButton = Process::makeExternalUIButton(
      const_cast<Process::ProcessModel&>(process), ctx, this, this);
  if(!ports)
    m_presetButton = Process::makePresetButton(process, ctx, this, this);

  auto& skin = score::Skin::instance();
  m_label = new score::SimpleTextItem{skin.Light.main, this};
  m_label->setFont(skin.Bold10Pt);
  if(Process::hasFullView(process, ctx))
  {
    m_title = new TitleZone{this, [this] {
      if(m_open)
        m_open->refresh();
    }};
    m_open = std::make_unique<FullViewIcon>(
        *m_title, [this] { return title(); }, [&process] { showFullView(process); });
  }

  updateLabel();

  con(process, &Process::ProcessModel::prettyNameChanged, this,
      &NodeItem::updateLabel);
  con(process.metadata(), &score::ModelMetadata::LabelChanged, this,
      &NodeItem::updateLabel);

  con(process, &Process::ProcessModel::loopsChanged, this, [&] { updateZoomRatio(); });
  // Queued: a note being removed is still counted when it says so
  connect(
      &process, &Process::ProcessModel::contentDurationChanged, this,
      [this] { updateZoomRatio(); }, Qt::QueuedConnection);
  connect(
      &Process::RecordArm::instance(), &Process::RecordArm::armedChanged, this,
      [this](const Process::Port* p, bool) {
    if(p && Process::parentProcess(p) == &m_model)
      update();
  });
  createNodeState();
  con(process, &Process::ProcessModel::loopDurationChanged, this,
      [&] { updateZoomRatio(); });
  con(process, &Process::ProcessModel::startOffsetChanged, this,
      [&] { updateZoomRatio(); });

  // Selection
  con(process.selection, &Selectable::changed, this, &NodeItem::setSelected);
  m_selected = process.selection.get();

  // Its presets browsed in the library, loading into it
  {
    auto& presets = ctx.app.applicationPlugin<Process::ApplicationPlugin>();
    m_presetTarget = presets.presetTarget() == &process;
    con(presets, &Process::ApplicationPlugin::presetTargetChanged, this,
        [this](const Process::ProcessModel* proc) {
      const bool target = proc == &m_model;
      if(target != m_presetTarget)
      {
        m_presetTarget = target;
        update();
      }
    });
  }

  if(!m_folded)
    createContentItem();
  else
    createFoldedItem();

  // This is because if it's a DefaultEffectItem the ports are created asynchronously
  // Thus they are added to the vertical lists instead of the actual items
  ossia::qt::run_async(this, [this] {
    resetInlets();
    resetOutlets();

    resizeAsync();
  });
  connect(&process, &Process::ProcessModel::controlAdded, this, &NodeItem::resetInlets);
  connect(
      &process, &Process::ProcessModel::controlRemoved, this, &NodeItem::resetInlets);
  connect(
      &process, &Process::ProcessModel::controlOutletAdded, this,
      &NodeItem::resetOutlets);
  connect(
      &process, &Process::ProcessModel::controlOutletRemoved, this,
      &NodeItem::resetOutlets);
  connect(&process, &Process::ProcessModel::inletsChanged, this, &NodeItem::resetInlets);
  connect(
      &process, &Process::ProcessModel::outletsChanged, this, &NodeItem::resetOutlets);

  // The button only states the intent; the model is what decides, so that undo,
  // reload and a preset dropped on the node all end up drawing the same thing.
  connect(m_fold, &score::QGraphicsPixmapToggle::toggled, this, [this](bool b) {
    CommandDispatcher<> disp{m_context.commandStack};
    disp.submit<Process::SetNodeFoldMode>(
        m_model, b ? Process::FoldMode::Unfolded : Process::FoldMode::Folded);
  });

  con(process, &Process::ProcessModel::foldModeChanged, this,
      [this] { applyFold(m_model.folded()); });

  resizeAsync();
  updateTooltip();
}

// A process that does not run, e.g. a recording's alternative take, is drawn
// dimmed.
void NodeItem::createNodeState()
{
  m_passThrough = new Process::PassThroughItem{m_model, Qt::Horizontal, this};
  m_passThrough->setRect(contentRect());
  setOpacity(nodeStateOpacity(m_model.nodeState()));
  con(m_model, &Process::ProcessModel::nodeStateChanged, this,
      [this](Process::NodeState s) { setOpacity(nodeStateOpacity(s)); });
}

void NodeItem::createWithoutDecorations()
{
  auto& process = m_model;

  con(process.selection, &Selectable::changed, this, &NodeItem::setSelected);
  m_selected = process.selection.get();

  createContentItem();
  createNodeState();

  // The item shows the inlets it wants; the outlets go on the right side
  ossia::qt::run_async(this, [this] {
    resetOutlets();
    resizeAsync();
  });
  connect(
      &process, &Process::ProcessModel::controlOutletAdded, this,
      &NodeItem::resetOutlets);
  connect(
      &process, &Process::ProcessModel::controlOutletRemoved, this,
      &NodeItem::resetOutlets);
  connect(
      &process, &Process::ProcessModel::outletsChanged, this, &NodeItem::resetOutlets);

  updateTooltip();
}

void NodeItem::updateTooltip()
{
  if(!m_fx || m_fx->toolTip().isEmpty())
  {
    auto& p = this->m_context.app.interfaces<Process::ProcessFactoryList>();
    const auto& desc = p.get(m_model.concreteKey())->descriptor(m_model);

    bool has_name = !desc.prettyName.isEmpty();
    bool has_desc = !desc.description.isEmpty();
    bool has_link = !desc.documentationLink.isEmpty();
    QString str;
    if(has_name)
    {
      str += desc.prettyName;
      str += "\n";
    }
    if(has_desc)
    {
      str += desc.description;
      str += "\n";
    }
    if(has_link)
    {
      str += QStringLiteral("Press F1 to open the docs:\n%1")
                 .arg(desc.documentationLink.toString());
    }
    else
    {
      str += QStringLiteral("Press F1 to open the docs!");
    }

    this->setToolTip(str);
  }
  else if(m_fx)
  {
    this->setToolTip(m_fx->toolTip());
  }
}

void NodeItem::resetItem()
{
  qDeleteAll(m_inlets);
  m_inlets.clear();

  qDeleteAll(m_outlets);
  m_outlets.clear();

  delete m_resizeCorner;
  m_resizeCorner = nullptr;
  if(m_presenter)
  {
    QPointer<Process::LayerView> oldView = static_cast<Process::LayerView*>(m_fx);
    delete m_presenter;
    m_presenter = nullptr;
    if(oldView)
      delete oldView;
    m_fx = nullptr;
    QObject::disconnect(&m_model, &Process::ProcessModel::setSize, this, nullptr);
  }
  else
  {
    delete m_fx;
    m_fx = nullptr;
  }

  m_contentSize = QSizeF{minimalContentWidth(), minimalContentHeight()};
}

void NodeItem::resetInlets()
{
  // if(!m_presenter)
  //   return;
  qDeleteAll(m_inlets);
  m_inlets.clear();

  // We don't display ports on the left & right side
  // for normal items which are supposed to handle it
  if(dynamic_cast<Process::DefaultEffectItem*>(m_fx) && !m_presenter)
    return updateTitlePos();

  const qreal x = InletX0;
  qreal y = m_label ? InletY0 : InletY0 - 10.;
  auto& portFactory = score::GUIAppContext().interfaces<Process::PortFactoryList>();
  for(Process::Inlet* port : m_model.inlets())
  {
    if(port->displayHandledExplicitly)
      continue;

    Process::PortFactory* fact = portFactory.get(port->concreteKey());
    Dataflow::PortItem* item = fact->makePortItem(*port, m_context, this, this);
    item->setPos(x, y);
    item->setZValue(10);
    m_inlets.push_back(item);

    y += PortSpacing;
  }

  updateTitlePos();
}

bool NodeItem::contentShowsPort(const Process::Port& port) const noexcept
{
  if(!m_fx)
    return false;
  auto& ports = m_context.dataflow.ports();
  auto it = ports.find(&port);
  return it != ports.end() && it->second && m_fx->isAncestorOf(it->second);
}

void NodeItem::resetOutlets()
{
  // if(!m_presenter)
  //   return;
  qDeleteAll(m_outlets);
  m_outlets.clear();

  // We don't display ports on the left & right side
  // for normal items which are supposed to handle it
  if(dynamic_cast<Process::DefaultEffectItem*>(m_fx) && !m_presenter)
    return updateTitlePos();

  const qreal x = m_contentSize.width() + OutletX0;
  // Next to the inlet a fully custom item shows at its top-left
  qreal y = m_label ? OutletY0 : 5.;

  auto& portFactory = score::AppContext().interfaces<Process::PortFactoryList>();
  for(Process::Outlet* port : m_model.outlets())
  {
    if(port->displayHandledExplicitly || contentShowsPort(*port))
      continue;
    Process::PortFactory* fact = portFactory.get(port->concreteKey());
    auto item = fact->makePortItem(*port, m_context, this, this);
    item->setPos(x, y);
    item->setZValue(10);
    m_outlets.push_back(item);

    y += PortSpacing;
  }
}

void NodeItem::updateLabel()
{
  if(const auto& name = m_model.metadata().getName(); !name.isEmpty())
  {
    m_label->setText(m_model.metadata().touchedName() ? name : m_model.prettyName());
  }
  else if(const auto& label = m_model.metadata().getLabel(); !label.isEmpty())
  {
    m_label->setText(label);
  }
  else
  {
    m_label->setText(m_model.prettyShortName());
  }

  if(auto resizeable = dynamic_cast<score::ResizeableItem*>(m_fx))
  {
    resizeable->setMinimumWidth(minimalContentWidth());
  }
  QTimer::singleShot(2, this, &NodeItem::updateSize);
}

void NodeItem::updateTitlePos()
{
  if(!m_label)
    return;

  double x = FoldX0;
  if(!m_inlets.empty())
    x += InletX0;

  for(QGraphicsItem* icon :
      std::initializer_list<QGraphicsItem*>{
          m_fold, m_presetButton, m_stateButton, m_scriptButton, m_uiButton})
  {
    if(!icon)
      continue;
    icon->setPos({x, IconY0});
    x += Process::headerIconPitch;
  }

  m_label->setPos({x + SpacingIcon, TitleY0});
  updateTitleZone();
  updateTitleZone();
}

QSizeF NodeItem::size() const noexcept
{
  return m_contentSize;
}

void NodeItem::setSelected(bool s)
{
  m_selected = s;
  if(!s)
    clearFocus();
  // What it shows keeps the keyboard when the selection is set again
  else if(auto focused = scene() ? scene()->focusItem() : nullptr;
          !focused || !isAncestorOf(focused))
    setFocus();

  // Some processes draw their own ports: the dataflow plug-in knows them all
  auto& items = m_context.dataflow.ports();
  auto highlight = [&](const Process::Port* port) {
    if(auto it = items.find(port); it != items.end() && it->second)
      for(auto& cable : it->second->connectedCables())
        if(cable)
          cable->updateHighlight();
  };
  for(auto* port : m_model.inlets())
    highlight(port);
  for(auto* port : m_model.outlets())
    highlight(port);
  update();
}

QRectF NodeItem::contentRect() const noexcept
{
  if(!m_label)
  {
    return {
        0, 0, m_contentSize.width() + (hasRightSide() ? RightSideWidth : 0.),
        m_contentSize.height() + FooterHeight};
  }
  else
  {
    double x = 0;
    double y = -TitleHeight;
    double w = m_contentSize.width();
    const double h = m_contentSize.height() + TitleHeight + FooterHeight;
    if(!m_inlets.empty())
    {
      x -= LeftSideWidth;
      w += LeftSideWidth;
    }
    if(hasRightSide())
      w += RightSideWidth;
    return {x, y, w, h};
  }
}

void NodeItem::updateContentRect()
{
  updateResizeCorner();
  const QRectF r = contentRect().adjusted(-2., -2., 2., 2.);
  if(r == m_contentRect)
    return;
  m_contentRect = r;
  updateTitleZone();
  if(m_passThrough)
    m_passThrough->setRect(contentRect());
  geometryChanged();

  // A cable decides once whether each end is visible, and checks again only
  // when a port moves. The node is laid out in steps after its ports are
  // placed, and its growing does not move them: whatever they were found
  // outside of while the node was still empty has to be asked again.
  const auto& items = m_context.dataflow.ports();
  const auto recheck = [&](const Process::Port* port) {
    if(auto it = items.find(port); it != items.end() && it->second
       && isAncestorOf(it->second))
      for(const auto& cable : it->second->connectedCables())
        if(cable)
          cable->check();
  };
  for(const Process::Inlet* port : m_model.inlets())
    recheck(port);
  for(const Process::Outlet* port : m_model.outlets())
    recheck(port);
}

bool NodeItem::hasRightSide() const noexcept
{
  // A fully custom item lays out the outlets it does not draw itself in that
  // strip, possibly before m_outlets is filled
  return !m_outlets.empty()
         || ((m_model.flags() & Process::ProcessFlags::FullyCustomItem)
             && ossia::any_of(m_model.outlets(), [](const Process::Outlet* o) {
                  return !o->displayHandledExplicitly;
                }));
}

class NodeResizeCorner final : public QGraphicsItem
{
public:
  explicit NodeResizeCorner(NodeItem& node)
      : QGraphicsItem{&node}
      , m_node{node}
  {
    setAcceptedMouseButtons(Qt::LeftButton);
    setZValue(1000.);
    setCursor(score::Skin::instance().CursorScaleFDiag);
  }

  QRectF boundingRect() const override
  {
    constexpr qreal s = NodeItemGeometry::ResizeCornerSize;
    return {-s, -s, s, s};
  }
  void paint(QPainter* p, const QStyleOptionGraphicsItem*, QWidget*) override
  {
    p->setPen(Process::Style::instance().IntervalWarning().main.pen0_solid_round);
    p->drawLine(QPointF{-6., -2.}, QPointF{-2., -2.});
    p->drawLine(QPointF{-2., -6.}, QPointF{-2., -2.});
  }

protected:
  // The node does the resizing, as from its own corner
  void mousePressEvent(QGraphicsSceneMouseEvent* ev) override
  {
    ev->setPos(mapToParent(ev->pos()));
    m_node.m_resizeFromCorner = true;
    m_node.mousePressEvent(ev);
    m_node.m_resizeFromCorner = false;
  }
  void mouseMoveEvent(QGraphicsSceneMouseEvent* ev) override
  {
    ev->setPos(mapToParent(ev->pos()));
    m_node.mouseMoveEvent(ev);
  }
  void mouseReleaseEvent(QGraphicsSceneMouseEvent* ev) override
  {
    ev->setPos(mapToParent(ev->pos()));
    m_node.mouseReleaseEvent(ev);
  }
  // The corner holds the grab: a release the scene drops must still end the
  // node's gesture
  bool sceneEvent(QEvent* ev) override
  {
    if(ev->type() == QEvent::UngrabMouse)
      m_node.sceneEvent(ev);
    return QGraphicsItem::sceneEvent(ev);
  }

private:
  NodeItem& m_node;
};

void NodeItem::updateResizeCorner()
{
  const bool wanted = m_presenter && !hasRightSide();
  if(!wanted)
  {
    delete m_resizeCorner;
    m_resizeCorner = nullptr;
    return;
  }
  if(!m_resizeCorner)
    m_resizeCorner = new NodeResizeCorner{*this};
  m_resizeCorner->setPos(m_contentSize.width(), m_contentSize.height());
}

QRectF NodeItem::boundingRect() const
{
  return m_contentRect.adjusted(-2., -2., 2., 2.);
}

//! Redraw for a fold state that has already been decided by the model.
void NodeItem::applyFold(bool folded)
{
  if(!m_fold || folded == m_folded)
    return;

  // setState() deliberately does not re-emit toggled(), so this cannot loop
  // back into the command that brought us here.
  m_fold->setState(!folded);

  resetItem();

  m_folded = folded;
  if(!m_folded)
  {
    createContentItem();
  }
  else
  {
    createFoldedItem();
  }

  QTimer::singleShot(1, this, [this] {
    resetInlets();
    resetOutlets();

    resizeAsync();
  });
}

void NodeItem::createFoldedItem()
{
  if(m_fx)
    return;

  auto& ctx = m_context;
  auto& model = m_model;
  // Body
  score::ResizeableItem* resizeable{};
  {
    auto fx = new Process::DefaultEffectItem{true, model, ctx, this};
    m_fx = fx;
    m_contentSize = m_fx->boundingRect().size(); // FIXME async, size is not set yet
    resizeable = fx;
  }
  setupItem(resizeable);
}

void NodeItem::createContentItem()
{
  if(m_fx)
    return;

  auto& ctx = m_context;
  auto& model = m_model;
  // Body
  auto& fact = ctx.app.interfaces<Process::LayerFactoryList>();
  score::ResizeableItem* resizeable{};
  if(auto factory = fact.findDefaultFactory(model))
  {
    if(auto fx = factory->makeItem(model, ctx, this))
    {
      m_fx = fx;
      m_contentSize = m_fx->boundingRect().size(); // FIXME async, size is not set yet
      resizeable = fx;
    }
    else if(auto fx = factory->makeLayerView(model, ctx, this))
    {
      m_fx = fx;
      m_presenter = factory->makeLayerPresenter(model, fx, ctx, this);
      // The node takes the files dropped on it, its view among them
      fx->takesFileDrop = {};
      m_contentSize = m_model.size();
      m_presenter->setWidth(m_contentSize.width(), m_contentSize.width());
      m_presenter->setHeight(m_contentSize.height());

      // TODO review the resizing heuristic...
      if(m_presenter)
      {
        ::bind(model, Process::ProcessModel::p_size{}, this, [this](QSizeF s) {
          if(s != m_contentSize)
            setSize(s);
        });
          connect(m_presenter, &Process::LayerPresenter::contextMenuRequested, this, [this] (QPoint pos, QPointF sp) {
              auto menu = new QMenu;
              auto& reg = score::GUIAppContext()
                              .applicationPlugin<Process::ApplicationPlugin>()
                              .layerContextMenuRegistrar();

              m_presenter->fillContextMenu(*menu, pos, sp, reg);
              if(menu->actions().size() > 0) {
                menu->exec(pos);
                menu->close();
              }

              menu->deleteLater();
          }, Qt::QueuedConnection);
      }
    }
  }

  if(!m_fx)
  {
    auto fx = new Process::DefaultEffectItem{false, model, ctx, this};
    m_fx = fx;
    m_contentSize = m_fx->boundingRect().size(); // FIXME async, size is not set yet
    resizeable = fx;
  }

  setupItem(resizeable);
}

void NodeItem::resizeAsync()
{
  updateTitlePos();
  if(auto resizeable = dynamic_cast<score::ResizeableItem*>(m_fx))
  {
    resizeable->setMinimumWidth(minimalContentWidth());
    // Needed to leave some time for defaulteffectitem
    QTimer::singleShot(2, this, [this] {
      updateSize();
      updateZoomRatio();
    });
  }
  else
  {
    QMetaObject::invokeMethod(this, [this] {
      updateSize();
      updateZoomRatio();
    });
  }
}

void NodeItem::recreate()
{
  resetItem();
  qDeleteAll(this->childItems());
  m_resizeCorner = nullptr;
  m_stateButton = nullptr;
  m_passThrough = nullptr;
  m_scriptButton = nullptr;
  m_uiButton = nullptr;
  m_presetButton = nullptr;
  m_open.reset();
  m_title = nullptr;
  m_label = nullptr;
  m_fold = nullptr;
  disconnect(&this->m_model, nullptr, this, nullptr);
  disconnect(&this->m_model.selection, nullptr, this, nullptr);
  disconnect(&this->m_model.metadata(), nullptr, this, nullptr);

  if(this->m_model.flags() & Process::ProcessFlags::FullyCustomItem)
  {
    createWithoutDecorations();
  }
  else
  {
    createWithDecorations();
  }

  initConnections();
}

void NodeItem::setupItem(score::ResizeableItem* resizeable)
{
  // Positions / size
  double w = std::max(minimalContentWidth(), m_contentSize.width());
  double h = std::max(minimalContentHeight(), m_contentSize.height());
  m_contentSize = QSizeF{w, h};

  if(resizeable)
  {
    if(auto lay = dynamic_cast<score::GraphicsLayout*>(resizeable))
    {
      const auto relayout = [this, lay] {
        // As GraphicsLayout::relayoutAround does: the items are placed in
        // the width they make, then aligned and stretched to it
        lay->layout();
        lay->fitChildrenRect();
        lay->centerContent();
        m_contentSize = lay->rect().size();

        resizeAsync();
      };
      connect(lay, &score::ResizeableItem::childrenSizeChanged, this, relayout);
      // The width of the title: what fills the layout's width fills it too
      connect(lay, &score::ResizeableItem::minimumWidthChanged, this, relayout);
    }
    connect(resizeable, &score::ResizeableItem::sizeChanged, this, [this](QSizeF sz) {
      double w = std::max(minimalContentWidth(), sz.width());
      double h = std::max(minimalContentHeight(), sz.height());
      m_contentSize = QSizeF{w, h};

      resizeAsync();
    });
  }

  // After the connections: the first minimum width is laid out too
  resizeAsync();
  publishSize();
}

double NodeItem::minimalContentWidth() const noexcept
{
  if(Q_UNLIKELY(!m_label))
  {
    if((m_inlets.size() + m_outlets.size()) <= 1)
      return 10.;
    else
      return 20.;
  }
  else
  {
    return std::max(
        75.0, m_label->pos().x() + m_label->boundingRect().width() + 6.
                  + (m_open ? titleIconWidth : 0.));
  }
}
double NodeItem::minimalContentHeight() const noexcept
{
  if(Q_UNLIKELY(!m_label))
    if(std::max(m_inlets.size(), m_outlets.size()) <= 1)
      return 10.;

  double h = 22.;
  if(!m_inlets.empty())
    h = std::max(h, m_inlets.back()->y() + 10.);
  if(!m_outlets.empty())
    h = std::max(h, m_outlets.back()->y() + 10.);
  return h;
}

void NodeItem::updateSize()
{
  if(m_model.flags() & Process::ProcessFlags::FullyCustomItem)
  {
    if(m_presenter)
      resizePresenter();
    // A fully-custom item lays out its own inlets, so the node has to be at
    // least as wide as that item: keeping the width the title asked for draws
    // the border inside the item, and the outlets end up inside it. Short
    // titles are where this shows, since that is when the title is not what
    // decides the width.
    QSizeF sz{minimalContentWidth(), minimalContentHeight()};
    if(m_fx)
    {
      auto fx_sz = m_fx->boundingRect().size();
      sz.rwidth() = std::max(sz.width(), fx_sz.width());
      sz.rheight() = std::max(sz.height(), fx_sz.height());
    }
    if(sz != m_contentSize)
    {
      prepareGeometryChange();
      m_contentSize = sz;
      publishSize();
    }
    for(auto& outlet : m_outlets)
      outlet->setPos(m_contentSize.width() + OutletX0, outlet->pos().y());
    updateContentRect();
    update();
    if(auto sc = this->scene())
      sc->update();
    return;
  }

  if(!m_label)
  {
    if(auto sc = this->scene())
      sc->update();
    return;
  }
  QSizeF sz{minimalContentWidth(), minimalContentHeight()};
  if(m_fx)
  {
    auto fx_sz = m_fx->boundingRect().size();
    sz.rwidth() = std::max(sz.width(), fx_sz.width());
    sz.rheight() = std::max(sz.height(), fx_sz.height());
  }
  //if (sz != m_contentSize || !m_fx)
  {
    prepareGeometryChange();
    if(m_fx)
    {
      m_contentSize = sz;
      if(!m_presenter)
      {
        if(m_model.outlets().size() > 0 && m_model.inlets().size() == 0)
        {
          // Align right for the case where we only have a series of outlets
          updateContentRect();
          m_fx->setPos(m_contentRect.width() - m_fx->boundingRect().width(), 0);
        }
        else
        {
          m_fx->setPos(0, 0);
        }
      }
    }

    if(m_presenter)
      resizePresenter();

    if(m_scriptButton)
    {
      m_scriptButton->setParentItem(nullptr);
    }
    if(m_uiButton)
    {
      m_uiButton->setParentItem(nullptr);
    }

    for(auto& outlet : m_outlets)
    {
      outlet->setPos(m_contentSize.width() + OutletX0, outlet->pos().y());
    }

    if(m_scriptButton)
    {
      m_scriptButton->setParentItem(this);
    }
    if(m_uiButton)
    {
      m_uiButton->setParentItem(this);
    }
    updateTitlePos();
    updateContentRect();
    publishSize();
    update();
    if(auto sc = this->scene())
      sc->update();
  }
}

void NodeItem::publishSize()
{
  // Node placement (e.g. creating a process after another one) reads the size
  // off the model: keep it in sync with what is actually drawn. A folded node
  // must not overwrite the unfolded size it will go back to.
  if(m_folded)
  {
    const_cast<Process::ProcessModel&>(m_model).setFoldedSize(m_contentSize);
    return;
  }
  if(m_model.flags() & Process::ProcessFlags::FullyCustomItem)
    return;
  if(m_model.size() == m_contentSize)
    return;

  const_cast<Process::ProcessModel&>(m_model).setSize(m_contentSize);
}

void NodeItem::setSize(QSizeF sz)
{
  if(m_presenter)
  {
    // TODO: find a way to indicate to a model what will be the size of the
    // item
    //      - maybe set it without a command in that case ?
    prepareGeometryChange();
    m_contentSize = sz;

    if(m_scriptButton)
    {
      m_scriptButton->setParentItem(nullptr);
    }
    if(m_uiButton)
    {
      m_uiButton->setParentItem(nullptr);
    }

    resizePresenter();

    resetInlets();
    resetOutlets();
    auto cur_x = m_contentSize.width() + TopButtonX0;
    if(m_scriptButton)
    {
      m_scriptButton->setParentItem(this);
      m_scriptButton->setPos({cur_x, TopButtonY0});
      cur_x += UiX0 + SpacingIcon;
    }
    if(m_uiButton)
    {
      m_uiButton->setParentItem(this);
      m_uiButton->setPos({cur_x, TopButtonY0});
    }
  }
  if(auto resizeable = dynamic_cast<score::ResizeableItem*>(m_fx))
  {
    resizeable->setMinimumWidth(sz.width());
  }
  updateContentRect();
  update();
  if(auto sc = this->scene())
    sc->update();
}

const Id<Process::ProcessModel>& NodeItem::id() const noexcept
{
  return m_model.id();
}

QRectF NodeItem::measure(const Process::ProcessModel& model, const Process::Context& ctx)
{
  // Curves need a scene from the start
  QGraphicsScene scene;
  auto* const root = scene.addRect(QRectF{});
  NodeItem item{model, ctx, model.duration(), root};
  // The controls, then the ports, are made and laid out by queued calls.
  for(int i = 0; i < 2; i++)
  {
    if(auto content = dynamic_cast<QObject*>(item.m_fx))
      QCoreApplication::sendPostedEvents(content, QEvent::MetaCall);
    QCoreApplication::sendPostedEvents(&item, QEvent::MetaCall);
  }
  item.updateSize();
  return item.contentRect();
}

NodeItem::~NodeItem()
{
  clearDropCableHighlight();
  delete m_presenter;
}

void NodeItem::setParentDuration(TimeVal r)
{
  if(r != m_parentDuration)
  {
    m_parentDuration = r;
    updateZoomRatio();
  }
}

void NodeItem::setPlayPercentage(float f, TimeVal parent_dur)
{
  if(this->m_model.flags() & Process::ProcessFlags::FullyCustomItem)
    return;

  if(m_playPercentage != f)
  {
    // Comes from the interval -> if we are looping we make a small modulo of it
    if(m_model.loops() && m_model.loopDuration().impl > 0)
    {
      auto loopDur = m_model.loopDuration().impl;
      double playdur = double(f) * parent_dur.impl;
      f = std::fmod(playdur, loopDur) / loopDur;
      if(m_playPercentage != f)
      {
        m_playPercentage = f;
        update({12., -1., (m_contentSize.width() - 24.), 3.});
      }
    }
    else
    {
      f = ossia::clamp(f, 0.f, 1.f);
      if(m_playPercentage != f)
      {
        m_playPercentage = f;
        update({12., -1., (m_contentSize.width() - 24.) * f + 1., 3.});
      }
    }
  }
}

qreal NodeItem::width() const noexcept
{
  return m_contentSize.width();
}

qreal NodeItem::height() const
{
  return TitleHeight + m_contentSize.height() + FooterHeight;
}

void NodeItem::initConnections()
{
  auto& process = this->model();
  ::bind(process, Process::ProcessModel::p_position{}, this, [this](QPointF p) {
    if(p != pos())
      setPos(p);
  });

  auto on_sizeChanged = [this] {
    m_needResize = true;
    QTimer::singleShot(1, this, [this] {
      if(!m_needResize)
        return;
      m_needResize = false;
      resizeAsync();
    });
  };
  connect(&process, &Process::ProcessModel::controlAdded, this, on_sizeChanged);
  connect(&process, &Process::ProcessModel::controlRemoved, this, on_sizeChanged);
  connect(&process, &Process::ProcessModel::controlOutletAdded, this, on_sizeChanged);
  connect(&process, &Process::ProcessModel::controlOutletRemoved, this, on_sizeChanged);
  connect(&process, &Process::ProcessModel::inletsChanged, this, on_sizeChanged);
  connect(&process, &Process::ProcessModel::outletsChanged, this, on_sizeChanged);
  connect(&process, &Process::ProcessModel::flagsChanged, this, &NodeItem::recreate);
}

const ProcessModel& NodeItem::model() const noexcept
{
  return m_model;
}

void NodeItem::resizePresenter()
{
  m_presenter->setWidth(m_contentSize.width(), m_contentSize.width());
  m_presenter->setHeight(m_contentSize.height());
  updateZoomRatio();
}

void NodeItem::updateZoomRatio() const noexcept
{
  // The process at its own length, from its own start: one loop, or what it
  // holds (notes, points, a file), whatever the length of its box
  TimeVal dur = m_parentDuration;
  if(m_model.loops())
    dur = m_model.loopDuration();
  else if(const auto content = m_model.contentDuration(); content > TimeVal::zero())
    dur = content;
  if(m_presenter)
  {
    m_presenter->on_zoomRatioChanged(dur.impl / m_contentSize.width());
    // TODO investigate why this is necessary for scenario:
    m_presenter->parentGeometryChanged();
  }
}

bool NodeItem::isInSelectionCorner(QPointF p, QRectF r) const
{
  return (p.x() - r.x()) > (r.width() - 10.) && (p.y() - r.y()) > (r.height() - 10.);
}

void NodeItem::paint(
    QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
{
  auto& style = Process::Style::instance();
  const auto& skin = style.skin;
  const auto rect = m_contentRect;
  //painter->fillRect(boundingRect(), Qt::red);
  //return;
  const auto flags = this->m_model.flags();

  const auto& bset = skin.Emphasis5;
  const auto& fillbrush = !(flags & Process::ProcessFlags::NodeHasNoBackground)
                              ? skin.Emphasis5
                              : skin.TransparentBrush;
  const auto& brush = m_selected ? skin.Base2.darker
                      : m_hover  ? bset.lighter
                                 : bset.main;
  // Dashed while its presets load into it from the library
  const auto& pen = m_dropping       ? skin.Warn2.main.pen3_solid_round_round
                    : m_presetTarget ? skin.Base2.darker.pen3_dashed_flat_miter
                                     : brush.pen2_solid_round_round;

  painter->setRenderHint(QPainter::Antialiasing, true);

  // Body
  painter->setPen(pen);

#if defined(SCORE_DEBUG_REDRAWS)
  {
    QColor c;
    c.setRedF(0.5 * double(rand()) / RAND_MAX);
    c.setGreenF(0.5 * double(rand()) / RAND_MAX);
    c.setBlueF(0.5 * double(rand()) / RAND_MAX);
    c.setAlphaF(1.);
    painter->setBrush(c);
  }
#else
  painter->setBrush(fillbrush);
#endif

  painter->drawRoundedRect(rect, Corner, Corner);
  // Armed for recording: outlined in the record button's red
  if(Process::RecordArm::instance().armed(m_model))
  {
    painter->setPen(QPen{score::Skin::instance().Tender1.main.brush.color(), 2.});
    painter->setBrush(Qt::NoBrush);
    painter->drawRoundedRect(rect.adjusted(-1.5, -1.5, 1.5, 1.5), Corner + 1., Corner + 1.);
    painter->setPen(pen);
    painter->setBrush(fillbrush);
  }

  painter->setRenderHint(QPainter::Antialiasing, false);

  // Exec
  if(!(flags & Process::ProcessFlags::FullyCustomItem))
    if(m_playPercentage > 0.)
    {
      painter->setPen(style.IntervalPlayFill().main.pen1_solid_flat_miter);
      painter->drawLine(
          QPointF{12., -0.5}, QPointF{12. + (width() - 24.) * m_playPercentage, -0.5});
    }

  if(m_open)
    m_open->painted();

  // Resizing handle, in the right strip; NodeResizeCorner draws it otherwise
  if(m_presenter && hasRightSide())
  {
    const auto h = m_contentSize.height();
    const auto w = m_contentSize.width() + RightSideWidth;
    painter->setPen(style.IntervalWarning().main.pen0_solid_round);
    double start_x = w - 6.;
    double start_y = h - 6.;
    double center_x = w - 2.;
    double center_y = h - 2.;
    painter->drawLine(start_x, center_y, center_x, center_y);
    painter->drawLine(center_x, start_y, center_x, center_y);
  }
}

namespace
{
enum Interaction
{
  None,
  Move,
  Resize
} nodeItemInteraction{};
QSizeF origNodeSize{};
bool nodeDidMove{};
bool nodeSelectOnRelease{};
bool nodeSelectCumulation{};
//! Where the node was held, from its corner, when its drag out started.
QPointF nodeDragOutGrab{};
}

QRectF NodeItem::nameRect() const noexcept
{
  if(!m_label)
    return {};
  const double x = m_label->pos().x();
  return {x, m_contentRect.top(), m_contentRect.right() - x, TitleHeight};
}

void NodeItem::updateTitleZone()
{
  if(m_title)
    m_title->setRect(nameRect() & contentRect());
}

std::optional<TitleLine> NodeItem::title() const
{
  if(!m_label || !m_title->pointed())
    return std::nullopt;
  const auto& font = m_label->paintFont();
  const auto line = m_label->baseline();
  return TitleLine{
      .corner = m_label->pos()
                + QPointF{0., line ? *line - QFontMetricsF{font}.ascent() : 0.},
      .font = &font,
      .text = m_label->text(),
      .right = m_contentRect.right() - 4.,
      .image = !line,
      .icons = IconY0 + headerIconSize / 2.};
}

void NodeItem::mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event)
{
  if(m_open && event->button() == Qt::LeftButton
     && nameRect().contains(event->pos()))
  {
    event->accept();
    Process::showFullView(m_model);
    return;
  }
  QGraphicsItem::mouseDoubleClickEvent(event);
}

void NodeItem::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
  nodeItemInteraction = Interaction::None;
  if(event->button() == Qt::LeftButton)
  {
    nodeDidMove = false;
    if(m_presenter
       && (isInSelectionCorner(event->pos(), m_contentRect)
           || m_resizeFromCorner))
    {
      nodeItemInteraction = Interaction::Resize;
      origNodeSize = m_model.size();
    }
    else
    {
      nodeItemInteraction = Interaction::Move;
    }

    if(m_presenter && m_model.flags() & Process::ProcessFlags::ItemRequiresUniqueFocus)
    {
      m_context.focusDispatcher.focus(m_presenter);
    }
    {
      const bool cumulation = event->modifiers() & Qt::ControlModifier;

      // Membership of the selection stack, not ProcessModel::selection: the
      // latter is also set on a process that merely *contains* the selection --
      // clicking a port marks its parent node selected so that the node draws
      // its frame, while the stack holds only the port. Deferring on the flag
      // left such a node drawn as selected and yet impossible to drag, since
      // selectedProcesses() below reads the stack and would come back empty.
      const Selection current = m_context.selectionStack.currentSelection();
      if(current.contains(&m_model))
      {
        nodeSelectOnRelease = true;
        nodeSelectCumulation = cumulation;
      }
      else
      {
        nodeSelectOnRelease = false;
        Selection sel;
        if(cumulation)
          sel = current;
        sel.append(&m_model);
        score::SelectionDispatcher{m_context.selectionStack}.select(sel);
      }
    }
    event->accept();
  }
  else
  {
    return QGraphicsItem::mousePressEvent(event);
  }
}
namespace
{
static std::vector<const Process::ProcessModel*>
selectedProcesses(const score::DocumentContext& ctx)
{
  std::vector<const Process::ProcessModel*> ps;
  auto sel = ctx.selectionStack.currentSelection();
  ps.reserve(sel.size());
  for(auto& obj : sel)
    if(auto p = qobject_cast<Process::ProcessModel*>(obj))
    {
      ps.push_back(p);
    }
  return ps;
}
}
//! The single cable the node was let go on top of, if any: ambiguous drops
//! (more than one cable under the node) do nothing.
static const Process::Cable* cableUnder(const NodeItem& node, QRectF contentRect)
{
  auto sc = node.scene();
  if(!sc)
    return nullptr;

  const Process::Cable* res{};
  for(auto item : sc->items(node.mapToScene(contentRect.center())))
  {
    if(item->type() != Dataflow::CableItem::Type)
      continue;
    if(res)
      return nullptr;
    res = &static_cast<Dataflow::CableItem*>(item)->model();
  }
  return res;
}

void NodeItem::updateDropCableHighlight()
{
  Dataflow::CableItem* next{};
  if(canDropOnCableHandler)
  {
    if(auto* cbl = cableUnder(*this, m_contentRect))
    {
      if(canDropOnCableHandler(m_model, *cbl))
      {
        auto& cables = m_context.dataflow.cables();
        if(auto it = cables.find(cbl); it != cables.end())
          next = it->second;
      }
    }
  }

  if(next == m_dropCable)
    return;
  if(m_dropCable)
    m_dropCable->setDropTarget(false);
  m_dropCable = next;
  if(m_dropCable)
    m_dropCable->setDropTarget(true);
}

void NodeItem::clearDropCableHighlight()
{
  if(m_dropCable)
    m_dropCable->setDropTarget(false);
  m_dropCable = nullptr;
}

void NodeItem::mouseMoveEvent(QGraphicsSceneMouseEvent* event)
{
  if(nodeItemInteraction == Interaction::None)
    return QGraphicsItem::mouseMoveEvent(event);

  auto parent = this->parentItem();
  auto origp = parent->mapFromScene(event->buttonDownScenePos(Qt::LeftButton));
  auto p = parent->mapFromScene(event->scenePos());
  if(p != origp)
    nodeDidMove = true;

  if(nodeDidMove)
  {
    switch(nodeItemInteraction)
    {
      case Interaction::Resize: {
        const auto sz = origNodeSize + QSizeF{p.x() - origp.x(), p.y() - origp.y()};
        m_dispatcher.submit<Process::ResizeNode>(
            m_model, sz.expandedTo({minimalContentWidth(), minimalContentHeight()}));
        updateSize();
        // What it can be: a redo gives that too
        m_dispatcher.submit<Process::ResizeNode>(m_model, m_model.size());
        break;
      }
      case Interaction::Move: {
        auto procs = selectedProcesses(m_context);
        // The press put this node in the selection, so it is normally already
        // in here; a selection that somehow does not hold it would turn the
        // whole drag into a silent no-op rather than moving the node under the
        // mouse.
        if(!ossia::contains(procs, &m_model))
          procs.push_back(&m_model);
        const bool alone = procs.size() == 1;
        m_dispatcher.submit<Process::MoveNodes>(std::move(procs), p - origp);
        updateDropCableHighlight();

        // Past the edge of the view it is in (a host's layer clips its
        // nodes; else the whole widget), the move of a single node becomes a
        // drag and drop: it can go into another host, an interval or a
        // scenario. A selection of several moves within its view.
        if(!alone)
          break;
        if(auto w = event->widget(); w && isPastItsView(*event))
        {
          event->accept();
          nodeDragOutGrab = mapFromScene(event->scenePos()) - boundingRect().topLeft();
          // The drop can move the process, and this node goes with it: nothing
          // of it is used after this.
          startDragOut(w);
          return;
        }
        break;
      }
      default:
        break;
    }
  }
  event->accept();
}

bool NodeItem::isPastItsView(const QGraphicsSceneMouseEvent& event) const
{
  const QGraphicsItem* frame = parentItem();
  while(frame && !(frame->flags() & ItemClipsChildrenToShape))
    frame = frame->parentItem();
  // Over the panels there is nothing to drop it in: the node goes on, far away
  auto w = event.widget();
  return frame && w && w->rect().contains(w->mapFromGlobal(event.screenPos()))
         && !frame->sceneBoundingRect().contains(event.scenePos());
}

void NodeItem::startDragOut(QWidget* source)
{
  clearDropCableHighlight();
  m_dispatcher.rollback();
  nodeItemInteraction = Interaction::None;
  nodeDidMove = false;

  // As a slot header's drag: the process, its cables, where it is.
  JSONReader r;
  r.stream.StartObject();
  Process::copyProcess(r, m_model);
  r.obj["Path"] = score::IDocument::path(m_model);
  // The length of the box it gets when dropped in a scenario.
  const auto dur = m_model.duration();
  r.obj["Duration"] = dur > TimeVal::zero() ? dur.msec() : 5000.;
  r.obj["View"] = QStringLiteral("Nodal");
  // Where it is held from its corner, for a node view to put it under the
  // cursor as it was.
  r.obj["GrabX"] = nodeDragOutGrab.x();
  r.obj["GrabY"] = nodeDragOutGrab.y();
  r.stream.EndObject();

  auto mime = new QMimeData;
  mime->setData(score::mime::layerdata(), r.toByteArray());
  // The node goes away if the drop moves its process: nothing here is used
  // once the drag is over.
  auto drag = new QDrag{source};
  drag->setMimeData(mime);
  if(auto sc = scene())
  {
    const QRectF r = sceneBoundingRect();
    const qreal dpr = source->devicePixelRatioF();
    QPixmap pix{(r.size() * dpr).toSize()};
    pix.setDevicePixelRatio(dpr);
    pix.fill(Qt::transparent);
    {
      QPainter painter{&pix};
      painter.setOpacity(0.7);
      sc->render(&painter, QRectF{QPointF{}, r.size()}, r);
    }
    Process::setDragPicture(*drag, pix);
  }
  drag->exec();
  drag->deleteLater();
}

void NodeItem::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
  if(nodeItemInteraction == Interaction::None)
    return QGraphicsItem::mouseReleaseEvent(event);

  // The last move, unless the button comes up past the edge of the view: a
  // drag out only starts while it is held, and the node stays where it was
  // last seen.
  if(!(nodeItemInteraction == Interaction::Move && isPastItsView(*event)))
    mouseMoveEvent(event);

  clearDropCableHighlight();

  if(nodeDidMove)
  {
    // Part of the same macro as the move: dropping a node on a cable is a
    // single gesture and must undo as one.
    if(dropOnCableHandler && nodeItemInteraction == Interaction::Move)
    {
      if(auto cbl = cableUnder(*this, m_contentRect);
         cbl && (!canDropOnCableHandler || canDropOnCableHandler(m_model, *cbl)))
      {
        score::Dispatcher_T<MultiOngoingCommandDispatcher> disp{m_dispatcher};
        dropOnCableHandler(m_model, *cbl, disp);
      }
    }
    m_dispatcher.commit<Process::MoveNodesMacro>();
  }
  else if(nodeSelectOnRelease)
  {
    Selection sel = filterSelections(
        &m_model, m_context.selectionStack.currentSelection(), nodeSelectCumulation);
    score::SelectionDispatcher{m_context.selectionStack}.select(sel);
  }
  nodeSelectOnRelease = false;
  nodeDidMove = false;
  event->accept();
}

//! QEvent::UngrabMouse: the scene took the implicit grab away and there will be
//! no release to end the drag on -- most visibly when the button was let go
//! outside the window and the pointer then comes back in. Without this the
//! MoveNodes command stays open, and the next drag of this node updates *it*
//! instead of starting fresh, moving the node relative to the previous press.
bool NodeItem::sceneEvent(QEvent* event)
{
  if(event->type() == QEvent::UngrabMouse)
  {
    if(nodeItemInteraction != Interaction::None)
    {
      clearDropCableHighlight();
      if(nodeDidMove)
        m_dispatcher.commit<Process::MoveNodesMacro>();

      nodeItemInteraction = Interaction::None;
      nodeSelectOnRelease = false;
      nodeDidMove = false;
    }
  }
  return QGraphicsItem::sceneEvent(event);
}

void NodeItem::contextMenuEvent(QGraphicsSceneContextMenuEvent* event)
{
  // A control inside the node answers a right click itself, with its value
  // editor when the button is released, which a menu opened here would take
  // the mouse from. The frame, the title and the content's background open
  // the view's menu.
  if(auto s = scene(); s && m_fx)
  {
    QTransform t;
    if(auto* w = event->widget())
      if(auto* v = qobject_cast<QGraphicsView*>(w->parentWidget()))
        t = v->viewportTransform();
    for(auto* item :
        s->items(event->scenePos(), Qt::IntersectsItemShape, Qt::DescendingOrder, t))
    {
      if(item == this || item == m_fx)
        break;
      // Layouts and labels take no right click: what is under them counts
      if(m_fx->isAncestorOf(item) && (item->acceptedMouseButtons() & Qt::RightButton))
      {
        event->accept();
        return;
      }
    }
  }

  // The frame and title have no menu of their own: the view the node is in
  // gives its menu, which acts on the selected nodes, this one among them.
  if(!m_model.selection.get())
    score::SelectionDispatcher{m_context.selectionStack}.select(m_model);

  // Given to what holds the node, not to a node under it: that one would
  // select itself in turn.
  if(auto s = scene())
  {
    for(auto parent = parentItem(); parent; parent = parent->parentItem())
    {
      event->setPos(parent->mapFromScene(event->scenePos()));
      event->accept();
      s->sendEvent(parent, event);
      if(event->isAccepted())
        return;
    }
  }
  event->accept();
}

void NodeItem::hoverEnterEvent(QGraphicsSceneHoverEvent* event)
{
  if(m_presenter && isInSelectionCorner(event->pos(), m_contentRect))
  {
    auto& skin = score::Skin::instance();
    setCursor(skin.CursorScaleFDiag);
  }
  else
  {
    unsetCursor();
  }

  m_hover = true;
  update();
  event->accept();
}

void NodeItem::hoverMoveEvent(QGraphicsSceneHoverEvent* event)
{
  if(m_presenter && isInSelectionCorner(event->pos(), m_contentRect))
  {
    auto& skin = score::Skin::instance();
    setCursor(skin.CursorScaleFDiag);
  }
  else
  {
    unsetCursor();
  }
  event->accept();
}

void NodeItem::hoverLeaveEvent(QGraphicsSceneHoverEvent* event)
{
  unsetCursor();

  m_hover = false;
  update();
  event->accept();
}

void NodeItem::keyPressEvent(QKeyEvent* event)
{
  if(event->key() == Qt::Key_Down)
  {
    auto ports = Dataflow::getProcessPorts(this->m_model);
    if(!ports.empty())
    {
      score::SelectionDispatcher disp{m_context.selectionStack};
      disp.select(*ports.front());
    }
  }
  event->accept();
}

void NodeItem::keyReleaseEvent(QKeyEvent* event)
{
  event->accept();
}
void NodeItem::dragEnterEvent(QGraphicsSceneDragDropEvent* event)
{
  // Taken even when refused, so that the canvas under the node does not make
  // a new process of it: the move that follows shows that it is refused.
  m_dropping = FileDropOnProcess::nodeAccepts(m_model, *event->mimeData(), m_context.app);
  event->accept();
  update();
}

void NodeItem::dragMoveEvent(QGraphicsSceneDragDropEvent* event)
{
  // What is dragged does not change during the drag: decided on enter
  event->setAccepted(m_dropping);
}

void NodeItem::dragLeaveEvent(QGraphicsSceneDragDropEvent* event)
{
  m_dropping = false;
  event->accept();
  update();
}

void NodeItem::dropEvent(QGraphicsSceneDragDropEvent* event)
{
  m_dropping = false;
  event->accept();
  dropReceived(event->pos(), *event->mimeData());
  update();
}
}
