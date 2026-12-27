
#include <State/MessageListSerialization.hpp>

#include <Device/Node/NodeListMimeSerialization.hpp>

#include <Process/Commands/EditPort.hpp>
#include <Process/Dataflow/AddressAccessorEditWidget.hpp>
#include <Process/Dataflow/CableDragAutoScroller.hpp>
#include <Process/Dataflow/CableItem.hpp>
#include <Process/Dataflow/ControlClipboard.hpp>
#include <Process/Dataflow/PortContextMenu.hpp>
#include <Process/Dataflow/PortItem.hpp>
#include <Process/DocumentPlugin.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/Drop/FileDrop.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessContext.hpp>
#include <Process/ProcessHost.hpp>

#include <LocalTree/ScriptableReference.hpp>
#include <Process/Style/ScenarioStyle.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/application/ApplicationContext.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/graphics/TextItem.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/selection/SelectionStack.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/CursorTheme.hpp>

#include <core/application/ApplicationSettings.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QApplication>
#include <QCursor>
#include <QDrag>
#include <QGraphicsScene>
#include <Process/Dataflow/PortProbe.hpp>

#include <QGraphicsSceneHoverEvent>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsView>
#include <QKeyEvent>
#include <QMenu>
#include <QPointer>
#include <QMimeData>
#include <QPainter>

#include <cmath>
#include <limits>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Dataflow::PortItem)

namespace Dataflow
{
void onCreateCable(
    const score::DocumentContext& ctx, Dataflow::PortItem* p1, Dataflow::PortItem* p2);

namespace
{
static std::optional<Process::PortType> portDragType{};
enum PortDragDirection
{
  DragSourceIsInlet,
  DragSourceIsOutlet
} portDragDirection{};
static QLineF portDragLineCoords{};
static PortItem* magneticDropPort{};
static std::vector<Process::Cable*> portDragCables{};
static DroppedAwayCablesHandler dropped_away_cables{};
static PortDragLoop port_drag_loop{};

struct PortStyle
{
  Process::Style& skin = Process::Style::instance();
  const QBrush& nobrush = skin.NoBrush();

  std::array<QPixmap, 5> SmallEllipsesIn;
  std::array<QPixmap, 5> LargeEllipsesIn;

  std::array<QPixmap, 5> SmallEllipsesOut;
  std::array<QPixmap, 5> LargeEllipsesOut;

  std::array<QPixmap, 5> SmallEllipsesInLight;
  std::array<QPixmap, 5> LargeEllipsesInLight;

  std::array<QPixmap, 5> SmallEllipsesOutLight;
  std::array<QPixmap, 5> LargeEllipsesOutLight;

  std::array<QPixmap, 5> Address_Inlet_NoCable;
  std::array<QPixmap, 5> Address_Inlet_Cable;
  std::array<QPixmap, 5> Address_Outlet_NoCable;
  std::array<QPixmap, 5> Address_Outlet_Cable;

  QPainterPath down_arrow;
  QPainterPath up_arrow;
  QPainterPath down_arrow_zoom;
  QPainterPath up_arrow_zoom;

  static constexpr int penSet(Process::PortType t) noexcept
  {
    switch(t)
    {
      case Process::PortType::Audio:
        return 0;
      case Process::PortType::Message:
        return 1;
      case Process::PortType::Midi:
        return 2;
      case Process::PortType::Texture:
        return 3;
      case Process::PortType::Geometry:
        return 4;
      default:
        return 1;
    }
  }

  struct PenSet
  {
    const QPen& pen_base;
    const QPen& pen_cosmetic_nodot;
    const QPen& pen_cosmetic_dot;
    const QPen& pen_light;
    const QBrush& brush_base;
    const QBrush& brush_light;
  };
  std::array<PenSet, 5> pen_sets;

  static std::array<PenSet, 5> makePenSets()
  {
    static const bool vector_gui = score::AppContext().applicationSettings.vector_gui;
    auto& skin = Process::Style::instance();
    const auto& audiopen = skin.AudioPortPen();
    auto audiocolor = audiopen.color();
    static auto audiopen_cosmetic_nodot
        = vector_gui ? skin.skin.Port1.main.pen1 : skin.skin.Port1.main.pen1;
    static auto audiopen_cosmetic_dot = audiopen_cosmetic_nodot;
    audiocolor.setAlphaF(0.25);
    audiopen_cosmetic_dot.setColor(audiocolor);

    const auto& datapen = skin.DataPortPen();
    auto datacolor = datapen.color();
    static auto datapen_cosmetic_nodot
        = vector_gui ? skin.skin.Port2.main.pen1 : skin.skin.Port2.main.pen1;
    static auto datapen_cosmetic_dot = datapen_cosmetic_nodot;
    datacolor.setAlphaF(0.25);
    datapen_cosmetic_dot.setColor(datacolor);

    const auto& midipen = skin.MidiPortPen();
    auto midicolor = midipen.color();
    static auto midipen_cosmetic_nodot
        = vector_gui ? skin.skin.Port3.main.pen1 : skin.skin.Port3.main.pen_cosmetic;
    static auto midipen_cosmetic_dot = midipen_cosmetic_nodot;
    midicolor.setAlphaF(0.25);
    midipen_cosmetic_dot.setColor(midicolor);

    const auto& texturepen = skin.TexturePortPen();
    auto texturecolor = texturepen.color();
    static auto texturepen_cosmetic_nodot = vector_gui
                                                ? skin.skin.Port4.main.pen1
                                                : skin.skin.Port4.main.pen_cosmetic;
    static auto texturepen_cosmetic_dot = texturepen_cosmetic_nodot;
    texturecolor.setAlphaF(0.25);
    texturepen_cosmetic_dot.setColor(texturecolor);

    const auto& geometrypen = skin.GeometryPortPen();
    auto geometrycolor = geometrypen.color();
    static auto geometrypen_cosmetic_nodot = vector_gui
                                                 ? skin.skin.Port5.main.pen1
                                                 : skin.skin.Port5.main.pen_cosmetic;
    static auto geometrypen_cosmetic_dot = geometrypen_cosmetic_nodot;
    geometrycolor.setAlphaF(0.25);
    geometrypen_cosmetic_dot.setColor(geometrycolor);

    const auto& audiopen_light = skin.skin.Port1.lighter180.pen1_5;
    const auto& datapen_light = skin.skin.Port2.lighter180.pen1_5;
    const auto& midipen_light = skin.skin.Port3.lighter180.pen1_5;
    const auto& texturepen_light = skin.skin.Port4.lighter180.pen1_5;
    const auto& geometrypen_light = skin.skin.Port5.lighter180.pen1_5;
    const auto& audiobrush = skin.skin.Port1.main.brush;
    const auto& databrush = skin.skin.Port2.main.brush;
    const auto& midibrush = skin.skin.Port3.main.brush;
    const auto& texturebrush = skin.skin.Port4.main.brush;
    const auto& geometrybrush = skin.skin.Port5.main.brush;
    const auto& audiobrush_light = skin.skin.Port1.lighter.brush;
    const auto& databrush_light = skin.skin.Port2.lighter.brush;
    const auto& midibrush_light = skin.skin.Port3.lighter.brush;
    const auto& texturebrush_light = skin.skin.Port4.lighter.brush;
    const auto& geometrybrush_light = skin.skin.Port5.lighter.brush;

    return {
        PenSet{
            audiopen, audiopen_cosmetic_nodot, audiopen_cosmetic_dot, audiopen_light,
            audiobrush, audiobrush_light},
        PenSet{
            datapen, datapen_cosmetic_nodot, datapen_cosmetic_dot, datapen_light,
            databrush, databrush_light},
        PenSet{
            midipen, midipen_cosmetic_nodot, midipen_cosmetic_dot, midipen_light,
            midibrush, midibrush_light},
        PenSet{
            texturepen, texturepen_cosmetic_nodot, texturepen_cosmetic_dot,
            texturepen_light, texturebrush, texturebrush_light},
        PenSet{
            geometrypen, geometrypen_cosmetic_nodot, geometrypen_cosmetic_dot,
            geometrypen_light, geometrybrush, geometrybrush_light},
    };
  }

