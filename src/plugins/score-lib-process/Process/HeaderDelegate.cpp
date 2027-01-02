#include <Process/Commands/Properties.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/PortFactory.hpp>
#include <Process/Dataflow/PortItem.hpp>
#include <Process/HeaderDelegate.hpp>
#include <Process/LiveTake.hpp>
#include <Process/NodeStateButton.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessHost.hpp>
#include <Process/Style/Pixmaps.hpp>
#include <Process/Style/ScenarioStyle.hpp>

#include <Effect/EffectLayer.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/graphics/GraphicWidgets.hpp>
#include <score/graphics/GraphicsItem.hpp>
#include <score/graphics/YPos.hpp>
#include <score/tools/Bind.hpp>
#include <score/tools/std/StringHash.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/hash_map.hpp>

#include <QCursor>
#include <QDebug>
#include <QGuiApplication>
#include <QApplication>
#include <QPainter>
#include <QTextLayout>
#include <QTextLine>
namespace std
{
template <>
struct hash<std::pair<QString, const QPen*>>
{
  std::size_t operator()(const std::pair<QString, const QPen*>& p) const noexcept
  {
    return qHash(p);
  }
};
}

#include <algorithm>

namespace Process
{

using GlyphCache = ossia::hash_map<std::pair<QString, const QPen*>, QPixmap>;

static GlyphCache& glyphCache() noexcept
{
  // FIXME LRU
  static GlyphCache cache;

  // The key has neither the font nor the devicePixelRatio in it, so drop the
  // whole cache rather than widen it. Each delegate also holds its own copy
  // of the result and has to ask again.
  static bool connected = false;
  if(!connected)
  {
    connected = true;
    QObject::connect(&score::Skin::instance(), &score::Skin::changed, qApp, [] {
      glyphCache().clear();
    });
  }
  return cache;
}

QPixmap makeGlyphs(const QString& glyph, const QPen& pen)
{
  auto& cache = glyphCache();

  auto k = std::make_pair(glyph, &pen);
  if(auto it = cache.find(k); it != cache.end())
    return it->second;

  QImage path;

  QTextLayout lay;
  lay.setFont(score::Skin::instance().Medium8Pt);
  lay.setText(glyph);
  lay.beginLayout();
  QTextLine line = lay.createLine();
  lay.endLayout();
  line.setPosition(QPointF{0., 0.});

  auto r = line.glyphRuns();
  if(r.size() >= 1)
  {
    auto rect = line.naturalTextRect();
    path = newImage(rect.width(), rect.height());

    QPainter p{&path};

    p.setPen(pen);
    p.drawGlyphRun(QPointF{0, 0}, r[0]);
  }

  const auto& res = cache.emplace(
      std::move(k), QPixmap::fromImage(std::move(path), Qt::NoFormatConversion));
  return res.first->second;
}

static double portY()
{
  return headerIconSize / 2. - 6.;
}

static double minPortWidth()
{
  return 20.;
}

static constexpr double name_gap = 4.;
static constexpr double name_top = 2.;

DefaultHeaderDelegate::DefaultHeaderDelegate(
    const Process::ProcessModel& m, const Process::Context& doc)
    : HeaderDelegate{m, doc}
{
  // In the order of those of a node
  if(!Process::ownedByHost(m_model))
    addButton(*Process::makePresetButton(m_model, m_context, this, this));
  m_state = new Process::NodeStateItem{m_model, m_context, this};
  addButton(*m_state);
  if(auto ui = Process::makeExternalUIButton(
         const_cast<Process::ProcessModel&>(m_model), m_context, this, this))
    addButton(*ui);

  if(m.flags() & Process::ProcessFlags::Snapshottable)
  {
    const auto& pixmaps = Process::Pixmaps::instance();
    auto snapshot = new score::QGraphicsPixmapButton{
        pixmaps.snapshot, pixmaps.snapshot, this};
    addButton(*snapshot);
  }
  m_leaveAt = m_buttons.size();
  if(Process::hasFullView(m_model, m_context))
  {
    m_title = new TitleZone{this, [this] {
      if(m_open)
        m_open->refresh();
    }};
    m_open = std::make_unique<FullViewIcon>(
        *m_title, [this] { return title(); }, [&m] { Process::showFullView(m); });
  }

  con(m_model, &Process::ProcessModel::prettyNameChanged, this, [this] {
    updateText();
    update();
  });

  con(m_model, &Process::ProcessModel::nodeStateChanged, this, [this] { layout(); });

  con(m_model, &Process::ProcessModel::controlAdded, this,
      &DefaultHeaderDelegate::updatePorts);
  con(m_model, &Process::ProcessModel::controlRemoved, this,
      &DefaultHeaderDelegate::updatePorts);
  con(m_model, &Process::ProcessModel::inletsChanged, this,
      &DefaultHeaderDelegate::updatePorts);
  updatePorts();

  con(m_model, &Process::ProcessModel::benchmark, this,
      [this](double d) { updateBench(d); });
  con(
      m_model.selection, &Selectable::changed, this,
      [this](bool b) {
    m_sel = b;
    updateText();
    update();
      },
      Qt::QueuedConnection);

  con(score::Skin::instance(), &score::Skin::changed, this, [this] {
    // updateText() keeps its pixmap unless the text or pen changed, and a
    // font change moves neither.
    m_lastText.clear();
    m_lastPen = nullptr;
    m_bench = QPixmap{};
    updateText();
    update();
  });
}

void DefaultHeaderDelegate::setFullView()
{
  if(!m_open)
    return;
  m_open.reset();
  delete std::exchange(m_title, nullptr);
  m_buttons.insert(
      m_buttons.begin() + m_leaveAt,
      Process::makeLeaveFullViewButton(m_model, this, this));
  layout();
}

std::optional<TitleLine> DefaultHeaderDelegate::title() const
{
  const double x = name_gap + m_portEndX;
  const double width = boundingRect().width();
  if(!m_title->pointed() || width <= minPortWidth())
    return std::nullopt;
  const auto& font = score::Skin::instance().Medium8Pt;
  return TitleLine{
      .corner = {x, name_top},
      .font = &font,
      .text = m_lastText,
      .right = width - (m_bench.isNull() ? 4. : 36.),
      .image = true,
      .icons = headerIconSize / 2.};
}

DefaultHeaderDelegate::~DefaultHeaderDelegate() { }

void DefaultHeaderDelegate::updateBench(double d)
{
  if(d >= 0.)
  {
    const auto& style = Process::Style::instance();
    m_bench = makeGlyphs(
        QString::number(d, 'g', 3),
        m_sel ? style.IntervalHeaderTextPen() : style.SlotHeaderTextPen());
  }
  else
  {
    m_bench = QPixmap{};
  }
  layout();
  update();
}

void DefaultHeaderDelegate::updateText()
{
  auto& style = Process::Style::instance();
  const QPen& pen = m_sel ? style.IntervalHeaderTextPen() : textPen(style, m_model);
  if(&pen != m_lastPen || m_model.prettyName() != m_lastText)
  {
    m_line = makeGlyphs(m_model.prettyName(), pen);
    m_lastPen = &pen;
    m_lastText = m_model.prettyName();
    layout();
    update();
  }
}

const QPen& DefaultHeaderDelegate::textPen(
    Style& style, const Process::ProcessModel& model) const noexcept
{
  score::ModelMetadata* parent_col
      = model.parent()->template findChild<score::ModelMetadata*>(
          {}, Qt::FindDirectChildrenOnly);
  auto& b = parent_col->getColor().getBrush();
  if(&b == &style.IntervalDefaultBackground())
    return style.skin.HalfLight.main.pen_cosmetic;
  else
    return b.lighter180.pen_cosmetic;
}

void DefaultHeaderDelegate::setSize(QSizeF sz)
{
  GraphicsShapeItem::setSize(sz);

  layout();
}

void DefaultHeaderDelegate::addButton(QGraphicsItem& button)
{
  m_buttons.push_back(&button);
}

void DefaultHeaderDelegate::layout()
{
  constexpr double least_name = 40.;
  const double width = boundingRect().width();
  double ports = m_inPorts.empty() ? 0. : m_portGap;
  for(const auto* p : m_inPorts)
    ports += ((const QGraphicsItem*)p)->boundingRect().width() - 2.;
  const double name
      = name_gap + std::min(least_name, m_line.deviceIndependentSize().width());

  // In a narrow slot the name goes first, after one icon: the state
  int room = std::max(0., (width - ports - name) / headerIconPitch);
  if(width >= headerIconSize)
    room = std::max(room, 1);
  ossia::small_vector<QGraphicsItem*, 4> shown{m_buttons.begin(), m_buttons.end()};
  while(std::ssize(shown) > room)
  {
    const auto last = std::ranges::find_if(
        shown.rbegin(), shown.rend(), [&](auto* b) { return b != m_state; });
    if(last == shown.rend())
      shown.pop_back();
    else
      shown.erase(std::next(last).base());
  }

  double x = 0.;
  for(auto* button : m_buttons)
  {
    const bool visible = ossia::contains(shown, button);
    button->setVisible(visible);
    if(!visible)
      continue;
    const auto r = button->boundingRect();
    button->setPos(
        x + (headerIconSize - r.width()) / 2., (headerIconSize - r.height()) / 2.);
    x += headerIconPitch;
  }

  if(!m_inPorts.empty())
    x += m_portGap;
  for(auto* p : m_inPorts)
  {
    p->setPos(x, portY());
    if(const bool visible = x <= width; visible != p->isVisible())
      p->setPortVisible(visible);
    x += ((QGraphicsItem*)p)->boundingRect().width() - 2.;
  }
  m_portEndX = x;
  if(m_title)
    m_title->setRect(
        {x + name_gap, 0., std::max(0., width - x - name_gap), headerIconSize});
  update();
}

void DefaultHeaderDelegate::updatePorts()
{
  qDeleteAll(m_inPorts);
  m_inPorts.clear();

  const auto& inlets = m_model.inlets();

  auto& portFactory = score::AppContext().interfaces<Process::PortFactoryList>();
  for(Process::Inlet* port : inlets)
  {
    if(port->displayHandledExplicitly)
      continue;
    if(auto fact = portFactory.get(port->concreteKey()))
    {
      if(auto item = fact->makePortItem(*port, m_context, this, this))
      {
        m_inPorts.push_back(item);
      }
    }
    else
    {
      qWarning() << "Port factory for " << port << " not found !";
    }
  }
  layout();
}

void DefaultHeaderDelegate::paint(
    QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
{
  painter->setRenderHint(QPainter::SmoothPixmapTransform, false);
  const auto w = boundingRect().width();
  if(w > minPortWidth())
  {
    const auto room = m_open ? m_open->textWidth() : std::nullopt;
    painter->drawPixmap(
        QPointF{name_gap + m_portEndX, name_top},
        room ? makeGlyphs(
                        QFontMetricsF{score::Skin::instance().Medium8Pt}.elidedText(
                            m_lastText, Qt::ElideRight, *room),
                        *m_lastPen)
                  : m_line);
    if(m_open)
      m_open->painted();

    if(!m_bench.isNull())
      painter->drawPixmap(QPointF{w - 32., SCORE_YPOS(2., -1.)}, m_bench);
  }
}

DefaultFooterDelegate::DefaultFooterDelegate(
    const Process::ProcessModel& model, const Process::Context& context)
    : FooterDelegate{model, context}
{
  auto& skin = score::Skin::instance();
  setCursor(skin.CursorScaleV);
  setFlag(ItemHasNoContents, true);
  con(m_model, &Process::ProcessModel::controlOutletAdded, this,
      &DefaultFooterDelegate::updatePorts);
  con(m_model, &Process::ProcessModel::controlOutletRemoved, this,
      &DefaultFooterDelegate::updatePorts);
  con(model, &Process::ProcessModel::outletsChanged, this,
      &DefaultFooterDelegate::updatePorts);
  updatePorts();
}

DefaultFooterDelegate::~DefaultFooterDelegate() { }

void DefaultFooterDelegate::setSize(QSizeF sz)
{
  if(sz != m_size)
  {
    prepareGeometryChange();
    m_size = sz;

    for(auto p : m_outPorts)
    {
      if(p->x() > sz.width())
      {
        if(p->isVisible())
          p->setPortVisible(false);
      }
      else
      {
        if(!p->isVisible())
          p->setPortVisible(true);
      }
    }
    update();
  }
}

void DefaultFooterDelegate::updatePorts()
{
  qDeleteAll(m_outPorts);
  m_outPorts.clear();

  auto& portFactory = score::AppContext().interfaces<Process::PortFactoryList>();

  m_portEndX = 0.;
  for(Process::Outlet* port : m_model.outlets())
  {
    if(port->displayHandledExplicitly)
      continue;
    if(auto fact = portFactory.get(port->concreteKey()))
    {
      auto item = fact->makePortItem(*port, m_context, this, this);
      item->setPos(m_portEndX, SCORE_YPOS(0., 0.));
      m_outPorts.push_back(item);
      m_portEndX += ((QGraphicsItem*)item)->boundingRect().width() - 2.;
    }
    else
    {
      qWarning() << "Port factory for " << port << " not found !";
    }
  }
}

void DefaultFooterDelegate::paint(
    QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
{
  // painter->fillRect(boundingRect(), Qt::white);
}

FooterDelegate::FooterDelegate(
    const Process::ProcessModel& model, const Process::Context& context)
    : m_model{model}
    , m_context{context}
{
  setAcceptedMouseButtons(Qt::NoButton);
}

FooterDelegate::~FooterDelegate() { }

QRectF FooterDelegate::boundingRect() const
{
  return {0., 0., m_size.width(), m_size.height()};
}

void FooterDelegate::mousePressEvent(QGraphicsSceneMouseEvent* event)
{
  event->ignore();
}

void FooterDelegate::mouseMoveEvent(QGraphicsSceneMouseEvent* event)
{
  event->ignore();
}

void FooterDelegate::mouseReleaseEvent(QGraphicsSceneMouseEvent* event)
{
  event->ignore();
}

int FooterDelegate::type() const
{
  return UserType + 10000; // See ScenarioDocumentViewConstants
}
}
