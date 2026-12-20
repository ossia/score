// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "HelperPanelDelegate.hpp"

#include <score/actions/Menu.hpp>
#include <score/application/ApplicationContext.hpp>
#include <score/model/Skin.hpp>
#include <score/plugins/application/GUIApplicationPlugin.hpp>
#include <score/plugins/documentdelegate/DocumentDelegateView.hpp>
#include <score/plugins/panel/PanelDelegate.hpp>
#include <score/widgets/CursorTheme.hpp>
#include <score/widgets/MarginLess.hpp>
#include <score/widgets/SingleLineEditorKeys.hpp>

#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>
#include <core/document/DocumentView.hpp>
#include <core/presenter/Presenter.hpp>
#include <core/view/FixedTabWidget.hpp>
#include <core/view/Window.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QApplication>
#include <QCloseEvent>
#include <QCursor>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QSplitter>
#include <QStyleOptionTitleBar>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>
#include <qcoreevent.h>
#include <qnamespace.h>

#include <wobjectimpl.h>

#include <set>
W_OBJECT_IMPL(score::View)
namespace score
{
View::~View() { }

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
    // The transport strip. Painted rather than left transparent, so that it
    // follows the skin instead of showing whatever is behind the splitter.
    QPainter p{this};
    p.fillRect(rect(), score::Skin::instance().Background2.main.brush);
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
  }

  void setText(const QString& txt)
  {
    m_text = txt.toUpper();
    update();
  }

  QSize sizeHint() const override
  {
    return {100, QFontMetrics{m_font}.height() + 4};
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
    painter.setFont(m_font);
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

  topleftToolbar = new QWidget;
  topleftToolbar->setLayout(new score::MarginLess<QHBoxLayout>);

  {
    auto leftLabel = new TitleBar;
    leftTabs = new FixedTabWidget;
    // It does not fold away: a tab is always shown, and its button checked
    leftTabs->setFoldable(false);
    connect(leftTabs, &FixedTabWidget::actionTriggered, this, [=](QAction* act, bool b) {
      leftLabel->setText(act->iconText());
    });
    ((QVBoxLayout*)leftTabs->layout())->insertWidget(0, topleftToolbar);
    ((QVBoxLayout*)leftTabs->layout())->insertWidget(1, leftLabel);
    // Breathing room on the window's edge, like the right pane's panels have
    leftTabs->layout()->setContentsMargins(10, 10, 10, 10);
    leftTabs->layout()->setSpacing(6);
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
    centralTabs = new QTabWidget;
    centralTabs->setContentsMargins(0, 0, 0, 0);
    centralTabs->setMovable(false);

    centralTabs->setObjectName("Documents");
    centralTabs->setContentsMargins(0, 0, 0, 0);
    centralTabs->tabBar()->setDocumentMode(true);
    centralTabs->tabBar()->setDrawBase(false);
    centralTabs->tabBar()->setAutoHide(true);
    // centralTabs->setSizePolicy(QSizePolicy::Minimum,QSizePolicy::Minimum);
    rs->addWidget(centralTabs);

    transportBar = new BottomToolbarWidget;
    new score::MarginLess<QGridLayout>{transportBar};
    QPalette pal;
    pal.setColor(QPalette::Window, Qt::blue);
    transportBar->setPalette(pal);
    score::onSkinChange(transportBar, [tb = transportBar] {
      tb->setFixedHeight(score::scaledPixels(35));
    });
    rs->addWidget(transportBar);

    bottomTabs = new FixedTabWidget;
    bottomTabs->brush = qApp->palette().brush(QPalette::Window);
    bottomTabs->setContentsMargins(0, 0, 0, 0);
    bottomTabs->setMaximumHeight(300);

    rs->addWidget(bottomTabs);
    rs->setCollapsible(0, false);
    rs->setCollapsible(1, false);
    rs->setCollapsible(2, true);
    QList<int> sz = rs->sizes();
    sz[2] = 0;
    rs->setSizes(sz);
    connect(
        bottomTabs, &FixedTabWidget::actionTriggered, this, [rs](QAction* act, bool ok) {
      if(ok)
      {
        QList<int> sz = rs->sizes();
        if(sz[2] <= 1)
        {
          sz[2] = 200;
          rs->setSizes(sz);
        }
      }
      else
      {
        QList<int> sz = rs->sizes();
        sz[2] = 0;
        rs->setSizes(sz);
      }
    });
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
  }
  totalWidg->addWidget(rightTabs);
  // Unchecking the shown tab folds the pane away, like the bottom one
  connect(
      rightTabs, &FixedTabWidget::actionTriggered, this, [totalWidg](QAction*, bool ok) {
    QList<int> sz = totalWidg->sizes();
    if(sz.size() < 3)
      return;
    if(ok)
    {
      if(sz[2] <= 1)
      {
        sz[2] = 200;
        totalWidg->setSizes(sz);
      }
    }
    else
    {
      sz[2] = 0;
      totalWidg->setSizes(sz);
    }
  });

  setCentralWidget(totalWidg);
  connect(centralTabs, &QTabWidget::currentChanged, this, [&](int index) {
    static QMetaObject::Connection saved_connection;
    QObject::disconnect(saved_connection);

    setCursor(score::Skin::instance().CursorPointer);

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
  centralTabs->addTab(widg, doc->document().metadata().fileName());
  centralTabs->setCurrentIndex(centralTabs->count() - 1);
  centralTabs->setTabsClosable(true);
  sizeChanged(size());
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
      setupPanel(&hd);
    }
  }
  using namespace std;
  auto w = v->widget();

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
  auto splitter = (RectSplitter*)centralWidget();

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

void View::addTopToolbar(QToolBar* b)
{
  b->setFloatable(false);
  b->setMovable(false);
  topleftToolbar->layout()->addWidget(b);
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
      return;
    }
  }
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
  for(int i = 0; i < centralTabs->count(); i++)
  {
    if(d->widget() == centralTabs->widget(i))
    {
      QString n = newName;
      while(n.contains("/"))
      {
        n.remove(0, n.indexOf("/") + 1);
      }
      n.truncate(n.lastIndexOf("."));
      centralTabs->setTabText(i, n);
      setTitle(*this, &d->document(), false);
      return;
    }
  }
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

  QMainWindow::changeEvent(ev);
}

void View::resizeEvent(QResizeEvent* e)
{
  QMainWindow::resizeEvent(e);
  sizeChanged(e->size());
}

bool score::View::event(QEvent* event)
{
  auto display = [this](QString tip) {
    if(!m_status)
      return;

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