  static constexpr qreal smallRadius = 3.;
  static constexpr qreal largeRadius = 5.;
  static constexpr QRectF smallEllipse{3., 3., 2. * smallRadius, 2. * smallRadius};
  static constexpr QRectF largeEllipse{1., 1., 2. * largeRadius, 2. * largeRadius};
  PortStyle()
      : pen_sets{makePenSets()}
  {
    const qreal dpi = qApp->devicePixelRatio();
    const qreal sz = dpi * 13.;

#define DRAW_TO_PIXMAP_SETUP                                \
  QImage temp(sz, sz, QImage::Format_ARGB32_Premultiplied); \
  temp.fill(Qt::transparent);                               \
  temp.setDevicePixelRatio(dpi);                            \
  QPainter p(&temp);                                        \
  p.setRenderHint(QPainter::Antialiasing, true);

#define DRAW_TO_PIXMAP_TEARDOWN(Image) Image = QPixmap::fromImage(temp);

#define DRAW_ELLIPSE(Setup, Teardown, Image, Pen, Brush, Ellipse) \
  do                                                              \
  {                                                               \
    Setup;                                                        \
    p.setPen(Pen);                                                \
    p.setBrush(Brush);                                            \
    p.drawEllipse(Ellipse);                                       \
    Teardown(Image);                                              \
  } while(0)

#define DRAW_ELLIPSE_ADDR_IN(Setup, Teardown, Image, Pen, Brush, Ellipse)               \
  do                                                                                    \
  {                                                                                     \
    Setup;                                                                              \
    p.setPen(Pen);                                                                      \
    p.setBrush(Brush);                                                                  \
    p.drawEllipse(Ellipse);                                                             \
    p.setCompositionMode(QPainter::CompositionMode_Overlay);                            \
    p.drawLine(QPointF{3. / dpi, 3. / dpi}, QPointF{(sz - 4.) / dpi, (sz - 4.) / dpi}); \
    Teardown(Image);                                                                    \
  } while(0)
#define DRAW_ELLIPSE_ADDR_OUT(Setup, Teardown, Image, Pen, Brush, Ellipse)              \
  do                                                                                    \
  {                                                                                     \
    Setup;                                                                              \
    p.setPen(Pen);                                                                      \
    p.setBrush(Brush);                                                                  \
    p.drawEllipse(Ellipse);                                                             \
    p.setCompositionMode(QPainter::CompositionMode_ColorDodge);                         \
    p.drawLine(QPointF{3. / dpi, (sz - 4.) / dpi}, QPointF{(sz - 4.) / dpi, 3. / dpi}); \
    Teardown(Image);                                                                    \
  } while(0)

#define DRAW_ARROW_ADDR_INLET(Setup, Teardown, Image, Pen, Brush) \
  do                                                              \
  {                                                               \
    Setup;                                                        \
    p.setPen(Pen);                                                \
    p.setBrush(Brush);                                            \
    p.drawPath(down_arrow);                                       \
    Teardown(Image);                                              \
  } while(0)

#define DRAW_ARROW_ADDR_OUTLET(Setup, Teardown, Image, Pen, Brush) \
  do                                                               \
  {                                                                \
    Setup;                                                         \
    p.setPen(Pen);                                                 \
    p.setBrush(Brush);                                             \
    p.drawPath(up_arrow);                                          \
    Teardown(Image);                                               \
  } while(0)

    down_arrow.moveTo(4.5, 2.5);
    down_arrow.lineTo(4.5, 9.5);
    down_arrow.moveTo(2.5, 7.5);
    down_arrow.lineTo(4.5, 9.5);
    down_arrow.lineTo(6.5, 7.5);

    up_arrow.moveTo(4.5, 9.0);
    up_arrow.lineTo(4.5, 1.5);
    up_arrow.moveTo(2.5, 3.5);
    up_arrow.lineTo(4.5, 1.5);
    up_arrow.lineTo(6.5, 3.5);

    down_arrow_zoom.moveTo(4, 2.5);
    down_arrow_zoom.lineTo(4, 9.5);
    down_arrow_zoom.moveTo(2, 8.);
    down_arrow_zoom.lineTo(4, 9.5);
    down_arrow_zoom.lineTo(6, 7.5);

    up_arrow_zoom.moveTo(4.5, 9.0);
    up_arrow_zoom.lineTo(4.5, 1.5);
    up_arrow_zoom.moveTo(2.5, 3.);
    up_arrow_zoom.lineTo(4.5, 1.5);
    up_arrow_zoom.lineTo(6.5, 3.5);

    for(int i = 0; i < 5; i++)
    {
      auto& pens = pen_sets[i];

      // clang-format off
      DRAW_ELLIPSE(DRAW_TO_PIXMAP_SETUP, DRAW_TO_PIXMAP_TEARDOWN, SmallEllipsesIn[i], pens.pen_base, nobrush, smallEllipse);
      DRAW_ELLIPSE(DRAW_TO_PIXMAP_SETUP, DRAW_TO_PIXMAP_TEARDOWN, LargeEllipsesIn[i], pens.pen_base, nobrush, largeEllipse);
      DRAW_ELLIPSE(DRAW_TO_PIXMAP_SETUP, DRAW_TO_PIXMAP_TEARDOWN, SmallEllipsesOut[i], pens.pen_base, pens.brush_base, smallEllipse);
      DRAW_ELLIPSE(DRAW_TO_PIXMAP_SETUP, DRAW_TO_PIXMAP_TEARDOWN, LargeEllipsesOut[i], pens.pen_base, pens.brush_base, largeEllipse);
      DRAW_ELLIPSE(DRAW_TO_PIXMAP_SETUP, DRAW_TO_PIXMAP_TEARDOWN, SmallEllipsesInLight[i], pens.pen_light, nobrush, smallEllipse);
      DRAW_ELLIPSE(DRAW_TO_PIXMAP_SETUP, DRAW_TO_PIXMAP_TEARDOWN, LargeEllipsesInLight[i], pens.pen_light, nobrush, largeEllipse);
      DRAW_ELLIPSE(DRAW_TO_PIXMAP_SETUP, DRAW_TO_PIXMAP_TEARDOWN, SmallEllipsesOutLight[i], pens.pen_light, pens.brush_light, smallEllipse);
      DRAW_ELLIPSE(DRAW_TO_PIXMAP_SETUP, DRAW_TO_PIXMAP_TEARDOWN, LargeEllipsesOutLight[i], pens.pen_light, pens.brush_light, largeEllipse);

      DRAW_ARROW_ADDR_INLET(DRAW_TO_PIXMAP_SETUP,  DRAW_TO_PIXMAP_TEARDOWN, Address_Inlet_NoCable[i], pens.pen_cosmetic_nodot, nobrush);
      DRAW_ARROW_ADDR_INLET(DRAW_TO_PIXMAP_SETUP,  DRAW_TO_PIXMAP_TEARDOWN, Address_Inlet_Cable[i], pens.pen_cosmetic_dot, nobrush);
      DRAW_ARROW_ADDR_OUTLET(DRAW_TO_PIXMAP_SETUP, DRAW_TO_PIXMAP_TEARDOWN, Address_Outlet_NoCable[i], pens.pen_cosmetic_nodot, nobrush);
      DRAW_ARROW_ADDR_OUTLET(DRAW_TO_PIXMAP_SETUP, DRAW_TO_PIXMAP_TEARDOWN, Address_Outlet_Cable[i], pens.pen_cosmetic_dot, nobrush);
      // clang-format on
    }
  }
};
}
Q_GLOBAL_STATIC(const PortStyle, port_skin_p)
const QPixmap& PortItem::portImage(
    Process::PortType t, bool inlet, bool smol, bool light, bool addr) noexcept
{
  auto& pixmap_set = *port_skin_p;
  const int n = pixmap_set.penSet(t);

  if(Q_UNLIKELY(light))
  {
    if(inlet)
    {
      if(smol)
      {
        return pixmap_set.SmallEllipsesInLight[n];
      }
      else
      {
        return pixmap_set.LargeEllipsesInLight[n];
      }
    }
    else
    {
      if(smol)
      {
        return pixmap_set.SmallEllipsesOutLight[n];
      }
      else
      {
        return pixmap_set.LargeEllipsesOutLight[n];
      }
    }
  }
  else
  {
    if(inlet)
    {
      if(smol)
      {
        return pixmap_set.SmallEllipsesIn[n];
      }
      else
      {
        return pixmap_set.LargeEllipsesIn[n];
      }
    }
    else
    {
      if(smol)
      {
        return pixmap_set.SmallEllipsesOut[n];
      }
      else
      {
        return pixmap_set.LargeEllipsesOut[n];
      }
    }
  }
}

struct AddressPropagationItem : public QGraphicsItem
{
public:
  using QGraphicsItem::QGraphicsItem;
  Process::PortType type{};
  bool inlet{};
  bool has_address{};
  bool has_cables{};
  bool has_propagate{};

