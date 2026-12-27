#include <score/model/Skin.hpp>
#include <score/widgets/ApplicationStyle.hpp>
#include <score/widgets/HelpInteraction.hpp>

#include <core/view/HeaderBar.hpp>
#include <core/view/HeaderTabsAccessible.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/math.hpp>

#include <QApplication>
#include <QHelpEvent>
#include <QMenu>
#include <QMenuBar>
#include <QMouseEvent>
#include <QPainter>
#include <QSettings>
#include <QShortcut>
#include <QTabBar>
#include <QTabWidget>
#include <QToolButton>
#include <QToolTip>
#include <QWheelEvent>
#include <QWindow>

#if defined(__linux__) && !defined(__ANDROID__) && QT_CONFIG(xcb)
#define SCORE_HEADER_BAR_X11 1
#include <score/tools/DynamicLibrary.hpp>
#endif

#include <algorithm>
#include <cmath>
#include <span>
#include <utility>

namespace score
{
bool canIntegrateWindowFrame()
{
#if defined(__APPLE__) && QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
  return QGuiApplication::platformName() == QLatin1String("cocoa");
#elif defined(__linux__) && !defined(__ANDROID__)
  const QString platform = QGuiApplication::platformName();
  return platform == QLatin1String("xcb")
         || platform.startsWith(QLatin1String("wayland"));
#else
  return false;
#endif
}

WindowFrame windowFrame()
{
  static const WindowFrame frame = [] {
    if(!canIntegrateWindowFrame())
      return WindowFrame::System;

    const QString asked = qEnvironmentVariable("SCORE_WINDOW_FRAME");
    const bool system = asked.isEmpty()
                            ? QSettings{}.value(systemTitleBarKey, false).toBool()
                            : asked == QLatin1String("system");
    return system ? WindowFrame::System : WindowFrame::Integrated;
  }();
  return frame;
}

#if defined(SCORE_HEADER_BAR_X11)
//! Whether the X11 window manager says that it maximizes windows. True when it
//! says nothing: there is none, or it does not follow the convention.
static bool x11CanMaximize()
{
  const auto app = qGuiApp->nativeInterface<QNativeInterface::QX11Application>();
  const auto dpy = app ? app->display() : nullptr;
  if(!dpy)
    return true;

  // Xlib's Atom and Window are unsigned long; its headers define too much
  using Id = unsigned long;
  static const auto lib = try_load_library("libX11.so.6");
  if(!lib)
    return true;
  static const auto intern
      = lib->symbol<Id (*)(Display*, const char*, int)>("XInternAtom");
  static const auto root = lib->symbol<Id (*)(Display*)>("XDefaultRootWindow");
  static const auto get
      = lib->symbol<int (*)(
          Display*, Id, Id, long, long, int, Id, Id*, int*, unsigned long*,
          unsigned long*, unsigned char**)>("XGetWindowProperty");
  static const auto release = lib->symbol<int (*)(void*)>("XFree");
  if(!intern || !root || !get || !release)
    return true;

  constexpr Id atomType = 4; // XA_ATOM
  Id type{};
  int format{};
  unsigned long count{}, after{};
  unsigned char* data{};
  const Id supported = intern(dpy, "_NET_SUPPORTED", 0);
  const Id maximized = intern(dpy, "_NET_WM_STATE_MAXIMIZED_VERT", 0);
  if(get(dpy, root(dpy), supported, 0, 1024, 0, atomType, &type, &format, &count,
         &after, &data)
         != 0
     || !data)
    return true;
  const std::span atoms{reinterpret_cast<const Id*>(data), count};
  const bool res = format != 32 || atoms.empty() || ossia::contains(atoms, maximized);
  release(data);
  return res;
}
#endif

namespace
{
constexpr int textPadding = 12;
constexpr int closeSlot = 22;
constexpr int tabGap = 2;

//! Behind what is pressed or under the mouse on the bar
QColor hoverFill(const QPalette& pal, bool pressed = false)
{
  const auto s = surfaces(pal);
  return mix(s.chrome, pal.color(QPalette::WindowText), pressed ? 0.18 : 0.08);
}

QColor quietInk(const QPalette& pal)
{
  const auto s = surfaces(pal);
  return readable(mix(pal.color(QPalette::WindowText), s.chrome, 0.35), s.chrome, 4.5);
}

void drawCross(QPainter& p, QPointF c, double half)
{
  p.drawLine(QPointF{c.x() - half, c.y() - half}, QPointF{c.x() + half, c.y() + half});
  p.drawLine(QPointF{c.x() - half, c.y() + half}, QPointF{c.x() + half, c.y() - half});
}

//! The tabs and the buttons beside them, in the middle of the bar
constexpr int tileHeight = 28;
//! Around the tile of a window button: it is pressed there too
constexpr int tileMargin = 2;

enum class Glyph : uint8_t
{
  Plus,
  Minimize,
  Maximize,
  Close
};

//! The buttons of the bar. Drawn rather than icons, to be sharp and in the
//! middle whatever the scale.
class HeaderButton final : public QToolButton
{
public:
  HeaderButton(Glyph glyph, QWidget* parent)
      : QToolButton{parent}
      , m_glyph{glyph}
  {
    setFocusPolicy(Qt::NoFocus);
    setAttribute(Qt::WA_Hover);
  }

