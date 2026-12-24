// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "HelperPanelDelegate.hpp"

#include <score/widgets/HelpInteraction.hpp>
#include <score/actions/ActionManager.hpp>
#include <score/actions/Menu.hpp>
#include <score/application/ApplicationContext.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <score/model/Skin.hpp>
#include <score/plugins/application/GUIApplicationPlugin.hpp>
#include <score/plugins/documentdelegate/DocumentDelegateView.hpp>
#include <score/plugins/panel/PanelDelegate.hpp>
#include <score/widgets/ApplicationStyle.hpp>
#include <score/widgets/CursorTheme.hpp>
#include <score/widgets/MarginLess.hpp>
#include <score/widgets/MessageBox.hpp>
#include <score/widgets/Notifications.hpp>
#include <score/widgets/SetIcons.hpp>
#include <score/widgets/SingleLineEditorKeys.hpp>

#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>
#include <core/document/DocumentView.hpp>
#include <core/presenter/CoreActions.hpp>
#include <core/presenter/Presenter.hpp>
#include <core/view/FixedTabWidget.hpp>
#include <core/view/HeaderBar.hpp>
#include <core/view/NotificationStack.hpp>
#include <core/view/Window.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QAbstractItemView>
#include <QApplication>
#include <QCloseEvent>
#include <QContextMenuEvent>
#include <QCursor>
#include <QDir>
#include <QFileInfo>
#include <QFontMetrics>
#include <QHelpEvent>
#include <QToolTip>
#include <QGuiApplication>
#include <QMenu>
#include <QMenuBar>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QSettings>
#include <QSplitter>
#include <QStyleOptionTitleBar>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QPointer>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidget>
#include <qcoreevent.h>
#include <qnamespace.h>

#include <wobjectimpl.h>

#include <algorithm>
#include <memory>
#include <set>
W_OBJECT_IMPL(score::View)
namespace score
{
View::~View()
{
  Notifications::instance().clear();
}

static void
setTitle(View& view, const score::Document* document, bool save_state) noexcept
{
  QString title;

  if(document)
  {
    if(save_state)
    {
      title = " * ";
    }
    title += QStringLiteral("score %1 - %2")
                 .arg(qApp->applicationVersion())
                 .arg(document->metadata().fileName());
  }
  else
  {
    title = QStringLiteral("score %1").arg(qApp->applicationVersion());
  }

  view.setWindowIconText(title);
  view.setWindowTitle(title);
}

class RectSplitter : public QSplitter
{
public:
  QBrush brush;
  using QSplitter::QSplitter;
  void paintEvent(QPaintEvent* ev) override
  {
    if(brush == QBrush())
      return;
    QPainter p{this};
    p.setPen(Qt::transparent);
    p.setBrush(brush);
    p.drawRoundedRect(rect(), 3, 3);
  }
};
class RectWidget : public QWidget
{
public:
  void paintEvent(QPaintEvent* ev) override
  {
    QPainter p{this};
    p.setPen(Qt::transparent);
    p.setBrush(score::Skin::instance().Background1.main.brush);
    p.drawRect(rect());
  }
};
/*
class RectTabWidget: public QTabWidget
{
public:
  using QTabWidget::QTabWidget;
  void paintEvent(QPaintEvent* ev) override
  {
    QPainter p{this};
    p.setPen(palette().color(QPalette::Button));
    p.setBrush(QColor("#21FF25"));
    p.drawRoundedRect(rect(), 3, 3);
  }
};
*/
class BottomToolbarWidget : public QWidget
{
public:
  void paintEvent(QPaintEvent* ev) override
  {
    // The transport strip, a band as the headers, with a line above it.
    // Painted rather than left transparent, so that it follows the skin
    // instead of showing whatever is behind the splitter.
    QPainter p{this};
    const auto s = score::surfaces(QApplication::palette());
    p.fillRect(rect(), s.header);
    score::drawHairline(p, QPointF(0, 0), QPointF(width(), 0), s.divider);
  }
};

/**
 * The tips of the transport's controls open above it: at the bottom of the
 * screen Qt flips them up by a fixed amount, which leaves them across the
 * buttons beside the one pointed at.
 */
class TipsAbove final : public QObject
{
public:
  explicit TipsAbove(QWidget& strip)
      : QObject{&strip}
      , m_strip{strip}
  {
    qApp->installEventFilter(this);
  }

  bool eventFilter(QObject* obj, QEvent* ev) override
  {
    if(ev->type() != QEvent::ToolTip)
      return false;
    auto w = qobject_cast<QWidget*>(obj);
    if(!w || !m_strip.isAncestorOf(w) || w->toolTip().isEmpty())
      return false;
    const auto he = static_cast<QHelpEvent*>(ev);
    QToolTip::showText(he->globalPos(), w->toolTip(), w);
    const int top = m_strip.mapToGlobal(QPoint{0, 0}).y();
    for(QWidget* tip : QApplication::topLevelWidgets())
      if(tip->inherits("QTipLabel") && tip->isVisible())
        tip->move(tip->x(), top - tip->height() - score::scaledPixels(4));
    return true;
  }

private:
  QWidget& m_strip;
};

//! Qt's overflow menu of a tool bar skips the actions given as widgets, and
//! disables its button when those are all that overflow: the strip's panel
//! buttons are widgets. A press on that button lists them instead.
class OverflowMenu final : public QObject
{
public:
  OverflowMenu(QToolBar* tb, QToolButton* button)
      : QObject{button}
      , m_toolbar{tb}
  {
    button->setEnabled(true);
  }