  QRectF boundingRect() const override { return {0, 0, 10, 10}; }
  // Drawn over the port, but only an indicator: the pointer goes to the port.
  QPainterPath shape() const override { return {}; }
  bool contains(const QPointF&) const override { return false; }
  bool collidesWithPath(const QPainterPath&, Qt::ItemSelectionMode) const override
  {
    return false;
  }
  void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
      override
  {
    if(!has_address && !has_propagate)
      return;

    painter->setRenderHint(QPainter::SmoothPixmapTransform, false);
    auto& arrows = *port_skin_p;
    const int n = arrows.penSet(type);
    static constexpr QPointF pos{0, 0};

    static const bool vector_gui = score::AppContext().applicationSettings.vector_gui;
    if(vector_gui)
    {
      auto scale = painter->transform().m22();
      auto& p = *painter;
      auto& Brush = arrows.nobrush;

      if(inlet)
      {
        if(has_address)
        {
          auto& Pen = has_cables ? arrows.pen_sets[n].pen_cosmetic_nodot
                                 : arrows.pen_sets[n].pen_cosmetic_nodot;
          p.setPen(Pen);
          p.setBrush(Brush);

          painter->setRenderHint(QPainter::Antialiasing, true);
          p.drawPath(scale > 1.1 ? arrows.down_arrow : arrows.down_arrow_zoom);
          painter->setRenderHint(QPainter::Antialiasing, false);
        }
      }
      else
      {
        if(has_propagate)
        {
          auto& Pen = arrows.pen_sets[n].pen_cosmetic_nodot;
          p.setPen(Pen);
          p.setBrush(Brush);
          painter->setRenderHint(QPainter::Antialiasing, true);
          p.drawPath(scale > 1.1 ? arrows.up_arrow : arrows.up_arrow_zoom);
          painter->setRenderHint(QPainter::Antialiasing, false);
        }
        else if(has_address)
        {
          auto& Pen = has_cables ? arrows.pen_sets[n].pen_cosmetic_nodot
                                 : arrows.pen_sets[n].pen_cosmetic_nodot;
          p.setPen(Pen);
          p.setBrush(Brush);
          painter->setRenderHint(QPainter::Antialiasing, true);
          p.drawPath(scale > 1.1 ? arrows.up_arrow : arrows.up_arrow_zoom);
          painter->setRenderHint(QPainter::Antialiasing, false);
        }
      }
    }
    else
    {
      if(inlet)
      {
        if(has_address)
        {
          if(has_cables)
          {
            painter->drawPixmap(pos, arrows.Address_Inlet_Cable[n]);
          }
          else
          {
            painter->drawPixmap(pos, arrows.Address_Inlet_NoCable[n]);
          }
        }
      }
      else
      {
        if(has_propagate)
        {
          painter->drawPixmap(pos, arrows.Address_Outlet_NoCable[n]);
        }
        else if(has_address)
        {
          if(has_cables)
          {
            painter->drawPixmap(pos, arrows.Address_Outlet_Cable[n]);
          }
          else
          {
            painter->drawPixmap(pos, arrows.Address_Outlet_NoCable[n]);
          }
        }
      }
    }
  }
};

PortItem* PortItem::clickedPort;
PortItem::PortItem(
    const Process::Port& p, const Process::Context& ctx, QGraphicsItem* parent)
    : QGraphicsItem{parent}
    , m_context{ctx}
    , m_port{p}
    , m_diam{8.}
    , m_inlet{bool(qobject_cast<const Process::Inlet*>(&p))}
    , m_highlight{false}
{
  auto& skin = score::Skin::instance();
  this->setCursor(skin.CursorPointingHand);
  this->setAcceptDrops(true);
  this->setAcceptHoverEvents(true);
  this->setFlag(QGraphicsItem::ItemSendsScenePositionChanges, true);
  this->setFlag(QGraphicsItem::ItemClipsToShape, false);
  this->setFlag(QGraphicsItem::ItemClipsChildrenToShape, false);
  this->setFlag(QGraphicsItem::ItemIsFocusable, true);
  const auto describe = [this, &p] {
    setToolTip(p.description().isEmpty() ? p.exposed() : p.description());
  };
  describe();
  con(p, &Process::Port::descriptionChanged, this, describe);
  con(p, &Process::Port::exposedChanged, this, describe);

  // Port address indicator item
  m_address = new AddressPropagationItem{this};
  m_address->type = p.type();
  m_address->inlet = bool(m_inlet);
  const auto fed = [&p] {
    auto in = qobject_cast<const Process::Inlet*>(&p);
    return (p.address().isSet() && !(in && in->addressUse() == Process::AddressUse::Off))
           || (in && in->sceneFollow() && !in->sceneFollow()->automatic);
  };
  m_address->has_address = fed();
  m_address->has_cables = !p.cables().empty();
  connect(
      &m_port, &Process::Port::addressChanged, this,
      [a = m_address, fed](const State::AddressAccessor&) {
    a->has_address = fed();
    a->update();
  });
  if(auto in = qobject_cast<const Process::Inlet*>(&p))
  {
    auto refresh = [this, fed] {
      m_address->has_address = fed();
      m_address->update();
      update();
    };
    connect(in, &Process::Inlet::sceneFollowChanged, this, refresh);
    connect(in, &Process::Inlet::addressUseChanged, this, refresh);
  }
  connect(&m_port, &Process::Port::cablesChanged, this, [port = &m_port, a = m_address] {
    a->has_cables = port->cables().size() > 0;
    a->update();
  });
  if(auto outlet = qobject_cast<const Process::Outlet*>(&m_port))
  {
    const auto refresh = [outlet, a = m_address] {
      a->has_propagate = Process::isPropagated(*outlet);
      a->update();
    };
    refresh();
    connect(outlet, &Process::Outlet::propagateChanged, this, refresh);
    connect(outlet, &Process::Port::cablesChanged, this, refresh);
    connect(outlet, &Process::Port::cableSwitched, this, refresh);
  }

  if(m_inlet)
    m_address->setPos(QPointF{-4., 2.});
  else
    m_address->setPos(QPointF{7., -1.});

  connect(&p, &QObject::destroyed, this, [] {
    qDebug("Port destroyed before its item");
    SCORE_ASSERT(false);
  });

  con(p.selection, &Selectable::changed, this, [this](bool b) {
    if(b)
      this->setFocus(Qt::OtherFocusReason);
    else
      this->clearFocus();

    for(const auto& cable : cables)
    {
      cable->setZValue(
          b || cable->model().selection.get() || cable->linksSelectedNode()
              ? CableItem::selectedZ
              : cable->restingZ());
    }
  });
  {
    auto& plug = ctx.dataflow;
    // Note : ports can exist multiple times due to the loop thing.
    // If a port already exists it becomes zombie-like.

    auto it = plug.ports().find(&p);
    if(it != plug.ports().end())
    {
      setVisible(false);
      setEnabled(false);
      return;
    }

    plug.ports().insert({&p, this});

    if(auto tree = ctx.findPlugin<LocalTree::ScriptableTreeBase>())
    {
      m_highlight = tree->emphasized(p);
      connect(tree, &LocalTree::ScriptableTreeBase::emphasisChanged, this, [this, tree] {
        setHighlight(tree->emphasized(m_port));
      });
    }

    Path<Process::Port> path = p;
    for(auto c : plug.cables())
    {
      if(c.first->source().unsafePath() == path.unsafePath())
      {
        if(c.second)
        {
          c.second->setSource(this);
          cables.push_back(c.second);
        }
        else
        {
          m_context.dataflow.createCable(*c.first, m_context, scene());
        }
      }
      else if(c.first->sink().unsafePath() == path.unsafePath())
      {
        if(c.second)
        {
          c.second->setTarget(this);
          cables.push_back(c.second);
        }
        else
        {
          m_context.dataflow.createCable(*c.first, m_context, scene());
        }
      }
    }

    QObject::connect(
        this, &Dataflow::PortItem::contextMenuRequested, this,
        [&](QPointF sp, QPoint p) {
      auto menu = new QMenu{};
      setupMenu(*menu, ctx);
      addControlValueActions(*menu, m_port, ctx);
      for(auto& fac : m_context.app.interfaces<Process::PortContextMenuFactoryList>())
        fac.setupMenu(*menu, m_port, m_context);
      addLearnAction(*menu, ctx);
      if(!menu->actions().empty())
        menu->exec(p);
      menu->deleteLater();
        });
  }
  setVisible(CableItem::g_cables_enabled);
}

PortItem::~PortItem()
{
  if(this == magneticDropPort)
    magneticDropPort = nullptr;
  if(this == clickedPort)
    clickedPort = nullptr;

  for(const auto& cable : cables)
  {
    if(!cable)
      continue;
    if(cable->source() == this)
      cable->setSource(nullptr);
    if(cable->target() == this)
      cable->setTarget(nullptr);
  }
  // An item whose deletion was deferred (deleteGraphicsItem) may outlive its
  // model port, and the item of a port later allocated at the same address:
  // only this item's own entry goes.
  auto& plug = m_context.dataflow;
  auto& p = plug.ports();
  auto it = p.find(&m_port);
  if(it != p.end() && it->second == this)
    p.erase(it);
}

void PortItem::setupMenu(QMenu&, const score::DocumentContext& ctx) { }

void PortItem::addLearnAction(QMenu& menu, const score::DocumentContext& ctx)
{
  if(!menu.actions().empty())
    menu.addSeparator();
  auto act = menu.addAction(QObject::tr("Learn address"));
  QObject::connect(act, &QAction::triggered, &m_port, [port = &m_port, &ctx] {
    // The dialog runs its own event loop: the port may go away meanwhile.
    QPointer<const Process::Port> guard = port;
    auto res = Process::learnAddress(ctx, QApplication::activeWindow());
    if(!res || !guard || res->address == port->address())
      return;
    CommandDispatcher<>{ctx.commandStack}.submit(
        new Process::ChangePortAddress{*port, std::move(res->address)});
  }, Qt::QueuedConnection);
}

void PortItem::setPortVisible(bool b)
{
  m_visible = b;
  resetPortVisible();
}
void PortItem::resetPortVisible()
{
  bool v = m_visible && CableItem::g_cables_enabled;
  if(v != isVisible())
    setVisible(v);
}

void PortItem::setHighlight(bool b)
{
  if(m_highlight == b)
    return;
  m_highlight = b;
  update();
}

QRectF PortItem::boundingRect() const
{
  // Generous on purpose: it is only used for repaints, culling and the
  // children layout, never for hit-testing (see shape()).
  constexpr auto max_diam = 20.;
  return {-3.5, -3.5, max_diam, max_diam};
}

QPainterPath PortItem::shape() const
{
  // The port is drawn as a 6px circle (10px while a cable is dragged over it)
  // centered on portCenter(); the hit zone is that circle, so that the hand
  // cursor, which the view picks from this shape, shows exactly over it.
  QPainterPath p;
  p.addEllipse(portCenter(), hitRadius, hitRadius);
  return p;
}

bool PortItem::contains(const QPointF& point) const
{
  return QLineF{portCenter(), point}.length() <= hitRadius;
}

bool PortItem::collidesWithPath(const QPainterPath& path, Qt::ItemSelectionMode mode) const
{
  if(mode != Qt::IntersectsItemShape && mode != Qt::ContainsItemShape)
    return QGraphicsItem::collidesWithPath(path, mode);

  QPainterPath hit = shape();
  if(isClipped())
    hit = hit.intersected(clipPath());
  if(hit.isEmpty())
    return false;
  return mode == Qt::IntersectsItemShape ? path.intersects(hit) : path.contains(hit);
}

QPointF PortItem::sceneCenter() const noexcept
{
  return mapToScene(portCenter());
}
void PortItem::paint(
    QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
{
  const bool small = m_diam == 8.;
  const bool addr = m_address->has_address;
  static const bool vector_gui = score::AppContext().applicationSettings.vector_gui;
  if(vector_gui)
  {
    static const auto& skin = Process::Style::instance();
    const auto& nobrush = skin.NoBrush();

    auto& pens = port_skin_p->pen_sets[port_skin_p->penSet(m_port.type())];

    painter->setPen(m_highlight ? pens.pen_light : pens.pen_base);
    painter->setBrush(addr ? pens.brush_base : nobrush);

    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->drawEllipse(small ? PortStyle::smallEllipse : PortStyle::largeEllipse);
    painter->setRenderHint(QPainter::Antialiasing, false);
  }
  else
  {
    const QPixmap& img = portImage(m_port.type(), m_inlet, small, m_highlight, addr);
    painter->drawPixmap(0, 0, img);
  }
}

void PortItem::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
  // The scene gives the press to the port when the pixel under the pointer
  // touches shape(): the same test that shows the hand cursor, so the exact
  // point must not be checked again here.
  if(event->button() == Qt::RightButton)
    contextMenuRequested(event->scenePos(), event->screenPos());
  event->accept();
}

// 'PORT': the key of the data marking a port's row
static constexpr int portRowDataKey = 0x504f5254;

void setPortRow(QGraphicsItem& row) noexcept
{
  row.setData(portRowDataKey, true);
}

PortItem* portOfRow(const QGraphicsItem& item) noexcept
{
  // The row is the parent of its port, label and control; a control can be
  // made of a few levels of items.
  int depth = 0;
  for(auto* it = &item; it && depth < 8; it = it->parentItem(), ++depth)
  {
    if(!it->data(portRowDataKey).toBool())
      continue;
    for(auto* child : it->childItems())
      if(child->type() == PortItem::Type)
        return static_cast<PortItem*>(child);
    return nullptr;
  }
  return nullptr;
}

//! The last dragAttractionRadius, for the moves that come without an event
//! (scrolling)
static double portDragRadius = 8.;
//! Half the side of the square around the cursor where a port attracts a
//! cable, in scene units: a fixed distance on screen, whatever the view's zoom.
static double dragAttractionRadius(const QGraphicsSceneEvent& event)
{
  constexpr double screenRadius = 8.;
  portDragRadius = screenRadius;
  if(auto w = event.widget())
    if(auto view = qobject_cast<QGraphicsView*>(w->parentWidget()))
      if(const double scale = view->transform().m11(); scale > 0.)
        portDragRadius = screenRadius / scale;
  return portDragRadius;
}

PortItem* portDragTarget(
    QGraphicsScene& scene, QPointF pt, double radius, Process::PortType type,
    bool toInlet, const PortItem* source)
{
  const auto accepts = [&](const PortItem& port) {
    return &port != source && port.m_inlet == toInlet && port.port().type() == type;
  };

  // What the cursor is over wins over what is only near it: a port's circle,
  // even under the control of another row, then the row of a port's label and
  // control, the topmost one.
  const auto under = scene.items(pt);
  for(auto* item : under)
    if(item->type() == PortItem::Type)
      if(auto port = safe_cast<PortItem*>(item); accepts(*port))
        return port;
  for(auto* item : under)
  {
    if(auto port = portOfRow(*item))
    {
      if(accepts(*port))
        return port;
      break;
    }
  }

  // Else the compatible port closest to the cursor, if close enough
  PortItem* closest{};
  double closestLength = std::numeric_limits<double>::max();
  for(auto item : scene.items(
          QRectF{pt.x() - radius, pt.y() - radius, 2. * radius, 2. * radius}))
  {
    if(item->type() != PortItem::Type)
      continue;
    auto port = safe_cast<PortItem*>(item);
    if(!accepts(*port))
      continue;
    if(double length = QLineF{port->sceneCenter(), pt}.length(); length < closestLength)
    {
      closestLength = length;
      closest = port;
    }
  }
  return closest;
}

CableDropItem::~CableDropItem() = default;

static CableDropItem*
cableDropAt(QGraphicsScene& scene, QPointF pt, Process::PortType type, bool toInlet)
{
  for(auto* item : scene.items(pt))
    if(item->type() == CableDropItem::Type)
      if(auto drop = static_cast<CableDropItem*>(item); drop->acceptsCable(type, toInlet))
        return drop;
  return nullptr;
}

static void setMagneticDropPort(PortItem& port)
{
  portDragLineCoords.setP2(port.sceneCenter());
  magneticDropPort = &port;
  magneticDropPort->m_diam = 12;
  magneticDropPort->update();
}

static void updateDragLineCoords(QGraphicsScene& scene, QPointF pt, double radius)
{
  // The source port may have moved in the scene since the drag started (the
  // nodal canvas pans its items when auto-scrolling): follow it.
  if(PortItem::clickedPort)
    portDragLineCoords.setP1(PortItem::clickedPort->sceneCenter());

  if(magneticDropPort)
  {
    magneticDropPort->m_diam = 8;
    magneticDropPort->update();
  }

  if(portDragType)
  {
    if(auto port = portDragTarget(
           scene, pt, radius, *portDragType, portDragDirection == DragSourceIsOutlet,
           PortItem::clickedPort))
    {
      setMagneticDropPort(*port);
      return;
    }
    if(auto drop = cableDropAt(
           scene, pt, *portDragType, portDragDirection == DragSourceIsOutlet))
    {
      magneticDropPort = nullptr;
      portDragLineCoords.setP2(drop->cableEnd());
      return;
    }
  }
  magneticDropPort = nullptr;
  portDragLineCoords.setP2(pt);
}
struct DragLine : QGraphicsLineItem
{
public:
  DragLine(QLineF f)
      : QGraphicsLineItem{f}
  {
    setPen(QPen(
        QBrush{qRgb(200, 200, 210)}, 2, Qt::PenStyle::SolidLine,
        Qt::PenCapStyle::RoundCap, Qt::PenJoinStyle::RoundJoin));

    setAcceptHoverEvents(true);
  }
  void hoverEnterEvent(QGraphicsSceneHoverEvent* event) override
  {
    updateDragLineCoords(*scene(), event->scenePos(), dragAttractionRadius(*event));
    setLine(portDragLineCoords);
  }
  void hoverMoveEvent(QGraphicsSceneHoverEvent* event) override
  {
    updateDragLineCoords(*scene(), event->scenePos(), dragAttractionRadius(*event));
    setLine(portDragLineCoords);
  }
  void hoverLeaveEvent(QGraphicsSceneHoverEvent* event) override
  {
    updateDragLineCoords(*scene(), event->scenePos(), dragAttractionRadius(*event));
    setLine(portDragLineCoords);
  }

