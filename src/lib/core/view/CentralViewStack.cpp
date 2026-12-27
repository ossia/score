#include "CentralViewStack.hpp"

#include <score/model/Skin.hpp>
#include <score/widgets/ApplicationStyle.hpp>
#include <score/widgets/MarginLess.hpp>

#include <ossia/detail/math.hpp>

#include <QApplication>
#include <QContextMenuEvent>
#include <QCursor>
#include <QHBoxLayout>
#include <QPainter>
#include <QPointer>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QStatusTipEvent>
#include <QMouseEvent>
#include <QStyle>
#include <QStyleOptionFocusRect>
#include <QTabBar>
#include <QTimer>
#include <QVBoxLayout>

#include <wobjectimpl.h>

#include <algorithm>

W_OBJECT_IMPL(score::CentralViewStack)

namespace score
{
/**
 * The selector of the central views: one segmented control, the document's
 * modes first, then the other views. A tab bar underneath, for the close
 * buttons, the eliding and the scroll buttons.
 */
class ViewTabBar final : public QTabBar
{
public:
  //! The first entries are the modes of the document's view
  int modeCount{1};
  //! The mode the document's view is in, marked while another view is shown
  int mode{};

  ViewTabBar(QWidget* parent = nullptr)
      : QTabBar{parent}
  {
    setMouseTracking(true);
  }

  //! The help of the entry under the mouse, in the window's help panel, as
  //! a widget's status tip goes there
  bool event(QEvent* e) override
  {
    switch(e->type())
    {
      case QEvent::MouseMove:
        showHelp(tabAt(static_cast<QMouseEvent*>(e)->position().toPoint()));
        break;
      case QEvent::Leave:
        showHelp(-1);
        break;
      default:
        break;
    }
    return QTabBar::event(e);
  }

  QSize tabSizeHint(int index) const override
  {
    QFont f = font();
    f.setBold(true);
    const QFontMetrics fm{f};
    int w = fm.horizontalAdvance(tabText(index)) + 2 * hpad;
    if(!tabIcon(index).isNull())
      w += iconSize().width() + 4;
    if(auto close = tabButton(index, QTabBar::RightSide))
      w += close->sizeHint().width() + 2;
    // The first view after the modes is set apart from them
    if(index == modeCount && index > 0)
      w += apart;
    // A mode is never shrunk: it is the one control always shown. A few
    // pixels over the text, which the advance rounds down.
    const int h = std::max(fm.height() + 10, score::scaledPixels(26));
    return {std::min(w + 4, index < modeCount ? w + 4 : 260), h};
  }

  void showHelp(int idx)
  {
    if(idx == m_helpShown)
      return;
    m_helpShown = idx;
    QStatusTipEvent tip{idx >= 0 ? tabWhatsThis(idx) : QString{}};
    QCoreApplication::sendEvent(this, &tip);
  }
  int m_helpShown{-1};

  //! Room for every mode, whatever the address and the tools beside it take
  QSize minimumSizeHint() const override
  {
    QSize sz = QTabBar::minimumSizeHint();
    int w = 0;
    for(int i = 0; i < std::min(modeCount, count()); i++)
      w += tabSizeHint(i).width();
    if(count() > modeCount)
      w += minimumTabSizeHint(modeCount).width();
    sz.setWidth(std::max(sz.width(), w));
    return sz;
  }
  QSize minimumTabSizeHint(int index) const override
  {
    if(index < modeCount)
      return tabSizeHint(index);
    return QTabBar::minimumTabSizeHint(index);
  }