  bool eventFilter(QObject* obj, QEvent* e) override
  {
    auto button = static_cast<QToolButton*>(obj);
    switch(e->type())
    {
      case QEvent::EnabledChange:
        // Not shown as unavailable: something is behind it
        if(!button->isEnabled())
          QTimer::singleShot(0, button, [button] { button->setEnabled(true); });
        break;
      case QEvent::MouseButtonPress:
        if(static_cast<QMouseEvent*>(e)->button() == Qt::LeftButton)
        {
          popup(*button);
          return true;
        }
        break;
      case QEvent::MouseButtonRelease:
      case QEvent::MouseButtonDblClick:
        return true;
      default:
        break;
    }
    return false;
  }

private:
  void popup(QToolButton& button)
  {
    QMenu menu;
    const QRect strip = m_toolbar->rect();
    for(QAction* act : m_toolbar->actions())
      if(auto btn = qobject_cast<QToolButton*>(m_toolbar->widgetForAction(act));
         btn && btn != &button
         && (btn->isHidden() || !strip.contains(btn->geometry())))
      {
        auto entry = menu.addAction(btn->icon(), btn->toolTip());
        entry->setCheckable(btn->isCheckable());
        entry->setChecked(btn->isChecked());
        QObject::connect(entry, &QAction::triggered, btn, [btn] { btn->click(); });
      }
    if(!menu.isEmpty())
      menu.exec(button.mapToGlobal(QPoint{button.width(), 0}));
  }

  QToolBar* m_toolbar{};
};

//! A column of panel buttons along a window edge
class EdgeStrip : public QWidget
{
public:
  explicit EdgeStrip(Qt::Edge edge)
      : m_edge{edge}
  {
    setObjectName(edge == Qt::LeftEdge ? "LeftPanelStrip" : "RightPanelStrip");
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    auto lay = new score::MarginLess<QVBoxLayout>{this};
    lay->setContentsMargins(2, 6, 2, 6);
    lay->setSpacing(2);
  }

  void addButtons(QToolBar* tb)
  {
    tb->setFloatable(false);
    tb->setMovable(false);
    tb->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    QPalette pal = tb->palette();
    pal.setColor(QPalette::Window, Qt::transparent);
    tb->setPalette(pal);
    // The panels that do not fit, behind a button that says so
    if(auto more = tb->findChild<QToolButton*>(QStringLiteral("qt_toolbar_ext_button")))
    {
      score::setHelp(
          more, tr("More panels"),
          tr("More panels\nThe panels that do not fit on this edge of the window."));
      // Qt's own overflow skips the buttons given as widgets, as these are: a
      // menu of the ones the strip has no room for, that opens their panel
      more->installEventFilter(new OverflowMenu{tb, more});
    }
    // The strip's menu on its buttons too, not only between them
    tb->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(tb, &QWidget::customContextMenuRequested, this, [this, tb](QPoint pos) {
      if(m_menu)
        m_menu->popup(tb->mapToGlobal(pos));
    });
    layout()->addWidget(tb);
    layout()->setAlignment(tb, Qt::AlignHCenter);
    m_buttons = tb;
    tb->installEventFilter(this);
    score::onSkinChange(this, [this] { alignLater(); });
  }

  //! The first button's icon on the middle of the panes' title band beside
  //! it, whatever the skin's font makes the band's height
  void align()
  {
    if(!m_buttons || !isVisible())
      return;
    // Where the buttons are now, not where they were before the last resize
    layout()->activate();
    if(auto l = m_buttons->layout())
      l->activate();
    QWidget* first{};
    for(QAction* act : m_buttons->actions())
      if(auto w = m_buttons->widgetForAction(act); w && w->isVisible())
      {
        first = w;
        break;
      }
    if(!first)
      return;
    QMargins mm = layout()->contentsMargins();
    const int y = first->mapTo(this, QPoint{}).y();
    // The icon's square, at the top of a button that also carries its name
    const int square = std::min(first->width(), first->height());
    const int want = std::max(0, (score::headerHeight() - square) / 2);
    if(y != want)
    {
      mm.setTop(std::max(0, mm.top() + want - y));
      layout()->setContentsMargins(mm);
    }
  }
  void alignLater()
  {
    QMetaObject::invokeMethod(this, [this] { align(); }, Qt::QueuedConnection);
  }

  bool eventFilter(QObject* obj, QEvent* ev) override
  {
    if(obj == m_buttons
       && (ev->type() == QEvent::Resize || ev->type() == QEvent::Show
           || ev->type() == QEvent::LayoutRequest))
      alignLater();
    return QWidget::eventFilter(obj, ev);
  }

  void paintEvent(QPaintEvent*) override
  {
    // Of the chrome around the documents, which sets it apart from the panes
    QPainter p{this};
    p.fillRect(rect(), score::surfaces(QApplication::palette()).chrome);
  }

  void contextMenuEvent(QContextMenuEvent* ev) override
  {
    if(m_menu)
      m_menu->popup(ev->globalPos());
  }

  QMenu* m_menu{};
  QPointer<QToolBar> m_buttons;
  Qt::Edge m_edge{};
};

//! The open documents' tabs: the one being edited stands out, its name
//! underlined; the button for a new document follows the last tab.
class DocumentTabBar final : public QTabBar
{
public:
  DocumentTabBar()
  {
    // As tall as the header bands, which follow the skin's fonts
    score::onSkinChange(this, [this] { updateGeometry(); });
    connect(this, &QTabBar::currentChanged, this, [this] { recolor(); });
  }

  QToolButton* plus{};

  void recolor()
  {
    const auto& pal = palette();
    for(int i = 0; i < count(); i++)
      setTabTextColor(
          i, i == currentIndex() ? pal.color(QPalette::HighlightedText)
                                 : pal.color(QPalette::WindowText).darker(130));
  }

  void placePlus()
  {
    if(!plus)
      return;
    auto host = plus->parentWidget();
    if(!isVisible() || count() == 0 || !host)
    {
      plus->hide();
      return;
    }
    // After the last tab, or at the end of the row, in the room kept for it,
    // when the tabs scroll: never out of sight
    const QRect last = tabRect(count() - 1);
    const int x = std::min(
        mapTo(host, QPoint{last.right(), 0}).x() + 4, host->width() - plus->width() - 2);
    plus->move(x, mapTo(host, QPoint{}).y() + (height() - plus->height()) / 2);
    plus->show();
    plus->raise();
  }