  void paint(
      QPainter* painter, const QStyleOptionGraphicsItem* option,
      QWidget* widget = nullptr) override
  {
    painter->setRenderHint(QPainter::Antialiasing, true);
    QGraphicsLineItem::paint(painter, option, widget);
    painter->setRenderHint(QPainter::Antialiasing, false);
  }
};

static QGraphicsLineItem* portDragLine{};

//! Whether a port is within a few pixels of the drop, as seen on screen
static bool nearAnyPort(const QGraphicsSceneDragDropEvent& ev)
{
  constexpr double margin_px = 16.;
  auto* scene = portDragLine->scene();
  auto* view = ev.widget() ? qobject_cast<QGraphicsView*>(ev.widget()->parentWidget())
                           : nullptr;
  const QPoint at = view ? view->mapFromScene(ev.scenePos()) : QPoint{};
  const QRectF around
      = view ? view->mapToScene(QRect{at - QPoint(margin_px, margin_px),
                                      QSize(2 * margin_px, 2 * margin_px)})
                   .boundingRect()
             : QRectF{ev.scenePos() - QPointF{margin_px, margin_px},
                      QSizeF{2 * margin_px, 2 * margin_px}};
  for(auto* item : scene->items(around))
  {
    if(item->type() != QGraphicsItem::UserType + 700)
      continue;
    const auto* port = static_cast<PortItem*>(item);
    const QPointF d = view ? QPointF{view->mapFromScene(port->sceneCenter()) - at}
                           : port->sceneCenter() - ev.scenePos();
    if(std::hypot(d.x(), d.y()) <= margin_px)
      return true;
  }
  return false;
}

struct DragMoveFilter : QObject
{
public:
  // Scrolls the view when the cable is dragged against its edges; the scene
  // point under the cursor then changes so the drag line and the magnetic
  // target port are re-evaluated.
  CableDragAutoScroller autoScroller{[](QPointF scenePos) {
    if(portDragLine)
    {
      updateDragLineCoords(*portDragLine->scene(), scenePos, portDragRadius);
      portDragLine->setLine(portDragLineCoords);
    }
  }};