  void paintEvent(QPaintEvent*) override
  {
    QPainter p{this};
    p.setRenderHint(QPainter::Antialiasing);
    const auto& pal = palette();
    // Raised parts are lighter on dark skins, and white on light ones, which
    // sink the groove instead
    const QColor window = pal.window().color();
    const bool dark = window.lightnessF() < 0.5;
    const auto raised = [&](int amount) {
      return dark ? window.lighter(100 + amount) : pal.base().color();
    };

    // The groove the modes sit in; the other views are tabs of their own
    QRect modes;
    for(int i = 0; i < std::min(modeCount, count()); i++)
      if(isTabVisible(i))
        modes = modes.united(tabRect(i));
    const QColor groove = dark ? pal.base().color() : window.darker(110);
    p.setPen(Qt::NoPen);
    p.setBrush(groove);
    if(!modes.isNull())
      p.drawRoundedRect(QRectF(modes).adjusted(0.5, 2.5, -0.5, -2.5), 5, 5);

    // Bold for what is shown, unless the font has no bold of its own: a
    // pixel font's synthesised bold fills its letters in
    QFont bold = font();
    if(score::hasBold(bold))
      bold.setBold(true);
    const int cur = currentIndex();
    const bool modeShown = cur >= 0 && cur < modeCount;
    const int hovered = underMouse() ? tabAt(mapFromGlobal(QCursor::pos())) : -1;
    // The modes not shown, readable in the groove
    const QColor idle = score::readable(pal.color(QPalette::WindowText), groove, 4.5);
    for(int i = 0; i < count(); i++)
    {
      if(!isTabVisible(i))
        continue;
      QRect r = tabRect(i);
      if(i == modeCount && i > 0)
        r.setLeft(r.left() + apart);
      const bool isMode = i < modeCount;
      QRect content = r.adjusted(hpad, 0, -hpad, 0);
      if(auto close = tabButton(i, QTabBar::RightSide))
        content.setRight(close->geometry().left() - 2);

      const bool selected = i == cur;
      const bool hover = i == hovered && !selected;
      // The mode the document's view comes back in, while another view is
      // shown: marked quietly, the accent stays on what is shown
      const bool remembered = !modeShown && i == mode && isMode;
      if(!isMode)
      {
        p.setBrush(selected || dark ? raised(selected ? 60 : 25) : window.darker(106));
        p.drawRoundedRect(QRectF(r).adjusted(1.5, 3.5, -1.5, -3.5), 4, 4);
      }
      else if(selected || hover)
      {
        p.setBrush(selected ? raised(60) : score::mix(groove, raised(60), 0.5));
        p.drawRoundedRect(QRectF(r).adjusted(2.5, 4.5, -2.5, -4.5), 4, 4);
      }
      // Under the text with two clear rows, on whole pixels: a line of the
      // accent for what is shown, a hairline for the remembered mode
      if(selected || remembered)
      {
        const QFontMetrics fm{selected ? bold : font()};
        const int textBottom = r.center().y() + (fm.height() + 1) / 2;
        const int y = std::min(textBottom + 2, r.bottom() - 4);
        const int w = std::max(12, std::min(fm.horizontalAdvance(tabText(i)), content.width()));
        const QRect line{r.center().x() - w / 2, y, w, selected ? 2 : 1};
        p.save();
        p.setRenderHint(QPainter::Antialiasing, false);
        p.fillRect(line, selected ? score::accent(pal) : score::mix(groove, idle, 0.5));
        p.restore();
      }

      if(const QIcon icon = tabIcon(i); !icon.isNull())
      {
        const QRect ir = QStyle::alignedRect(
            layoutDirection(), Qt::AlignLeft | Qt::AlignVCenter, iconSize(), content);
        icon.paint(&p, ir, Qt::AlignCenter, QIcon::Normal, selected ? QIcon::On : QIcon::Off);
        content.setLeft(ir.right() + 5);
      }

      p.setFont(selected ? bold : font());
      if(selected)
        p.setPen(pal.color(dark ? QPalette::HighlightedText : QPalette::WindowText));
      else if(hover)
        p.setPen(pal.color(QPalette::ButtonText));
      else
        p.setPen(isMode ? idle : pal.color(QPalette::WindowText));
      const QString text
          = isMode ? tabText(i)
                   : p.fontMetrics().elidedText(
                         tabText(i), Qt::ElideRight, std::max(0, content.width()));
      p.drawText(content, Qt::AlignCenter, text);
      p.setPen(Qt::NoPen);
    }

    // Reached with Tab, the arrows go through the views: the current one
    // outlined as the other controls with the keyboard's focus
    if(hasFocus() && cur >= 0)
    {
      QStyleOptionFocusRect focus;
      focus.initFrom(this);
      focus.rect = tabRect(cur).adjusted(3, 5, -3, -5);
      style()->drawPrimitive(QStyle::PE_FrameFocusRect, &focus, &p, this);
    }
  }