  //! As tall as the header bands, with the room of the unsaved mark whether
  //! it shows or not: saving does not move the tabs after it
  QSize tabSizeHint(int index) const override
  {
    QSize sz = QTabBar::tabSizeHint(index);
    sz.setHeight(score::headerHeight());
    sz.rwidth() += dotSlot;
    return sz;
  }
  QSize minimumTabSizeHint(int index) const override
  {
    QSize sz = QTabBar::minimumTabSizeHint(index);
    sz.setHeight(score::headerHeight());
    sz.rwidth() += dotSlot;
    return sz;
  }

  //! A document with changes not saved
  static bool unsaved(const QTabBar& bar, int i)
  {
    return bar.tabData(i).toBool();
  }
  static constexpr int dotSlot = 12;

  void tabInserted(int) override { recolor(); }
  void tabRemoved(int) override { recolor(); }
  void changeEvent(QEvent* e) override
  {
    if(e->type() == QEvent::PaletteChange)
      recolor();
    QTabBar::changeEvent(e);
  }
  void tabLayoutChange() override { placePlus(); }
  void resizeEvent(QResizeEvent* e) override
  {
    QTabBar::resizeEvent(e);
    placePlus();
  }
  void moveEvent(QMoveEvent* e) override
  {
    QTabBar::moveEvent(e);
    placePlus();
  }
  void showEvent(QShowEvent* e) override
  {
    QTabBar::showEvent(e);
    placePlus();
  }
  void hideEvent(QHideEvent* e) override
  {
    QTabBar::hideEvent(e);
    if(plus)
      plus->hide();
  }

  void paintEvent(QPaintEvent*) override
  {
    // On the chrome; the current document's tab of the colour of its header
    // below, as if continuing it, its name underlined as the shown mode's
    QPainter p{this};
    const auto s = score::surfaces(QApplication::palette());
    p.fillRect(rect(), s.chrome);
    score::drawHairline(
        p, QPointF(0, height() - 1), QPointF(width(), height() - 1), s.divider);
    const int cur = currentIndex();
    for(int i = 0; i < count(); i++)
    {
      QRect r = tabRect(i);
      if(!r.intersects(rect()))
        continue;
      if(i == cur)
        p.fillRect(r, s.header);
      else
      {
        score::drawHairline(
            p, QPointF(r.right(), r.top() + 6), QPointF(r.right(), r.bottom() - 6),
            s.divider);
      }
      QRect text = r.adjusted(10, 0, -6, 0);
      if(auto close = tabButton(i, QTabBar::RightSide))
        text.setRight(close->geometry().left() - 4);
      // The unsaved mark: a dot of its own size, in a slot of its own
      const QRect dot{text.right() - dotSlot + 3, r.center().y() - 3, 6, 6};
      text.setRight(text.right() - dotSlot);
      if(unsaved(*this, i))
      {
        p.save();
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(tabTextColor(i));
        p.drawEllipse(QRectF(dot));
        p.restore();
      }
      const QString name = fontMetrics().elidedText(tabText(i), Qt::ElideMiddle, text.width());
      p.setPen(tabTextColor(i));
      p.drawText(text, Qt::AlignVCenter | Qt::AlignLeft, name);
      if(i == cur)
      {
        // Two clear rows under the text, on whole pixels
        const QFontMetrics& fm = fontMetrics();
        const int y = std::min(r.center().y() + (fm.height() + 1) / 2 + 2, r.bottom() - 3);
        const int w = std::max(12, fm.horizontalAdvance(name));
        p.fillRect(QRect{text.left(), y, w, 2}, score::accent(palette()));
      }
    }
  }
};

class DocumentTabWidget final : public QTabWidget
{
public:
  DocumentTabWidget()
      : m_bar{new DocumentTabBar}
  {
    setTabBar(m_bar);
  }
  DocumentTabBar* bar() const noexcept { return m_bar; }

private:
  DocumentTabBar* m_bar{};
};

/**
 * A pane dragged shut by its splitter handle is hidden, with the handle, once
 * the mouse lets go of it. Hidden during the drag, it could not be dragged
 * open again, and the handle, gone while pressed, stayed drawn pressed.
 */
struct FoldOnRelease final : QObject
{
  FoldOnRelease(QSplitter* sp, int index, QWidget* pane)
      : QObject{pane}
      , m_sp{sp}
      , m_pane{pane}
      , m_index{index}
  {
    // The handle before the pane, or after it for the first one
    if(auto handle = sp->handle(index == 0 ? 1 : index))
      handle->installEventFilter(this);
    connect(sp, &QSplitter::splitterMoved, this, [this] {
      if(!m_dragging)
        fold();
    });
  }

  void fold()
  {
    if(m_sp && m_pane && m_sp->sizes().value(m_index) <= 1)
      m_pane->hide();
  }

  bool eventFilter(QObject*, QEvent* ev) override
  {
    if(ev->type() == QEvent::MouseButtonPress)
      m_dragging = true;
    else if(ev->type() == QEvent::MouseButtonRelease)
    {
      m_dragging = false;
      // After the handle has handled the release
      QMetaObject::invokeMethod(this, [this] { fold(); }, Qt::QueuedConnection);
    }
    return false;
  }

  QPointer<QSplitter> m_sp;
  QPointer<QWidget> m_pane;
  int m_index{};
  bool m_dragging{};
};

//! The lists of a side panel (devices, objects, history...) are drawn on the
//! pane itself, without a frame or a box of their own: done whenever the
//! panel is shown or laid out again, for the lists it made since.
struct FlatPanelLists final : QObject
{
  using QObject::QObject;
  static void flatten(QWidget& panel)
  {
    const auto s = score::surfaces(QApplication::palette());
    const QColor alternate = s.panel.lighter(108);
    for(auto view : panel.findChildren<QAbstractItemView*>())
    {
      if(!view->property("score_flat").toBool())
      {
        view->setProperty("score_flat", true);
        view->setFrameShape(QFrame::NoFrame);
      }
      // Again with each skin: the colours set here are not the skin's any more
      if(view->palette().color(QPalette::Base) == s.panel
         && view->palette().color(QPalette::AlternateBase) == alternate)
        continue;
      QPalette pal = view->palette();
      pal.setColor(QPalette::Base, s.panel);
      pal.setColor(QPalette::AlternateBase, alternate);
      view->setPalette(pal);
    }
  }
  bool eventFilter(QObject* obj, QEvent* ev) override
  {
    // Shown, given new widgets (a document opened), or in another skin
    switch(ev->type())
    {
      case QEvent::Show:
      case QEvent::LayoutRequest:
      case QEvent::PaletteChange:
        flatten(*static_cast<QWidget*>(obj));
        break;
      default:
        break;
    }
    return false;
  }
};

class TitleBar : public QWidget
{
public:
  TitleBar()
      : m_font{score::defaultApplicationFont()}
  {
    setSizePolicy(QSizePolicy::MinimumExpanding, QSizePolicy::Fixed);
    m_font.setBold(true);
    // The header height follows the skin's fonts
    score::onSkinChange(this, [this] { updateGeometry(); });
  }