  bool eventFilter(QObject* watched, QEvent* event) override
  {
    if(event->type() == QEvent::GraphicsSceneDragMove)
    {
      auto ev = static_cast<QGraphicsSceneDragDropEvent*>(event);
      updateDragLineCoords(*portDragLine->scene(), ev->scenePos(), dragAttractionRadius(*ev));
      portDragLine->setLine(portDragLineCoords);
      autoScroller.track(ev->widget(), ev->scenePos());
      return false;
    }
    else if(event->type() == QEvent::GraphicsSceneDragLeave)
    {
      // The cursor left the view: no more drag-move events, but the drag goes
      // on. Keep scrolling from the cursor position while it stays close.
      autoScroller.continueFromCursor();
      return false;
    }
    else if(event->type() == QEvent::GraphicsSceneDrop)
    {
      autoScroller.stop();
      auto ev = static_cast<QGraphicsSceneDragDropEvent*>(event);
      updateDragLineCoords(*portDragLine->scene(), ev->scenePos(), dragAttractionRadius(*ev));

      if(magneticDropPort)
      {
        magneticDropPort->dropEvent(ev);

        // Creating the cable may rebuild the process's ports, taking the item
        // we just dropped on with them - ~PortItem clears the global.
        if(magneticDropPort)
        {
          magneticDropPort->m_diam = 8;
          magneticDropPort->update();
        }
        portDragType = std::nullopt;
        return true;
      }

      if(auto drop = portDragType && PortItem::clickedPort
                         ? cableDropAt(
                               *portDragLine->scene(), ev->scenePos(), *portDragType,
                               portDragDirection == DragSourceIsOutlet)
                         : nullptr)
      {
        const auto cables = portDragCables;
        portDragType = std::nullopt;
        drop->dropCable(PortItem::clickedPort->port(), cables);
        ev->accept();
        return true;
      }

      if(!portDragCables.empty())
      {
        // Cables pulled off their port and let go of away from any port go
        // away. Whatever is under the cursor does not get the drop: a scenario
        // would make an automation of it. A drop that only just missed a port
        // keeps them, the margin being on screen whatever the zoom.
        if(!nearAnyPort(*ev) && PortItem::clickedPort && dropped_away_cables)
        {
          const auto cables = portDragCables;
          dropped_away_cables(
              score::IDocument::documentContext(PortItem::clickedPort->port()), cables);
        }
        ev->accept();
        portDragType = std::nullopt;
        return true;
      }
    }

    return QObject::eventFilter(watched, event);
  }
};

static DragMoveFilter* drag_move_filter{};

void setDroppedAwayCablesHandler(DroppedAwayCablesHandler h) noexcept
{
  dropped_away_cables = h;
}

void setPortDragLoop(PortDragLoop loop) noexcept
{
  port_drag_loop = loop;
}

void execPortDrag(QDrag* drag, Qt::DropActions actions)
{
  const QPointer<QDrag> d{drag};
  if(port_drag_loop)
    port_drag_loop(*d);
  else
    d->exec(actions);
  delete d.data();
}

std::span<Process::Cable* const> portDragMovedCables() noexcept
{
  return portDragCables;
}

bool portDragWantsOutlet() noexcept
{
  // The anchor is the end that stays: anchored on an inlet means the source is
  // the one moving, so the drop has to land on an outlet.
  return portDragDirection == DragSourceIsInlet;
}

void beginPortDrag(
    PortItem& anchor, QPointF scenePos, std::vector<Process::Cable*> movedCables)
{
  QPointer<QDrag> d{new QDrag{&anchor}};
  QMimeData* m = new QMimeData;
  portDragType = anchor.port().type();
  portDragDirection = anchor.m_inlet ? DragSourceIsInlet : DragSourceIsOutlet;
  portDragCables = std::move(movedCables);
  // From the center of the port circle to the cursor.
  portDragLineCoords = QLineF{anchor.sceneCenter(), scenePos};
  portDragLine = new DragLine{portDragLineCoords};

  anchor.scene()->installEventFilter(drag_move_filter = new DragMoveFilter{});
  anchor.scene()->addItem(portDragLine);
  PortItem::clickedPort = &anchor;
  m->setData(score::mime::port(), {});
  d->setMimeData(m);
  score::CursorTheme::instance().setDragCursors(*d);

  // NOTE ! from this point, one mustn't ever ever access any member from the PortItem.
  // This is because some drag actions may remove the port, by
  // e.g. moving the process somewhere else or something like that
  // Thus we put stuff in a lambda to make sure that we only access what is necessary
  [d, sc = anchor.scene(), self = &anchor] {
    QObject::connect(d, &QDrag::destroyed, self, [sc] {
      sc->removeEventFilter(drag_move_filter);
      PortItem::clickedPort = nullptr;
      portDragCables.clear();
      delete portDragLine;
      portDragLine = nullptr;
      delete drag_move_filter;
      drag_move_filter = nullptr;
    });

    execPortDrag(d);
    if(drag_move_filter)
    {
      sc->removeEventFilter(drag_move_filter);
      PortItem::clickedPort = nullptr;
      portDragCables.clear();
      delete portDragLine;
      portDragLine = nullptr;
      delete drag_move_filter;
      drag_move_filter = nullptr;
    }
      }();
}

void PortItem::mouseMoveEvent(QGraphicsSceneMouseEvent* event)
{
  event->accept();
  // Screen distance since the press: zoom-independent and starts from where
  // the button actually went down, not from the item's position in its parent.
  const auto dragged
      = (event->screenPos() - event->buttonDownScreenPos(Qt::LeftButton))
            .manhattanLength();
  if(dragged > QApplication::startDragDistance())
  {
    beginPortDrag(*this, event->scenePos());
  }
}

void PortItem::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
  // Still over the port, as the scene's hover tracking (the cursor's) sees it.
  if(isUnderMouse())
  {
    event->accept();
    switch(event->button())
    {
      case Qt::LeftButton: {
        score::SelectionDispatcher disp{m_context.selectionStack};
        disp.select(m_port);
        break;
      }
      default:
        break;
    }
  }
}