  //! Between the modes and the views after them
  static constexpr int apart = 10;
  static constexpr int hpad = 12;
};

/**
 * The row above the views: the address on the left, the tools on the right,
 * and the selector with the modes of the document's view centred whatever
 * is beside them and however many other views are open; those follow the
 * modes on their right.
 */
class NavigationBar final : public QWidget
{
public:
  NavigationBar()
  {
    setObjectName("NavigationBar");
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    // As tall as the header bands, which follow the skin's fonts
    score::onSkinChange(this, [this] { updateGeometry(); });
  }

  QPointer<QWidget> back;
  QPointer<QWidget> left;
  ViewTabBar* tabs{};
  QPointer<QWidget> right;

  void track(QWidget* w)
  {
    if(!w)
      return;
    w->setParent(this);
    w->installEventFilter(this);
    w->show();
    relayout();
  }

  QSize sizeHint() const override
  {
    int h = 0;
    for(QWidget* w : {back.data(), left.data(), (QWidget*)tabs, right.data()})
      if(w && !w->isHidden())
        h = std::max(h, w->sizeHint().height());
    return {200, std::max(h + 2, score::headerHeight())};
  }
  QSize minimumSizeHint() const override { return {0, sizeHint().height()}; }

  bool eventFilter(QObject* obj, QEvent* ev) override
  {
    switch(ev->type())
    {
      case QEvent::LayoutRequest:
      case QEvent::Show:
      case QEvent::Hide:
        updateGeometry();
        relayout();
        break;
      default:
        break;
    }
    return QWidget::eventFilter(obj, ev);
  }

  void resizeEvent(QResizeEvent*) override { relayout(); }

  //! A header band, as the panes' titles, with a line below
  void paintEvent(QPaintEvent*) override
  {
    QPainter p{this};
    const auto s = score::surfaces(QApplication::palette());
    p.fillRect(rect(), s.header);
    score::drawHairline(
        p, QPointF(0, height() - 1), QPointF(width(), height() - 1), s.divider);
  }