  void setText(const QString& txt)
  {
    m_text = txt.toUpper();
    update();
  }

  QSize sizeHint() const override
  {
    return {100, std::max(QFontMetrics{m_font}.height() + 4, score::headerHeight())};
  }

  void paintEvent(QPaintEvent* ev) override
  {
    if(!m_skinConnected)
    {
      // Deferred to the first paint: the window is built before the
      // application context Skin::instance() needs.
      m_skinConnected = true;
      QObject::connect(
          &score::Skin::instance(), &score::Skin::changed, this,
          &TitleBar::applySkinFont);
      applySkinFont();
    }

    QPainter painter{this};
    // On the pane itself, as the start of its content: one height with the
    // documents' header bands, so that the names line up
    painter.setFont(m_font);
    // A title: never fainter than body text on the pane
    const auto& pal = palette();
    painter.setPen(score::readable(
        pal.color(QPalette::WindowText), pal.color(QPalette::Window), 4.5));
    painter.drawText(rect(), Qt::AlignCenter, m_text);
  }

private:
  void applySkinFont()
  {
    const auto& f = score::Skin::instance().TitleFont;
    if(f == m_font)
      return;
    m_font = f;
    updateGeometry();
    update();
  }

  QString m_text;
  QFont m_font;
  bool m_skinConnected{};
};

View::View(QObject* parent)
    : QMainWindow{}
{
  // Every widget and window created from here on shows score's cursors.
  score::CursorTheme::instance().install();
  // Return in a field ends the edit, in every window, rather than stopping the
  // transport
  score::claimSingleLineEditorKeys(*this);

  setAutoFillBackground(false);
  setObjectName("View");
  setWindowIcon(QIcon("://ossia-score.png"));
  setTitle(*this, nullptr, false);

  score::setSkinIconSize(this, 24);

  const bool integrated = score::windowFrame() == score::WindowFrame::Integrated;
  if(integrated)
  {
#if defined(__APPLE__)
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    setWindowFlag(Qt::ExpandedClientAreaHint);
    setWindowFlag(Qt::NoTitleBarBackgroundHint);
    setAttribute(Qt::WA_ContentsMarginsRespectsSafeArea, false);
#endif
#else
    setWindowFlag(Qt::FramelessWindowHint);
#endif
  }

  // Only for the toolbars of add-ons: score's own tools are in the documents
  topleftToolbar = new QWidget;
  topleftToolbar->setLayout(new score::MarginLess<QHBoxLayout>);
  topleftToolbar->hide();

  {
    auto leftLabel = new TitleBar;
    leftTabs = new FixedTabWidget;
    connect(leftTabs, &FixedTabWidget::actionTriggered, this, [=](QAction* act, bool b) {
      leftLabel->setText(act->iconText());
    });
    ((QVBoxLayout*)leftTabs->layout())->insertWidget(0, topleftToolbar);
    ((QVBoxLayout*)leftTabs->layout())->insertWidget(1, leftLabel);
    // The title band across the pane, on the line of the document's header
    // and of the right pane's title; the panels below it with some room
    leftTabs->layout()->setContentsMargins(0, 0, 0, 0);
    leftTabs->layout()->setSpacing(0);
    score::onSkinChange(leftTabs, [tabs = leftTabs] {
      const int m = score::scaledPixels(8);
      tabs->setContentMargins({m, m, m, m});
    });
  }

  // Qt opens a new window on the screen under the mouse and only centres it
  // when it fits there: a window sized for another screen keeps the logical
  // position 0,0, which a screen of another scale maps far outside the
  // desktop. Size and place it on that screen ourselves.
  {
    auto screen = QGuiApplication::screenAt(QCursor::pos());
    if(!screen)
      screen = QGuiApplication::primaryScreen();
    // The geometry set here excludes the title bar, whose height is only
    // known once the window exists: keep room for one as tall as Windows'.
    // A Wayland compositor does not tell Qt about its panels: the available
    // geometry is the whole output, so keep room for one panel as well.
    int reserved = 32;
    if(QGuiApplication::platformName().startsWith(QLatin1String("wayland")))
      reserved += 48;
    QRect available = screen->availableGeometry();
    available.setTop(available.top() + reserved);

    // Three quarters of the screen, but never smaller than what the start
    // screen covering the window draws at full size (880x640), as long as the
    // window and its borders still fit: 75% of a 4K screen at 300% is
    // 960x540. Below that, the start screen shrinks its header.
    const auto side = [](int avail, int floor) {
      const int preferred = static_cast<int>(avail * 0.75);
      return std::max(preferred, std::min(floor, avail - 16));
    };
    QRect rect{0, 0, side(available.width(), 1000), side(available.height(), 680)};
    rect.moveCenter(available.center());
    this->setGeometry(rect);
  }

  auto totalWidg = new RectSplitter;
  totalWidg->setContentsMargins(0, 0, 0, 0);
  totalWidg->addWidget(leftTabs);

  {
    auto rs = new RectSplitter{Qt::Vertical};
    // Deferred: the window is built before the application context
    // Skin::instance() needs.
    score::onSkinChange(rs, [rs] {
      rs->brush = score::Skin::instance().Background1.color();
      rs->update();
    });
    centralDocumentWidget = rs;
    totalWidg->addWidget(centralDocumentWidget);
    centralDocumentWidget->setContentsMargins(0, 0, 0, 0);

    // auto lay = new score::MarginLess<QVBoxLayout>(centralDocumentWidget);
    auto docTabs = new DocumentTabWidget;
    centralTabs = docTabs;
    centralTabs->setContentsMargins(0, 0, 0, 0);
    centralTabs->setMovable(false);

    centralTabs->setObjectName("Documents");
    centralTabs->setContentsMargins(0, 0, 0, 0);
    // No frame around the documents: they meet the transport and the panes
    centralTabs->setDocumentMode(true);
    centralTabs->tabBar()->setDocumentMode(true);
    centralTabs->tabBar()->setDrawBase(false);
    // Only with several documents: a single one is named in its header
    centralTabs->tabBar()->setAutoHide(!integrated);
    if(integrated)
      centralTabs->tabBar()->hide();
    centralTabs->tabBar()->setElideMode(Qt::ElideMiddle);
    centralTabs->tabBar()->setExpanding(false);
    {
      // A new document, beside the open ones
      auto newDoc = new QAction{tr("New document"), this};
      score::setHelp(
          newDoc, score::withShortcut(tr("New document"), QKeySequence::New),
          score::withShortcut(tr("New document"), QKeySequence::New)
              + tr("\nAn empty score, beside the open ones."));
      connect(newDoc, &QAction::triggered, this, [] {
        score::GUIAppContext().actions.action<Actions::New>().action()->trigger();
      });
      if(integrated)
      {
        headerBar = new HeaderBar{*centralTabs, newDoc, this};
      }
      else
      {
        auto plus = new QToolButton{centralTabs};
        plus->setObjectName("NewDocumentButton");
        plus->setAutoRaise(true);
        plus->setDefaultAction(newDoc);
        score::setSkinIconSize(plus, 20);
        // Deferred, as the icons need the application context, which the
        // main window is built before: onSkinChange calls at once when a skin
        // exists
        QTimer::singleShot(0, plus, [plus, newDoc] {
          score::onSkinChange(plus, [newDoc] {
            setIcons(
                newDoc, QStringLiteral(":/icons/add_on.png"),
                QStringLiteral(":/icons/add_on.png"), QStringLiteral(":/icons/add_off.png"),
                QStringLiteral(":/icons/add_disabled.png"));
          });
        });
        docTabs->bar()->plus = plus;
        // The + keeps its room after the last tab: the tabs are elided first
        auto room = new QWidget;
        docTabs->setCornerWidget(room, Qt::TopRightCorner);
        score::onSkinChange(room, [room, plus] {
          room->setFixedSize(plus->sizeHint().width() + 8, 1);
        });
      }
    }

    // The menu bar is of the chrome around the documents
    score::onSkinChange(this, [this] {
      auto bar = applicationMenuBar();
      QPalette pal = bar->palette();
      pal.setColor(QPalette::Window, score::surfaces(QApplication::palette()).chrome);
      bar->setPalette(pal);
      bar->setAutoFillBackground(true);
    });

    // Ctrl+Tab and Ctrl+Shift+Tab go through the open documents
    const auto cycle = [this](int dir) {
      const int n = centralTabs->count();
      if(n > 1)
        centralTabs->setCurrentIndex((centralTabs->currentIndex() + dir + n) % n);
    };
    nextDocument = new QAction{tr("Next document"), this};
    nextDocument->setShortcut(QKeySequence::NextChild);
    score::setHelp(
        nextDocument, score::withShortcut(tr("Next document"), QKeySequence::NextChild),
        score::withShortcut(tr("Next document"), QKeySequence::NextChild)
            + tr("\nShow the open document after this one."));
    nextDocument->setShortcutContext(Qt::ApplicationShortcut);
    connect(nextDocument, &QAction::triggered, this, [cycle] { cycle(1); });
    previousDocument = new QAction{tr("Previous document"), this};
    previousDocument->setShortcut(QKeySequence::PreviousChild);
    score::setHelp(
        previousDocument,
        score::withShortcut(tr("Previous document"), QKeySequence::PreviousChild),
        score::withShortcut(tr("Previous document"), QKeySequence::PreviousChild)
            + tr("\nShow the open document before this one."));
    previousDocument->setShortcutContext(Qt::ApplicationShortcut);
    connect(previousDocument, &QAction::triggered, this, [cycle] { cycle(-1); });
    addAction(nextDocument);
    addAction(previousDocument);
    // Each tab's tooltip is its file: the help is the bar's
    {
      auto bar = headerBar ? static_cast<QWidget*>(&headerBar->tabs())
                           : static_cast<QWidget*>(centralTabs->tabBar());
      bar->setStatusTip(
          tr("Open documents\nThe shown one stands out. %1 and %2 go through them.")
              .arg(
                  QKeySequence{QKeySequence::NextChild}.toString(QKeySequence::NativeText),
                  QKeySequence{QKeySequence::PreviousChild}.toString(
                      QKeySequence::NativeText)));
      bar->setWhatsThis(bar->statusTip());
    }
    // centralTabs->setSizePolicy(QSizePolicy::Minimum,QSizePolicy::Minimum);
    rs->addWidget(centralTabs);

    transportBar = new BottomToolbarWidget;
    new score::MarginLess<QGridLayout>{transportBar};
    new TipsAbove{*transportBar};
    score::onSkinChange(transportBar, [tb = transportBar] {
      // A header band's height, or the skin's clock's if it needs more,
      // with room above and below: its content centred under the line on top
      const int clock = QFontMetrics{score::Skin::instance().TimecodeFont}.height() + 6;
      const int air = score::scaledPixels(5);
      tb->setFixedHeight(std::max(score::headerHeight(), clock) + 2 * air);
      // Room from the window's edges
      const int m = score::scaledPixels(8);
      tb->layout()->setContentsMargins(m, air + 1, m, air);
    });
    // The transport runs under the whole window, as the chrome around the
    // documents; the bottom panel (the mixer) opens above it, under them

    bottomTabs = new FixedTabWidget;
    bottomTabs->brush = qApp->palette().brush(QPalette::Window);
    bottomTabs->setContentsMargins(0, 0, 0, 0);
    bottomTabs->setMaximumHeight(300);

    rs->addWidget(bottomTabs);
    rs->setCollapsible(0, false);
    rs->setCollapsible(1, true);
    // Folded, the bottom panel is hidden, and its splitter handle with it:
    // the handle of a pane of no height was a band above the transport
    bottomTabs->hide();
    connect(
        bottomTabs, &FixedTabWidget::actionTriggered, this,
        [rs, tabs = bottomTabs](QAction*, bool ok) {
      if(ok)
      {
        tabs->show();
        QList<int> sz = rs->sizes();
        if(sz[1] <= 1)
        {
          sz[1] = 200;
          rs->setSizes(sz);
        }
      }
      else
      {
        tabs->hide();
      }
    });
    // Also when folded by dragging its handle down
    new FoldOnRelease{rs, 1, bottomTabs};
  }

  {
    auto rightLabel = new TitleBar;
    rightTabs = new FixedTabWidget;

    rightSplitter = new RectSplitter{Qt::Vertical};
    rightSplitter->setContentsMargins(0, 0, 0, 0);

    connect(
        rightTabs, &FixedTabWidget::actionTriggered, this,
        [=](QAction* act, bool b) { rightLabel->setText(act->iconText()); });
    ((QVBoxLayout*)rightTabs->layout())->insertWidget(0, rightLabel);
    score::onSkinChange(rightTabs, [tabs = rightTabs] {
      const int m = score::scaledPixels(8);
      tabs->setContentMargins({m, m, m, m});
    });
  }
  totalWidg->addWidget(rightTabs);
  // Unchecking the shown tab folds its pane away; checking one unfolds it
  // to the width it had
  // Folded, a pane is hidden, and its splitter handle with it: the handle of
  // a pane of no width made a second line beside the panel column
  // The documents' width alone gives or takes the pane's: the other pane
  // keeps its own
  const auto foldWith = [this](FixedTabWidget* tabs, QSplitter* sp, int index) {
    auto width = std::make_shared<int>(score::scaledPixels(280));
    const auto resize = [sp, index](QList<int> sz, int pane, int handle) {
      int total = handle;
      for(int v : std::as_const(sz))
        total += v;
      sz[index] = pane;
      int sides = 0;
      for(int i = 0; i < sz.size(); i++)
        if(i != 1)
          sides += sz[i];
      sz[1] = std::max(0, total - sides);
      sp->setSizes(sz);
    };
    connect(
        tabs, &FixedTabWidget::actionTriggered, this,
        [tabs, sp, index, width, resize](QAction*, bool ok) {
      if(ok && tabs->isHidden())
      {
        const QList<int> sz = sp->sizes();
        tabs->show();
        if(sz.size() > index)
          resize(sz, *width, -sp->handleWidth());
      }
      else if(!ok && !tabs->isHidden())
      {
        const QList<int> sz = sp->sizes();
        if(sz.size() > index && sz[index] > 1)
          *width = sz[index];
        tabs->hide();
        if(sz.size() > index)
          resize(sz, 0, sp->handleWidth());
      }
    });
    // Folded by dragging its handle: hidden as well
    new FoldOnRelease{sp, index, tabs};
  };
  foldWith(leftTabs, totalWidg, 0);
  foldWith(rightTabs, totalWidg, 2);

  // A pane folded or unfolded with the splitter handle: its button follows,
  // so that it always says whether the pane is visible
  const auto followSplitter = [](QSplitter* sp, int index, FixedTabWidget* tabs) {
    connect(sp, &QSplitter::splitterMoved, tabs, [sp, index, tabs] {
      const auto sz = sp->sizes();
      if(sz.size() <= index)
        return;
      if(sz[index] <= 1)
      {
        if(auto act = tabs->actionGroup()->checkedAction())
          act->setChecked(false);
      }
      else if(!tabs->actionGroup()->checkedAction())
      {
        if(auto act = tabs->actionFor(tabs->currentWidget()))
          act->setChecked(true);
      }
    });
  };
  followSplitter(totalWidg, 0, leftTabs);
  followSplitter(totalWidg, 2, rightTabs);
  followSplitter(static_cast<QSplitter*>(centralDocumentWidget), 1, bottomTabs);

  // The panel buttons run along the window's edges, outside the splitter:
  // they stay where they are when a pane is folded away.
  {
    leftTabs->setSecondaryPriority(25);
    auto left = new EdgeStrip{Qt::LeftEdge};
    left->addButtons(leftTabs->detachButtons(Qt::LeftEdge));
    auto right = new EdgeStrip{Qt::RightEdge};
    right->addButtons(rightTabs->detachButtons(Qt::RightEdge));

    showPanelNames = new QAction{tr("Show panel names"), this};
    showPanelNames->setCheckable(true);
    score::setHelp(
        showPanelNames, tr("Show panel names"),
        tr("Show panel names\nWrite the name of each panel beside its icon on the "
           "window edges."));
    connect(showPanelNames, &QAction::toggled, this, [this](bool show) {
      for(auto tabs : {leftTabs, rightTabs})
        tabs->setShowNames(show);
      QSettings{}.setValue(QStringLiteral("Skin/PanelNames"), show);
    });
    for(auto strip : {left, right})
    {
      strip->m_menu = new QMenu{strip};
      strip->m_menu->addAction(showPanelNames);
    }
    // Also on the left panels' buttons; the right pane's have menus of their
    // own (where a process's editor goes)
    connect(
        leftTabs, &FixedTabWidget::tabContextMenuRequested, left,
        [left](QWidget*, QPoint pos) { left->m_menu->popup(pos); });
    showPanelNames->setChecked(
        QSettings{}.value(QStringLiteral("Skin/PanelNames")).toBool());

    auto window = new QWidget;
    window->setObjectName("MainWindowContent");
    // The parts touch, with their own lines between them: no spacing
    auto column = new score::MarginLess<QVBoxLayout>{window};
    column->setSpacing(0);
    if(headerBar)
    {
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
      window->setAttribute(Qt::WA_ContentsMarginsRespectsSafeArea, false);
#endif
      column->addWidget(headerBar);
    }
    auto lay = new score::MarginLess<QHBoxLayout>;
    lay->setSpacing(0);
    lay->addWidget(left);
    lay->addWidget(totalWidg, 1);
    lay->addWidget(right);
    column->addLayout(lay, 1);
    column->addWidget(transportBar);
    m_splitter = totalWidg;
    setCentralWidget(window);
  }
  connect(centralTabs, &QTabWidget::currentChanged, this, [&](int index) {
    static QMetaObject::Connection saved_connection;
    QObject::disconnect(saved_connection);

    setCursor(score::Skin::instance().CursorPointer);
    if(headerBar)
      headerBar->refresh();

    auto widg = centralTabs->widget(index);
    auto doc = m_documents.find(widg);
    if(doc == m_documents.end())
    {
      setTitle(*this, nullptr, false);
      return;
    }

    auto& document = const_cast<score::Document&>(doc->second->document());
    activeDocumentChanged(document.model().id());

    setTitle(*this, &document, !document.commandStack().isAtSavedIndex());
    saved_connection = connect(
        &document.commandStack(), &score::CommandStack::saveIndexChanged, this,
        [this, doc = &document](bool state) { setTitle(*this, doc, !state); });
  }, Qt::QueuedConnection);

  connect(centralTabs, &QTabWidget::tabCloseRequested, this, [&](int index) {
    closeRequested(m_documents.at(centralTabs->widget(index))->document().model().id());
  });
}
void View::setPresenter(Presenter* p)
{
  m_presenter = p;
}
void View::addDocumentView(DocumentView* doc)
{
  doc->setParent(this);
  auto widg = doc->widget();
  m_documents.insert(std::make_pair(widg, doc));
  centralTabs->addTab(widg, {});
  // Another document may now share its name
  updateDocumentTabs();
  // A dot on the tab of a document with changes to save
  connect(
      &doc->document().commandStack(), &score::CommandStack::saveIndexChanged, doc,
      [this, doc] { updateDocumentTab(*doc); });
  centralTabs->setCurrentIndex(centralTabs->count() - 1);
  centralTabs->setTabsClosable(true);
  sizeChanged(size());
}

void View::updateDocumentTab(DocumentView& doc)
{
  const int index = centralTabs->indexOf(doc.widget());
  if(index == -1)
    return;

  // The file's name without score's extension, and its folder when another
  // open file has the same name; the whole path in the tooltip. A document
  // never saved has no folder: "Untitled", numbered in the order of the tabs.
  const auto fileOf = [](const DocumentView& d) {
    return d.document().metadata().fileName();
  };
  const auto untitled = [](const QString& path) {
    return !path.contains(QLatin1Char('/')) && !path.contains(QLatin1Char('\\'));
  };
  const auto nameOf = [](const QString& path) {
    QString name = QFileInfo{path}.fileName();
    for(const auto ext : {QLatin1String(".scorebin"), QLatin1String(".scorejson"),
                          QLatin1String(".score")})
      if(name.endsWith(ext, Qt::CaseInsensitive))
      {
        name.chop(ext.size());
        break;
      }
    return name.isEmpty() ? path : name;
  };
  const QString path = fileOf(doc);
  QString name;
  if(untitled(path))
  {
    int rank = 0;
    for(int i = 0; i <= index; i++)
      if(auto it = m_documents.find(centralTabs->widget(i));
         it != m_documents.end() && untitled(fileOf(*it->second)))
        rank++;
    name = rank > 1 ? tr("Untitled %1").arg(rank) : tr("Untitled");
  }
  else
  {
    name = nameOf(path);
    for(const auto& [w, other] : m_documents)
    {
      const QString otherPath = fileOf(*other);
      if(other != &doc && !untitled(otherPath) && nameOf(otherPath) == name)
      {
        const QString folder = QFileInfo{path}.dir().dirName();
        if(!folder.isEmpty())
          name += QStringLiteral(" \u2014 ") + folder;
        break;
      }
    }
  }
  centralTabs->setTabText(index, name);
  centralTabs->tabBar()->setTabData(index, !doc.document().commandStack().isAtSavedIndex());
  centralTabs->tabBar()->update();
  centralTabs->setTabToolTip(index, QDir::toNativeSeparators(path));
  if(headerBar)
    headerBar->refresh();
}

void View::updateDocumentTabs()
{
  for(const auto& [w, doc] : m_documents)
    updateDocumentTab(*doc);
}

void View::setupPanel(PanelDelegate* v)
{
  {
    // First time we get there, register the additional helper panel
    static int ok = false;
    if(!ok)
    {
      ok = true;
      static HelperPanelDelegate hd(v->context());
      m_status = hd.status;
      auto& windows = v->context().menus.get().at(score::Menus::Windows());
      windows.menu()->addAction(nextDocument);
      windows.menu()->addAction(previousDocument);
      windows.menu()->addSeparator();
      windows.menu()->addAction(showPanelNames);
      windows.menu()->addSeparator();
      setupPanel(&hd);
    }
  }
  using namespace std;
  auto w = v->widget();
  if(v->defaultPanelStatus().dock != Qt::BottomDockWidgetArea)
    w->installEventFilter(new FlatPanelLists{w});

  QAction* toggle{};
  // Add the panel
  switch(v->defaultPanelStatus().dock)
  {
    case Qt::LeftDockWidgetArea: {
      auto [idx, act] = leftTabs->addTab(w, v->defaultPanelStatus());
      toggle = act;

      break;
    }
    case Qt::RightDockWidgetArea: {
      // The object tree, inspector and help text are stacked together in a
      // single "Inspector" tab, set up once every panel is known.
      // Every other right panel gets a tab of its own.
      auto& status = v->defaultPanelStatus();
      if(status.prettyName == QObject::tr("Inspector"))
      {
        inspectorPanel = v;
      }
      else if(status.prettyName == QObject::tr("Objects"))
      {
        objectPanel = v;
      }
      else if(status.prettyName == QObject::tr("Info"))
      {
        infoPanel = v;
      }
      else
      {
        auto [idx, act] = rightTabs->addTab(w, status);
        toggle = act;
      }

      break;
    }
    case Qt::BottomDockWidgetArea: {
      auto [tabIdx, act] = bottomTabs->addTab(w, v->defaultPanelStatus());
      toggle = act;

      break;
    }
    default:
      SCORE_ABORT;
  }

  if(toggle)
  {
    auto& mw = v->context().menus.get().at(score::Menus::Windows());
    addAction(toggle);
    mw.menu()->addAction(toggle);

    // Maybe show the panel
    if(v->defaultPanelStatus().shown)
      toggle->toggle();
  }
}

void View::allPanelsAdded()
{
  auto splitter = m_splitter;

  // Inspector tab: objects / inspector / help stacked vertically
  {
    PanelDelegate* title{};
    for(auto panel : {objectPanel, inspectorPanel, infoPanel})
    {
      if(!panel)
        continue;
      rightSplitter->addWidget(panel->widget());
      if(!title || panel == inspectorPanel)
        title = panel;
    }

    if(title)
    {
      auto [idx, toggle]
          = rightTabs->addTab(rightSplitter, title->defaultPanelStatus(), 0);
      auto& mw = title->context().menus.get().at(score::Menus::Windows());
      addAction(toggle);
      mw.menu()->addAction(toggle);
    }
    else
    {
      rightSplitter->hide();
    }
  }

  // Show the device explorer first
  if(!leftTabs->actionGroup()->actions().empty())
    leftTabs->setTab(0);
  // Show the inspector first
  if(rightTabs->actionFor(rightSplitter))
    rightTabs->showTab(rightSplitter);
  else if(!rightTabs->actionGroup()->actions().empty())
    rightTabs->setTab(0);

  QTimer::singleShot(100, this, [=] {
    int w = splitter->width();
    {
      splitter->setSizes({int(0.19 * w), int(0.66 * w), int(0.15 * w)});
    }
  });
}

QAction* View::addRightPanel(QWidget* w, const PanelStatus& status)
{
  auto [idx, act] = rightTabs->addTab(w, status);
  return act;
}

void View::removeRightPanel(QWidget* w)
{
  rightTabs->removeTab(w);
}

void View::showRightPanel(QWidget* w)
{
  rightTabs->showTab(w);
}

void View::showPanel(QWidget* w)
{
  for(auto tabs : {leftTabs, rightTabs, bottomTabs})
    if(tabs)
      tabs->showTab(w);
}

void View::addTopToolbar(QToolBar* b)
{
  b->setFloatable(false);
  b->setMovable(false);
  topleftToolbar->layout()->addWidget(b);
  topleftToolbar->show();
}

void View::closeDocument(DocumentView* doc)
{
  for(int i = 0; i < centralTabs->count(); i++)
  {
    auto widg = doc->widget();
    if(widg == centralTabs->widget(i))
    {
      m_documents.erase(widg);

      centralTabs->removeTab(i);
      updateDocumentTabs();
      if(headerBar)
        headerBar->refresh();
      return;
    }
  }
}

QMenuBar* View::applicationMenuBar()
{
  if(headerBar)
    if(auto bar = headerBar->menuBar())
      return bar;
  return menuBar();
}

void View::restoreLayout() { }

void View::closeEvent(QCloseEvent* ev)
{
#if defined(__EMSCRIPTEN__)
  ev->ignore();
#else
  if(m_presenter->exit())
  {
    ev->accept();
  }
  else
  {
    ev->ignore();
  }
#endif
}

void View::on_fileNameChanged(DocumentView* d, const QString& newName)
{
  if(centralTabs->indexOf(d->widget()) == -1)
    return;
  updateDocumentTabs();
  setTitle(*this, &d->document(), !d->document().commandStack().isAtSavedIndex());
}

void View::changeEvent(QEvent* ev)
{
  if(m_presenter)
    if(ev->type() == QEvent::ActivationChange)
    {
      for(GUIApplicationPlugin* ctrl :
          m_presenter->applicationContext().guiApplicationPlugins())
      {
        ctrl->on_activeWindowChanged();
      }
    }

  if(headerBar && ev->type() == QEvent::WindowStateChange)
    headerBar->windowStateChanged();

  QMainWindow::changeEvent(ev);
}

void View::resizeEvent(QResizeEvent* e)
{
  QMainWindow::resizeEvent(e);
  sizeChanged(e->size());
}

void View::paintEvent(QPaintEvent* e)
{
  QMainWindow::paintEvent(e);
  if(contentsMargins().isNull())
    return;
  // The outline of a window without the system's frame
  const auto pal = QApplication::palette();
  QPainter p{this};
  p.setPen(score::mix(
      score::surfaces(pal).chrome, pal.color(QPalette::WindowText), 0.25));
  p.drawRect(rect().adjusted(0, 0, -1, -1));
}

void View::showEvent(QShowEvent* e)
{
  QMainWindow::showEvent(e);
  if(headerBar)
    headerBar->windowCreated();
  if(!m_notifications && m_splitter && score::interactiveSession())
    m_notifications = new NotificationStack{*this, *m_splitter};
}

bool score::View::event(QEvent* event)
{
  auto display = [this](QString tip) {
    if(!m_status)
      return;
    // Qt sends an empty tip when the mouse leaves what had one
    if(tip.trimmed().isEmpty())
    {
      m_status->setText(HelperPanelDelegate::defaultText());
      return;
    }

    auto idx = tip.indexOf(QChar('\n'));
    if(idx != -1)
    {
      tip.insert(idx, "</b>\n");
      tip.push_front("<b>");
    }
    else
    {
      tip.push_front("<b>");
      tip.push_back("</b>");
    }
    tip.replace(QChar('\n'), "<br/>");
    m_status->setText(tip);
  };

  if(event->type() == QEvent::StatusTip)
  {
    display(((QStatusTipEvent*)event)->tip());
  }

  return QMainWindow::event(event);
}

}