void PortItem::hoverEnterEvent(QGraphicsSceneHoverEvent* event)
{
  prepareGeometryChange();
  m_diam = 8.;
  update();
  if(auto* s = scene())
    Process::PortProbeHover::instance().enter(m_port, m_context, *s, sceneBoundingRect().center());
  event->accept();
}

void PortItem::hoverMoveEvent(QGraphicsSceneHoverEvent* event)
{
  event->accept();
}

void PortItem::hoverLeaveEvent(QGraphicsSceneHoverEvent* event)
{
  prepareGeometryChange();
  m_diam = 8.;
  update();
  Process::PortProbeHover::instance().leave();
  event->accept();
}

void PortItem::dragEnterEvent(QGraphicsSceneDragDropEvent* event)
{
  if(Process::isPlainFileDrag(*event->mimeData()))
  {
    // Only a file control takes a file: elsewhere, the node under the port
    // decides
    auto* file = qobject_cast<const Process::FileChooserBase*>(&this->port());
    if(!file)
    {
      event->ignore();
      return;
    }
    // Taken even when refused, which the move that follows shows
    if(const auto path = Process::singleDroppedFile(*event->mimeData());
       !path.isEmpty() && Process::fileInletAccepts(*file, path))
    {
      prepareGeometryChange();
      m_diam = 12.;
      update();
    }
    event->accept();
    return;
  }

  if(portDragType && *portDragType == this->port().type())
  {
    if((portDragDirection == DragSourceIsInlet && !this->m_inlet)
       || (portDragDirection == DragSourceIsOutlet && this->m_inlet))
    {
      prepareGeometryChange();
      m_diam = 12.;
      update();
    }
  }
  else
  {
    auto fmt = event->mimeData()->formats();
    if(fmt.contains(score::mime::messagelist()) || fmt.contains(score::mime::nodelist()))
    {
      prepareGeometryChange();
      m_diam = 12.;
      update();
    }
  }
  event->accept();
}