  QSize sizeHint() const override
  {
    return {scaledPixels(tileHeight), scaledPixels(tileHeight)};
  }

  void paintEvent(QPaintEvent*) override
  {
    QPainter p{this};
    p.setRenderHint(QPainter::Antialiasing);
    const auto pal = QApplication::palette();
    const int side = scaledPixels(tileHeight);
    const QRectF tile(
        std::clamp(width() - side, 0, tileMargin), (height() - side) / 2, side, side);
    if(isDown() || underMouse())
    {
      p.setPen(Qt::NoPen);
      p.setBrush(hoverFill(pal, isDown()));
      p.drawRoundedRect(tile, 6., 6.);
    }

    const bool quiet = m_glyph != Glyph::Plus && !isActiveWindow() && !underMouse();
    p.setPen(QPen{
        quiet ? quietInk(pal) : pal.color(QPalette::WindowText), 2., Qt::SolidLine,
        Qt::FlatCap, Qt::MiterJoin});
    p.translate(tile.center());
    switch(m_glyph)
    {
      case Glyph::Plus:
        p.drawLine(QPointF{-6., 0.}, QPointF{6., 0.});
        p.drawLine(QPointF{0., -6.}, QPointF{0., 6.});
        break;
      case Glyph::Minimize:
        p.drawLine(QPointF{-6., 5.}, QPointF{6., 5.});
        break;
      case Glyph::Maximize:
        if(window()->isMaximized())
        {
          p.drawRect(QRectF{-5., -2., 7., 7.});
          p.drawPolyline(QPolygonF{{-3., -5.}, {5., -5.}, {5., 3.}});
        }
        else
        {
          p.drawRect(QRectF{-5., -5., 10., 10.});
        }
        break;
      case Glyph::Close:
        drawCross(p, {}, 5.5);
        break;
    }
  }

private:
  Glyph m_glyph;
};
}

HeaderTabs::HeaderTabs(QTabWidget& documents, QWidget* parent)
    : QWidget{parent}
    , m_documents{documents}
{
  setObjectName("HeaderTabs");
  setMouseTracking(true);
  makeAccessible(*this);
  score::onSkinChange(this, [this] { refresh(); });
}

void HeaderTabs::refresh()
{
  relayout();
  update();
  tellAccessibility(*this);
}

int HeaderTabs::naturalWidth(int index) const
{
  const int text = int(
      std::ceil(QFontMetricsF{font()}.horizontalAdvance(m_documents.tabText(index))));
  return std::clamp(text + 2 * textPadding + closeSlot, scaledPixels(96), scaledPixels(240));
}

int HeaderTabs::preferredWidth() const
{
  int w = 0;
  for(int i = 0; i < m_documents.count(); i++)
    w += naturalWidth(i) + tabGap;
  return w;
}

void HeaderTabs::relayout()
{
  const int n = m_documents.count();
  m_rects.clear();
  m_rects.reserve(n);
  m_hovered = m_hovered < n ? m_hovered : -1;
  if(n == 0)
    return;

  // All in proportion; once they are at their least, the row scrolls
  const int gaps = n * tabGap;
  const double shrink = std::clamp(
      double(width() - gaps) / std::max(1, preferredWidth() - gaps), 0., 1.);
  const int least = scaledPixels(56);
  const int margin = std::max(3, (height() - scaledPixels(tileHeight)) / 2);
  int x = 0;
  for(int i = 0; i < n; i++)
  {
    const int w = std::max(least, int(naturalWidth(i) * shrink));
    m_rects.emplace_back(x, margin, w, height() - 2 * margin);
    x += w + tabGap;
  }

  const int cur = m_documents.currentIndex();
  if(ossia::valid_index(cur, m_rects))
  {
    m_scroll = std::max(m_scroll, m_rects[cur].right() + 1 - width());
    m_scroll = std::min(m_scroll, m_rects[cur].left());
  }
  m_scroll = std::clamp(m_scroll, 0, std::max(0, x - tabGap - width()));
}

QRect HeaderTabs::tabRect(int index) const
{
  return ossia::valid_index(index, m_rects) ? m_rects[index].translated(-m_scroll, 0)
                                            : QRect{};
}

QRect HeaderTabs::closeRect(int index) const
{
  const QRect r = tabRect(index);
  const int side = scaledPixels(16);
  return QRect{r.right() - side - 6, r.center().y() - side / 2, side, side};
}

int HeaderTabs::tabAt(QPoint pos) const
{
  for(int i = 0; i < int(m_rects.size()); i++)
    if(tabRect(i).contains(pos))
      return i;
  return -1;
}

void HeaderTabs::setHovered(int tab, bool close)
{
  if(tab == m_hovered && close == m_closeHovered)
    return;
  m_hovered = tab;
  m_closeHovered = close;
  update();
}

bool HeaderTabs::event(QEvent* e)
{
  switch(e->type())
  {
    case QEvent::ToolTip: {
      const auto he = static_cast<QHelpEvent*>(e);
      const int tab = tabAt(he->pos());
      if(tab >= 0)
        QToolTip::showText(
            he->globalPos(), m_documents.tabToolTip(tab), this, tabRect(tab));
      else
        QToolTip::hideText();
      return true;
    }
    case QEvent::FontChange:
      refresh();
      break;
    default:
      break;
  }
  return QWidget::event(e);
}

void HeaderTabs::resizeEvent(QResizeEvent*)
{
  relayout();
}

void HeaderTabs::paintEvent(QPaintEvent*)
{
  QPainter p{this};
  p.setRenderHint(QPainter::Antialiasing);
  const auto pal = QApplication::palette();
  const auto s = surfaces(pal);
  const bool active = isActiveWindow();
  const QColor ink = pal.color(QPalette::HighlightedText);
  const QColor quiet = quietInk(pal);
  // As the shown mode in a document's header: a tile raised over the bar
  const bool light = s.chrome.lightnessF() > 0.5;
  const QColor tile
      = light ? mix(s.panel, Qt::white, 0.6)
              : mix(s.panel, pal.color(QPalette::WindowText), 0.10);
  const int cur = m_documents.currentIndex();

  for(int i = 0; i < int(m_rects.size()); i++)
  {
    const QRect r = tabRect(i);
    if(!r.intersects(rect()))
      continue;
    const bool current = i == cur;
    const bool hovered = i == m_hovered;
    if(current || hovered)
    {
      p.setPen(Qt::NoPen);
      p.setBrush(current ? tile : hoverFill(pal));
      p.drawRoundedRect(QRectF{r}, 6., 6.);
    }
    else if(i + 1 < int(m_rects.size()) && i + 1 != cur && i + 1 != m_hovered)
    {
      const double x = r.right() + 1.5;
      drawHairline(p, {x, r.top() + 7.}, {x, r.bottom() - 6.}, s.divider);
    }

    // Changes to save are a dot, where the cross is while the mouse is there
    const bool unsaved = m_documents.tabBar()->tabData(i).toBool();
    const QRect close = closeRect(i);
    const bool roomy = r.width() >= scaledPixels(72);
    const bool cross = hovered && (roomy || m_closeHovered);
    const QColor text = current && active ? ink : quiet;
    if(cross)
    {
      if(m_closeHovered)
      {
        p.setPen(Qt::NoPen);
        p.setBrush(mix(tile, pal.color(QPalette::WindowText), 0.18));
        p.drawRoundedRect(QRectF{close}, 4., 4.);
      }
      p.setPen(QPen{m_closeHovered ? ink : quiet, 1.2, Qt::SolidLine, Qt::RoundCap});
      drawCross(p, QRectF{close}.center(), 3.5);
    }
    else if(unsaved)
    {
      p.setPen(Qt::NoPen);
      p.setBrush(current && active ? accent(pal) : quiet);
      p.drawEllipse(QRectF{close}.center(), 3., 3.);
    }

    const QRect name{
        r.left() + textPadding, r.top(),
        (cross || unsaved || roomy ? close.left() - 4 : r.right() - 6) - r.left()
            - textPadding,
        r.height()};
    p.setPen(text);
    p.drawText(
        name, Qt::AlignVCenter | Qt::AlignLeft,
        p.fontMetrics().elidedText(
            m_documents.tabText(i), Qt::ElideMiddle, name.width() + 1));
  }
}

void HeaderTabs::mousePressEvent(QMouseEvent* e)
{
  const QPoint pos = e->position().toPoint();
  const int tab = tabAt(pos);
  if(tab < 0)
  {
    // The bar's: it moves the window
    e->ignore();
    return;
  }
  m_pressed = tab;
  m_closePressed = e->button() == Qt::MiddleButton
                   || (e->button() == Qt::LeftButton && closeRect(tab).contains(pos));
  if(e->button() == Qt::LeftButton && !m_closePressed)
  {
    m_documents.setCurrentIndex(tab);
    refresh();
    // There is no other one to go to: the window's title, to move it by
    if(m_documents.count() == 1)
      e->ignore();
  }
}

void HeaderTabs::mouseMoveEvent(QMouseEvent* e)
{
  const QPoint pos = e->position().toPoint();
  const int tab = tabAt(pos);
  setHovered(tab, tab >= 0 && closeRect(tab).contains(pos));
  if(e->buttons() != Qt::NoButton)
    e->ignore();
}

void HeaderTabs::mouseReleaseEvent(QMouseEvent* e)
{
  const QPoint pos = e->position().toPoint();
  const int tab = tabAt(pos);
  const int pressed = std::exchange(m_pressed, -1);
  if(std::exchange(m_closePressed, false) && pressed >= 0 && tab == pressed
     && (e->button() == Qt::MiddleButton || closeRect(tab).contains(pos)))
    m_documents.tabCloseRequested(tab);
  else
    e->ignore();
}

void HeaderTabs::mouseDoubleClickEvent(QMouseEvent* e)
{
  if(tabAt(e->position().toPoint()) >= 0)
    mousePressEvent(e);
  else
    e->ignore();
}

void HeaderTabs::wheelEvent(QWheelEvent* e)
{
  if(m_rects.empty())
    return;
  const QPoint d = e->pixelDelta().isNull() ? e->angleDelta() / 2 : e->pixelDelta();
  const int along = std::abs(d.x()) > std::abs(d.y()) ? d.x() : d.y();
  m_scroll = std::clamp(
      m_scroll - along, 0, std::max(0, m_rects.back().right() + 1 - width()));
  update();
}

void HeaderTabs::leaveEvent(QEvent*)
{
  setHovered(-1, false);
}

HeaderBar::HeaderBar(QTabWidget& documents, QAction* newDocument, QWidget* parent)
    : QWidget{parent}
    , m_tabs{new HeaderTabs{documents, this}}
    , m_newDocument{new HeaderButton{Glyph::Plus, this}}
{
  setObjectName("HeaderBar");
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
  setAttribute(Qt::WA_ContentsMarginsRespectsSafeArea, false);
#endif
  m_newDocument->setObjectName("NewDocumentButton");
  m_newDocument->setDefaultAction(newDocument);

#if !defined(__APPLE__)
  m_menuBar = new QMenuBar{this};
  m_menuBar->setNativeMenuBar(false);
  m_menuBar->hide();

  m_menuButton = new QToolButton{this};
  m_menuButton->setObjectName("ApplicationMenuButton");
  m_menuButton->setAutoRaise(true);
  m_menuButton->setFocusPolicy(Qt::NoFocus);
  m_menuButton->setIcon(QIcon{QStringLiteral("://ossia-score.png")});
  score::setHelp(m_menuButton, tr("Menu"), tr("Menu\nAll the menus of the application."));
  connect(m_menuButton, &QToolButton::pressed, this, [this] { popupMenus(); });

  const auto add
      = [this](Glyph glyph, const QString& name, const QString& help, auto f) {
    auto b = new HeaderButton{glyph, this};
    score::setHelp(b, name, name + '\n' + help);
    b->setObjectName("WindowButton");
    b->setAccessibleName(name);
    connect(b, &QAbstractButton::clicked, this, f);
    m_windowButtons.push_back(b);
  };
  add(Glyph::Minimize, tr("Minimize"),
      tr("Hides the window: the desktop's list of windows brings it back."), [this] { window()->showMinimized(); });
  add(Glyph::Maximize, tr("Maximize"),
      tr("The window takes the whole screen, or goes back to its size."), [this] { toggleMaximized(); });
  add(Glyph::Close, tr("Close"),
      tr("Quits, after asking about the documents that are not saved."), [this] { window()->close(); });
#endif

  score::onSkinChange(this, [this] {
    updateGeometry();
    relayout();
    update();
  });
}

QSize HeaderBar::sizeHint() const
{
  // Even, as the tabs are: they have the same room above and below
  const int h = std::max({headerHeight() + 4, scaledPixels(38), m_nativeHeight});
  return {400, h + (h - scaledPixels(tileHeight)) % 2};
}

void HeaderBar::refresh()
{
  relayout();
  m_tabs->refresh();
}

void HeaderBar::addMenu(QMenu& menu, bool help)
{
  if(help)
    m_help = &menu;
  else
    m_menuBar->addMenu(&menu);
  // Their shortcuts, while the bar or the menu is not shown. Not on the window: those
  // for a widget and its children would be for all that is in it.
  addAction(menu.menuAction());

  if(const auto key = QKeySequence::mnemonic(menu.title()); !key.isEmpty())
  {
    auto shortcut = new QShortcut{key, this};
    const auto open = [this, &menu] { menu.popup(popupPosition()); };
    connect(shortcut, &QShortcut::activated, &menu, open);
    // Two menus with the same letter: one, then the other
    connect(shortcut, &QShortcut::activatedAmbiguously, &menu, open);
    // The menu bar has its own while it is shown; the help is never in it
    if(!help)
    {
      shortcut->setEnabled(m_folded);
      m_mnemonics.push_back(shortcut);
    }
  }
  relayout();
}

QPoint HeaderBar::popupPosition() const
{
  return m_menuButton->mapToGlobal(QPoint{0, m_menuButton->height()});
}

void HeaderBar::popupMenus()
{
  QMenu menu;
  if(m_folded)
  {
    menu.addActions(m_menuBar->actions());
    if(m_help)
    {
      menu.addSeparator();
      menu.addMenu(m_help);
    }
  }
  else if(m_help)
  {
    menu.addActions(m_help->actions());
  }
  menu.exec(popupPosition());
  m_menuButton->setDown(false);
}

void HeaderBar::windowCreated()
{
  auto handle = window()->windowHandle();
  if(!handle || handle == m_window)
    return;
  m_window = handle;
#if !defined(__APPLE__)
  // The edges of a window without a frame, over any widget there
  handle->installEventFilter(this);
#endif
#if defined(SCORE_HEADER_BAR_X11)
  m_canMaximize = x11CanMaximize();
#endif
  windowStateChanged();
}

void HeaderBar::windowStateChanged()
{
#if defined(__APPLE__)
  if(m_window)
    setupIntegratedTitleBar(*m_window, window()->isFullScreen());
  // The buttons are placed on the next pass of the system's loop
  QMetaObject::invokeMethod(this, [this] {
    // Kept in full screen, where there are none
    if(const double c = m_window ? windowButtonsCenter(*m_window) : 0.; c > 0.)
      m_nativeHeight = int(std::lround(2. * c));
    updateGeometry();
    refresh();
  }, Qt::QueuedConnection);
#else
  const bool normal = !window()->isFullScreen();
  // Minimize, maximize and close
  for(auto b : m_windowButtons)
    b->setVisible(normal && (m_canMaximize || b == m_windowButtons.back()));

  // The edge that a frame would draw, over what is as dark behind
  const int edge = normal && !window()->isMaximized() && m_canMaximize ? 1 : 0;
  window()->setContentsMargins(edge, edge, edge, edge);
  window()->update();
#endif
  refresh();
}

void HeaderBar::relayout()
{
  const int h = height();
  int left = scaledPixels(8);
  int right = width();
#if defined(__APPLE__)
  if(m_window)
    left = std::max(left, windowButtonsWidth(*m_window));
#else
  const int buttonWidth = scaledPixels(tileHeight) + 2 * tileMargin;
  const int shown = int(ossia::count_if(
      m_windowButtons, [](const QWidget* b) { return !b->isHidden(); }));
  // The last one is over the buttons of the right pane, and goes to the corner
  const int corner = 3;
  const int buttons = shown > 0 ? shown * buttonWidth + corner : 0;
  {
    const int side = scaledPixels(tileHeight);
    m_menuButton->setIconSize(QSize{side - 8, side - 8});
    m_menuButton->setGeometry(left, (h - side) / 2, side, side);
    left += side + scaledPixels(8);

    const QSize sz = m_menuBar->sizeHint();
    const int gap = scaledPixels(12);
    const int forTabs
        = width() - buttons - left - sz.width() - 2 * gap - scaledPixels(92);
    m_folded = forTabs < std::min(m_tabs->preferredWidth(), scaledPixels(360));
    m_menuBar->setVisible(!m_folded);
    for(auto shortcut : m_mnemonics)
      shortcut->setEnabled(m_folded);
    if(!m_folded)
    {
      m_menuBar->setGeometry(left, (h - sz.height()) / 2, sz.width(), sz.height());
      // As far from the last name as from the tabs: a menu has room around it
      left += sz.width();
      if(const auto menus = m_menuBar->actions(); !menus.empty())
      {
        const QRect last = m_menuBar->actionGeometry(menus.back());
        const int name = m_menuBar->fontMetrics()
                             .size(Qt::TextShowMnemonic, menus.back()->text())
                             .width();
        left = m_menuBar->x() + last.x() + (last.width() + name) / 2;
      }
      m_separator = left + gap;
      left = m_separator + 1 + gap;
    }
    else
    {
      m_separator = 0;
    }
    update();
  }
  right -= buttons;
  for(int x = right; auto b : m_windowButtons)
  {
    if(b->isHidden())
      continue;
    b->setGeometry(x, 0, buttonWidth + (b == m_windowButtons.back() ? corner : 0), h);
    x += buttonWidth;
  }
#endif

  const int plus = m_newDocument->sizeHint().width();
  // Always some of the bar left to take the window by
  const int room = std::max(0, right - left - plus - 4 - scaledPixels(56));
  const int tabs = std::min(room, m_tabs->preferredWidth());
  m_tabs->setGeometry(left, 0, tabs, h);
  m_newDocument->setGeometry(left + tabs + 4, (h - plus) / 2, plus, plus);
}

void HeaderBar::resizeEvent(QResizeEvent*)
{
  relayout();
}

bool HeaderBar::event(QEvent* e)
{
  switch(e->type())
  {
    case QEvent::WindowActivate:
    case QEvent::WindowDeactivate:
      update();
      m_tabs->update();
      for(auto b : m_windowButtons)
        b->update();
      break;
    default:
      break;
  }
  return QWidget::event(e);
}

void HeaderBar::paintEvent(QPaintEvent*)
{
  QPainter p{this};
  const auto s = surfaces(QApplication::palette());
  p.fillRect(rect(), s.chrome);
  drawHairline(p, QPointF(0, height() - 1), QPointF(width(), height() - 1), s.divider);
  if(m_separator > 0)
  {
    // The menus end there: clearer than the lines between the tabs
    const auto pal = QApplication::palette();
    const int len = scaledPixels(18);
    const int top = (height() - len) / 2;
    p.fillRect(
        QRect{m_separator, top, 1, len},
        mix(s.chrome, pal.color(QPalette::WindowText), 0.35));
  }
}

void HeaderBar::toggleMaximized()
{
#if defined(__APPLE__)
  if(m_window)
    titleBarDoubleClicked(*m_window);
#else
  window()->isMaximized() ? window()->showNormal() : window()->showMaximized();
#endif
}

void WindowGrip::press(const QMouseEvent& e)
{
  m_pressed = e.button() == Qt::LeftButton;
  m_press = e.globalPosition().toPoint();
}

void WindowGrip::move(const QMouseEvent& e, const QWidget& widget)
{
  const auto handle = widget.window()->windowHandle();
  const QPoint d = e.globalPosition().toPoint() - m_press;
  if(!m_pressed || !handle || d.manhattanLength() < QApplication::startDragDistance())
    return;
  // From here on the system's: it snaps the window, and gets the release
  m_pressed = false;
  handle->startSystemMove();
}

void WindowGrip::release()
{
  m_pressed = false;
}

void HeaderBar::mousePressEvent(QMouseEvent* e)
{
  m_grip.press(*e);
}

void HeaderBar::mouseMoveEvent(QMouseEvent* e)
{
  m_grip.move(*e, *this);
}

void HeaderBar::mouseReleaseEvent(QMouseEvent*)
{
  m_grip.release();
}

void HeaderBar::mouseDoubleClickEvent(QMouseEvent* e)
{
  m_grip.release();
  if(e->button() == Qt::LeftButton && m_canMaximize)
    toggleMaximized();
}

Qt::Edges HeaderBar::edgesAt(QPointF pos) const
{
  const auto w = window();
  if(w->isMaximized() || w->isFullScreen())
    return {};
  constexpr int grip = 5;
  Qt::Edges edges;
  if(pos.x() < grip)
    edges |= Qt::LeftEdge;
  else if(pos.x() >= w->width() - grip)
    edges |= Qt::RightEdge;
  if(pos.y() < grip)
    edges |= Qt::TopEdge;
  else if(pos.y() >= w->height() - grip)
    edges |= Qt::BottomEdge;
  return edges;
}

bool HeaderBar::eventFilter(QObject* obj, QEvent* e)
{
  if(obj != m_window)
    return false;
  const auto release = [this] {
    if(std::exchange(m_resizeCursor, false))
      QGuiApplication::restoreOverrideCursor();
  };
  // An open menu's, even if the window is what gets it
  if(QApplication::activePopupWidget())
    return false;
  switch(e->type())
  {
    case QEvent::MouseMove: {
      const auto me = static_cast<QMouseEvent*>(e);
      const auto edges
          = me->buttons() == Qt::NoButton ? edgesAt(me->position()) : Qt::Edges{};
      if(!edges)
      {
        release();
        break;
      }
      const bool l = edges & Qt::LeftEdge, r = edges & Qt::RightEdge,
                 t = edges & Qt::TopEdge, b = edges & Qt::BottomEdge;
      const auto shape = (l && t) || (r && b)   ? Qt::SizeFDiagCursor
                         : (r && t) || (l && b) ? Qt::SizeBDiagCursor
                         : l || r               ? Qt::SizeHorCursor
                                                : Qt::SizeVerCursor;
      if(std::exchange(m_resizeCursor, true))
        QGuiApplication::changeOverrideCursor(shape);
      else
        QGuiApplication::setOverrideCursor(shape);
      break;
    }
    case QEvent::MouseButtonPress: {
      const auto me = static_cast<QMouseEvent*>(e);
      const auto edges = edgesAt(me->position());
      if(me->button() == Qt::LeftButton && edges)
      {
        release();
        return m_window->startSystemResize(edges);
      }
      break;
    }
    case QEvent::Leave:
      release();
      break;
    default:
      break;
  }
  return false;
}
}