  void relayout()
  {
    const int w = width(), h = height(), m = 4, gap = 8;
    const auto place = [h](QWidget* c, int x, int cw) {
      const int ch = std::min(h, c->sizeHint().height());
      c->setGeometry(x, (h - ch) / 2, std::max(0, cw), ch);
    };

    int modes = 0;
    if(tabs && !tabs->isHidden())
      for(int i = 0; i < std::min(tabs->modeCount, tabs->count()); i++)
        modes += tabs->tabSizeHint(i).width();

    // The modes are never cut: in a row too narrow for them and the tools,
    // the tools step aside (each is also in the menus)
    int toolsLeft = w - m;
    if(right && !right->isHidden())
    {
      const int rw = right->sizeHint().width();
      if(m + modes + gap + rw + m <= w)
      {
        toolsLeft = w - m - rw;
        place(right, toolsLeft, rw);
      }
      else
      {
        right->setGeometry(w, 0, 0, 0);
      }
    }

    int leftStart = m;
    if(back && !back->isHidden())
    {
      const int bw = back->sizeHint().width();
      place(back, m, bw);
      leftStart += bw + 2;
    }

    int leftEnd = leftStart;
    const int leftHint = left && !left->isHidden() ? left->sizeHint().width() : 0;

    if(tabs && !tabs->isHidden())
    {
      // The modes centred in the row, unless what is on either side needs
      // the room: the views after them move the modes left, up to the
      // address, rather than being cut; the modes themselves are never cut
      const int hint = tabs->sizeHint().width();
      const int centred = w / 2 - modes / 2;
      int x = std::min(centred, toolsLeft - gap - hint);
      x = std::max(x, std::min(leftStart + leftHint + gap, centred));
      x = std::min(x, toolsLeft - gap - modes);
      x = std::max(x, m);
      place(tabs, x, std::min(hint, toolsLeft - gap - x));
      leftEnd = x - gap;
    }
    else
    {
      leftEnd = toolsLeft - gap;
    }

    if(left && !left->isHidden())
      place(left, leftStart, std::min(leftHint, leftEnd - leftStart));
  }
};

CentralViewStack::CentralViewStack(
    QWidget* mainView, const QString& title, QWidget* parent)
    : QWidget{parent}
    , m_mainView{mainView}
{
  setObjectName("CentralViewStack");
  setContentsMargins(0, 0, 0, 0);

  auto lay = new score::MarginLess<QVBoxLayout>{this};
  // The header right on the views, with its line between them
  lay->setSpacing(0);

  m_navBar = new NavigationBar;

  m_tabs = new ViewTabBar;
  m_tabs->setObjectName("CentralViewTabs");
  m_tabs->setDocumentMode(true);
  m_tabs->setDrawBase(false);
  m_tabs->setExpanding(false);
  m_tabs->setMovable(false);
  m_tabs->setUsesScrollButtons(true);
  m_tabs->setElideMode(Qt::ElideRight);
  m_tabs->setTabsClosable(true);
  m_tabs->setAutoHide(true);
  m_tabs->setFocusPolicy(Qt::TabFocus);
  m_tabs->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
  score::setSkinIconSize(m_tabs, 16);

  m_navBar->tabs = m_tabs;
  m_navBar->track(m_tabs);

  m_stack = new QStackedWidget;
  m_stack->setContentsMargins(0, 0, 0, 0);

  lay->addWidget(m_navBar);
  lay->addWidget(m_stack, 1);

  addView(mainView, title);
  // The document view cannot be closed from here
  m_tabs->setTabButton(0, QTabBar::RightSide, nullptr);
  m_tabs->setTabButton(0, QTabBar::LeftSide, nullptr);

  connect(m_tabs, &QTabBar::currentChanged, this, [this](int tab) {
    const int index = viewOf(tab);
    if(!ossia::valid_index(index, m_views))
      return;
    auto w = m_views[index];
    if(m_stack->currentWidget() != w)
      m_stack->setCurrentWidget(w);
    if(index == 0 && tab != m_mode)
    {
      m_mode = tab;
      m_tabs->mode = tab;
      mainViewModeRequested(tab);
    }
    currentViewChanged(w);
  });
  // The mode already chosen can be asked for again: what the main view shows
  // may be something within it
  connect(m_tabs, &QTabBar::tabBarClicked, this, [this](int tab) {
    if(m_modeCount > 0 && tab == m_mode && tab == m_tabs->currentIndex())
      mainViewModeRequested(tab);
  });
  connect(
      m_tabs, &QTabBar::tabCloseRequested, this,
      &CentralViewStack::on_tabCloseRequested);

  // Right-click on a tab: handled from the event directly, the tab bar
  // itself only reacts to the left button.
  m_tabs->installEventFilter(this);
}

CentralViewStack::~CentralViewStack()
{
  // The views die with the stack. Closing them first lets them tell whoever
  // opened them (a script editor resets its process's pointer from its
  // closeEvent), which plain deletion would skip; the deletion a close
  // schedules is dropped with the widget.
  const auto views = m_views;
  for(auto w : views)
    if(w != m_mainView)
      w->close();

  // Their destroyed() must not run the bookkeeping: the tab bar may already
  // be gone by then.
  for(auto w : m_views)
    disconnect(w, &QObject::destroyed, this, nullptr);
  m_views.clear();
}

bool CentralViewStack::eventFilter(QObject* obj, QEvent* ev)
{
  if(obj == m_tabs && ev->type() == QEvent::ContextMenu)
  {
    auto e = static_cast<QContextMenuEvent*>(ev);
    const int index = viewOf(m_tabs->tabAt(e->pos()));
    if(index > 0 && ossia::valid_index(index, m_views))
    {
      viewContextMenuRequested(m_views[index], e->globalPos());
      e->accept();
      return true;
    }
  }
  return QWidget::eventFilter(obj, ev);
}

QWidget* CentralViewStack::mainView() const noexcept
{
  return m_mainView;
}

void CentralViewStack::setNavigationWidget(QWidget* w)
{
  if(m_navigationWidget == w)
    return;
  delete m_navigationWidget;
  m_navigationWidget = w;
  m_navBar->left = w;
  m_navBar->track(w);
}

QWidget* CentralViewStack::navigationWidget() const noexcept
{
  return m_navigationWidget;
}

void CentralViewStack::setBackWidget(QWidget* w)
{
  if(m_backWidget == w)
    return;
  delete m_backWidget;
  m_backWidget = w;
  m_navBar->back = w;
  const bool shown = w && !w->isHidden();
  m_navBar->track(w);
  if(w)
    w->setVisible(shown);
}

QWidget* CentralViewStack::backWidget() const noexcept
{
  return m_backWidget;
}

void CentralViewStack::setToolsWidget(QWidget* w)
{
  if(m_toolsWidget == w)
    return;
  delete m_toolsWidget;
  m_toolsWidget = w;
  m_navBar->right = w;
  m_navBar->track(w);
}

QWidget* CentralViewStack::toolsWidget() const noexcept
{
  return m_toolsWidget;
}

void CentralViewStack::setMainViewModes(const QStringList& names, const QStringList& help)
{
  if(names.isEmpty() || !m_mainView || indexOf(m_mainView) != 0)
    return;

  const bool mainShown = m_stack->currentWidget() == m_mainView;
  QSignalBlocker block{m_tabs};
  for(int i = 0; i < m_modeCount; i++)
    m_tabs->removeTab(0);

  m_modeCount = names.size();
  // A single mode is shown too: it says what the main view shows
  m_tabs->setAutoHide(false);
  m_mode = std::clamp(m_mode, 0, m_modeCount - 1);
  m_tabs->modeCount = m_modeCount;
  m_tabs->mode = m_mode;
  for(int i = 0; i < m_modeCount; i++)
  {
    m_tabs->insertTab(i, names[i]);
    const QString& h = i < help.size() ? help[i] : names[i];
    m_tabs->setTabToolTip(i, h.section(QChar('\n'), 0, 0));
    m_tabs->setTabWhatsThis(i, h);
    m_tabs->setTabButton(i, QTabBar::RightSide, nullptr);
    m_tabs->setTabButton(i, QTabBar::LeftSide, nullptr);
  }
  m_tabs->setCurrentIndex(mainShown ? m_mode : tabOf(indexOf(m_stack->currentWidget())));
  m_tabs->update();
}

void CentralViewStack::setMainViewMode(int mode)
{
  if(mode < 0 || mode >= m_modeCount)
    return;

  m_mode = mode;
  m_tabs->mode = mode;
  if(m_stack->currentWidget() == m_mainView && m_tabs->currentIndex() != mode)
  {
    QSignalBlocker block{m_tabs};
    m_tabs->setCurrentIndex(mode);
  }
  m_tabs->update();
}

int CentralViewStack::mainViewMode() const noexcept
{
  return m_mode;
}

int CentralViewStack::indexOf(QWidget* w) const noexcept
{
  auto it = std::find(m_views.begin(), m_views.end(), w);
  return it == m_views.end() ? -1 : int(std::distance(m_views.begin(), it));
}

// Once the document's view is released (no modes left), the entries and the
// views are the same list.
int CentralViewStack::tabOf(int view) const noexcept
{
  if(view < 0 || m_modeCount == 0)
    return view;
  return view == 0 ? m_mode : view + m_modeCount - 1;
}

int CentralViewStack::viewOf(int tab) const noexcept
{
  if(tab < 0 || m_modeCount == 0)
    return tab;
  return tab < m_modeCount ? 0 : tab - m_modeCount + 1;
}

bool CentralViewStack::hasView(QWidget* w) const noexcept
{
  return indexOf(w) != -1;
}

QWidget* CentralViewStack::currentView() const noexcept
{
  return m_stack->currentWidget();
}

QWidget* CentralViewStack::viewContaining(QWidget* w) const noexcept
{
  for(; w; w = w->parentWidget())
  {
    if(hasView(w))
      return w;
    if(w == this)
      return nullptr;
  }
  return nullptr;
}

void CentralViewStack::addView(QWidget* w, const QString& title, const QIcon& icon)
{
  if(!w || hasView(w))
    return;

  m_views.push_back(w);
  m_stack->addWidget(w);
  m_tabs->addTab(icon, title);
  m_tabs->setTabToolTip(m_tabs->count() - 1, title);

  // A view that gets deleted (WA_DeleteOnClose, process removed...) leaves
  // the stack by itself. Only the pointer value is used past this point: the
  // widget part of the object is already gone when destroyed() is emitted.
  connect(w, &QObject::destroyed, this, [this, w] { forgetView(w); });
}

void CentralViewStack::forgetView(QWidget* w)
{
  const int index = indexOf(w);
  if(index == -1)
    return;
  if(w == m_mainView)
    return;

  const int tab = tabOf(index);
  m_views.erase(m_views.begin() + index);

  // Not a word to the stack now: w may be a widget in the middle of its
  // destruction, still the stack's current widget until its parent hears of
  // it, and switching would have the stacked layout hide() it. The tab bar
  // picks its new current tab silently; the stack follows once the event
  // loop has let the widget go.
  {
    QSignalBlocker block{m_tabs};
    m_tabs->removeTab(tab);
    // Back to the document's view: in the mode it was left in
    if(viewOf(m_tabs->currentIndex()) == 0)
      m_tabs->setCurrentIndex(m_mode);
  }
  QTimer::singleShot(0, this, [this] { syncWithTabs(); });
}

void CentralViewStack::syncWithTabs()
{
  const int index = viewOf(m_tabs->currentIndex());
  if(!ossia::valid_index(index, m_views))
    return;
  auto w = m_views[index];
  if(m_stack->currentWidget() != w)
    m_stack->setCurrentWidget(w);
  m_tabs->update();
  currentViewChanged(w);
}

void CentralViewStack::removeView(QWidget* w)
{
  if(indexOf(w) == -1 || w == m_mainView)
    return;

  disconnect(w, &QObject::destroyed, this, nullptr);
  if(m_stack->indexOf(w) != -1)
    m_stack->removeWidget(w);
  w->hide();
  w->setParent(nullptr);

  forgetView(w);
}

void CentralViewStack::showView(QWidget* w)
{
  const int index = indexOf(w);
  if(index == -1)
    return;

  m_stack->setCurrentWidget(w);
  const int tab = tabOf(index);
  if(m_tabs->currentIndex() != tab)
    m_tabs->setCurrentIndex(tab);
  else
    currentViewChanged(w);
}

void CentralViewStack::setViewTitle(QWidget* w, const QString& title)
{
  const int index = indexOf(w);
  // The document's view is named by its modes once it has some
  if(index == -1 || (index == 0 && m_modeCount > 1))
    return;
  m_tabs->setTabText(tabOf(index), title);
  m_tabs->setTabToolTip(tabOf(index), title);
}

void CentralViewStack::on_tabCloseRequested(int tab)
{
  const int index = viewOf(tab);
  if(index <= 0 || !ossia::valid_index(index, m_views))
    return;

  QPointer<QWidget> w = m_views[index];

  // Closing lets the view veto and clean up after itself; a view with
  // WA_DeleteOnClose gets deleted and removeView runs from destroyed().
  if(w->close() && w)
    removeView(w);
}

void CentralViewStack::releaseMainView()
{
  if(!m_mainView)
    return;

  auto w = m_mainView;
  m_mainView = nullptr;
  disconnect(w, &QObject::destroyed, this, nullptr);

  const int index = indexOf(w);
  if(index != -1)
  {
    m_views.erase(m_views.begin() + index);
    QSignalBlocker block{m_tabs};
    for(int i = 0; i < m_modeCount; i++)
      m_tabs->removeTab(0);
    m_modeCount = 0;
    m_tabs->modeCount = 0;
  }
  if(m_stack->indexOf(w) != -1)
    m_stack->removeWidget(w);
  w->hide();
  w->setParent(nullptr);
}
}