void PortItem::dragMoveEvent(QGraphicsSceneDragDropEvent* event)
{
  if(Process::isPlainFileDrag(*event->mimeData()))
  {
    auto* file = qobject_cast<const Process::FileChooserBase*>(&this->port());
    const auto path = Process::singleDroppedFile(*event->mimeData());
    event->setAccepted(
        file && !path.isEmpty() && Process::fileInletAccepts(*file, path));
    return;
  }
  event->accept();
}

void PortItem::dragLeaveEvent(QGraphicsSceneDragDropEvent* event)
{
  prepareGeometryChange();
  m_diam = 8.;
  update();
  event->accept();
}

ossia::small_vector<const Process::Port*, 16>
getProcessPorts(const Process::ProcessModel& proc)
{
  ossia::small_vector<const Process::Port*, 16> ports;
  auto& inlets = proc.inlets();
  auto& outlets = proc.outlets();
  ports.reserve(inlets.size() + outlets.size());
  ports.insert(ports.end(), inlets.begin(), inlets.end());
  ports.insert(ports.end(), outlets.begin(), outlets.end());
  return ports;
}

void PortItem::keyPressEvent(QKeyEvent* event)
{
  enum
  {
    Nothing,
    SelectCable,
    SelectPreviousPort,
    SelectNextPort
  } action{};

  switch(event->key())
  {
    // It's an inlet: cable is at the left
    case Qt::Key_Left:
      if(qobject_cast<const Process::Inlet*>(&m_port))
        action = SelectCable;
      break;
    case Qt::Key_Right:
      if(qobject_cast<const Process::Outlet*>(&m_port))
        action = SelectCable;
      break;
    case Qt::Key_Up:
      action = SelectPreviousPort;
      break;
    case Qt::Key_Down:
      action = SelectNextPort;
      break;
  }

  score::SelectionDispatcher disp{m_context.selectionStack};
  switch(action)
  {
    case Nothing:
      break;
    case SelectCable:
      if(!this->cables.empty())
        disp.select(this->cables.front()->model());
      break;
    case SelectPreviousPort: {
      if(auto proc = qobject_cast<Process::ProcessModel*>(m_port.parent()))
      {
        auto ports = getProcessPorts(*proc);
        auto it = ossia::find(ports, &m_port);
        SCORE_ASSERT(it != ports.end());
        if(it == ports.begin())
        {
          disp.select(*proc);
        }
        else
        {
          std::advance(it, -1);
          disp.select(**it);
        }
      }
      break;
    }
    case SelectNextPort: {
      if(auto proc = qobject_cast<Process::ProcessModel*>(m_port.parent()))
      {
        auto ports = getProcessPorts(*proc);
        auto it = ossia::find(ports, &m_port);
        SCORE_ASSERT(it != ports.end());
        std::advance(it, 1);
        if(it != ports.end())
          disp.select(**it);
      }
      break;
    }
  }

  event->accept();
}

void PortItem::keyReleaseEvent(QKeyEvent* event)
{
  event->accept();
}

QVariant
PortItem::itemChange(QGraphicsItem::GraphicsItemChange change, const QVariant& value)
{
  switch(change)
  {
    case QGraphicsItem::ItemScenePositionHasChanged:
      for(auto cbl : cables)
      {
        if(cbl)
          cbl->check();
      }
      break;
    case QGraphicsItem::ItemVisibleHasChanged:
    case QGraphicsItem::ItemSceneHasChanged:
      for(auto cbl : cables)
      {
        if(cbl)
          cbl->check();
      }
      break;
    default:
      break;
  }

  return QGraphicsItem::itemChange(change, value);
}

namespace
{
//! A port's name: a click selects the port, a drag starts a cable from it as
//! from the port itself, and a right click opens the port's menu.
class PortLabel final : public score::SimpleTextItem
{
public:
  PortLabel(const Process::Port& port, const score::BrushSet& brush, QGraphicsItem* parent)
      : score::SimpleTextItem{brush, parent}
      , m_port{port}
  {
    // The pointing hand stays the port's own: it says where a click lands a
    // cable end, which a label next to the port does not.
    setAcceptedMouseButtons(Qt::LeftButton | Qt::RightButton);
  }

private:
  //! The port item drawn next to this label: a sibling, in every layout.
  PortItem* portItem() const noexcept
  {
    if(auto* p = parentItem())
      for(auto* item : p->childItems())
        if(auto* port = dynamic_cast<PortItem*>(item); port && &port->port() == &m_port)
          return port;
    return nullptr;
  }

  void mousePressEvent(QGraphicsSceneMouseEvent* event) override
  {
    auto& ctx = score::IDocument::documentContext(m_port);
    ctx.selectionStack.pushNewSelection({const_cast<Process::Port*>(&m_port)});
    event->accept();
    if(event->button() == Qt::RightButton)
      if(auto* port = portItem())
        port->contextMenuRequested(event->scenePos(), event->screenPos());
  }

  void mouseMoveEvent(QGraphicsSceneMouseEvent* event) override
  {
    event->accept();
    const auto dragged
        = (event->screenPos() - event->buttonDownScreenPos(Qt::LeftButton))
              .manhattanLength();
    if(dragged > QApplication::startDragDistance())
      if(auto* port = portItem())
        beginPortDrag(*port, event->scenePos());
  }

  void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override { event->accept(); }

  const Process::Port& m_port;
};
}

score::SimpleTextItem* makePortLabel(const Process::Port& port, QGraphicsItem* parent)
{
  const auto& brush = Process::labelBrush(port);

  auto lab = new PortLabel{port, brush, parent};
  lab->setMaximumWidth(150.);
  setPortLabelText(*lab, port, Process::displayName(port));

  QObject::connect(&port.selection, &Selectable::changed, lab, [lab, &port](bool b) {
    lab->setColor(Process::labelBrush(port));
  });

  auto update
      = [lab, &port] { setPortLabelText(*lab, port, Process::displayName(port)); };
  QObject::connect(&port, &Process::Port::nameChanged, lab, update);
  QObject::connect(&port, &Process::Port::exposedChanged, lab, update);

  return lab;
}

void setPortLabelText(
    score::SimpleTextItem& label, const Process::Port& port, const QString& text)
{
  label.setText(text);
  const auto& desc = port.description();
  if(!label.elided())
    label.setToolTip(desc);
  else if(desc.isEmpty())
    label.setToolTip(text);
  else
    label.setToolTip(text + QLatin1Char('\n') + desc);
}

}

namespace Process
{
const score::Brush& portBrush(Process::PortType type)
{
  const auto& skin = score::Skin::instance();
  switch(type)
  {
    case Process::PortType::Audio:
      return skin.Port1;
    case Process::PortType::Message:
      return skin.Port2;
    case Process::PortType::Midi:
      return skin.Port3;
    case Process::PortType::Texture:
      return skin.Port4;
    case Process::PortType::Geometry:
      return skin.Port5;
    default:
      return skin.Warn1;
  }
}
const score::Brush& labelBrush()
{
  return score::Skin::instance().HalfLight;
}
const score::BrushSet& labelBrush(const Process::Port& p)
{
  if(!p.selection.get())
    return score::Skin::instance().HalfLight.main;
  else
    return score::Skin::instance().Base2.main;
}

}
