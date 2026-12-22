// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com

#include <score/actions/Menu.hpp>
#include <score/application/ApplicationComponents.hpp>
#include <score/model/Skin.hpp>
#include <score/plugins/StringFactoryKey.hpp>
#include <score/plugins/application/GUIApplicationPlugin.hpp>
#include <score/plugins/documentdelegate/DocumentDelegateFactory.hpp>
#include <score/widgets/MarginLess.hpp>

#include <core/document/Document.hpp>
#include <core/presenter/DocumentManager.hpp>
#include <core/presenter/Presenter.hpp>
#include <core/settings/Settings.hpp>
#include <core/settings/SettingsView.hpp>
#include <core/view/FixedTabWidget.hpp>
#include <core/view/QRecentFilesMenu.h>
#include <core/view/HeaderBar.hpp>
#include <core/view/Window.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QApplication>
#include <QMenuBar>
#include <QObject>
#include <QPainter>
#include <QStyle>
#include <QToolBar>
#include <QToolButton>
#include <qnamespace.h>

#include <wobjectimpl.h>

#include <unordered_map>
#include <vector>
W_OBJECT_IMPL(score::Presenter)
namespace score
{
namespace
{
//! Keeps a toolbar wide enough for all of its buttons, whatever it holds:
//! QToolBarLayout sends to its >> menu what does not fit at the items'
//! minimum widths, and shares the rest between their minimum and preferred
//! widths. So the sum of the minimum widths: the tempo slider can still give.
struct KeepWholeToolbar final : QObject
{
  explicit KeepWholeToolbar(QToolBar* tb)
      : QObject{tb}
  {
  }

  static int minimumWidth(const QToolBar& tb) noexcept
  {
    const auto* lay = tb.layout();
    const auto m = lay->contentsMargins();
    int w = m.left() + m.right();
    int n = 0;
    for(QAction* act : tb.actions())
    {
      if(!act->isVisible())
        continue;
      if(auto widget = tb.widgetForAction(act))
      {
        const int min = widget->minimumWidth() > 0 ? widget->minimumWidth()
                                                   : widget->minimumSizeHint().width();
        w += std::max(min, 0);
        n++;
      }
    }
    return w + std::max(0, n - 1) * lay->spacing();
  }

  bool eventFilter(QObject* obj, QEvent* ev) override
  {
    if(ev->type() == QEvent::LayoutRequest || ev->type() == QEvent::Show)
    {
      auto tb = static_cast<QToolBar*>(obj);
      if(const int w = minimumWidth(*tb); w != tb->minimumWidth())
        tb->setMinimumWidth(w);
    }
    return false;
  }
};
}

static auto get_menubar(View* view)
{
#ifdef __APPLE__
  return view ? new QMenuBar : (QMenuBar*)nullptr;
#else
  return view ? view->applicationMenuBar() : (QMenuBar*)nullptr;
#endif
}
Presenter::Presenter(
    const score::ApplicationSettings& app, score::Settings& set,
    score::ProjectSettings& pset, View* view, QObject* arg_parent)
    : QObject{arg_parent}
    , m_view{view}
    , m_settings{set}
    , m_projectSettings{pset}
    , m_docManager{view, this}
    , m_components{}
    , m_components_readonly{m_components}
    , m_menubar{get_menubar(view)}
    , m_context{app,       m_components_readonly, m_docManager, m_menus, m_toolbars,
                m_actions, m_settings.settings(), m_view}
{
  m_docManager.init(m_context); // It is necessary to break
  // this dependency cycle.

  connect(
      &m_context.docManager, &DocumentManager::documentChanged, &m_actions,
      &ActionManager::reset);

  if(m_view)
    m_view->setPresenter(this);
}

Presenter::~Presenter()
{
  // An exit that skipped exit() (Qt.exit(), a test deleting the presenter)
  // gets here with documents open. As QObject children they would otherwise
  // be deleted after m_components (plug-ins, audio engine) and use them freed.
  m_docManager.closeRemainingDocuments(&m_context);
}

bool Presenter::exit()
{
  // Closing documents pumps the event loop (execution stop, deferred
  // deletions); a second exit request arriving meanwhile — e.g. the OSC
  // /exit callback firing again, or a queued quit timer — would re-enter
  // closeAllDocuments and tear down half-destroyed documents.
  // Already tearing down: report that closing may proceed, without re-entering
  // closeAllDocuments. Returning false here vetoes the shutdown -- View::closeEvent
  // calls ev->ignore() on false, and QCoreApplication::quit() closes the top-level
  // windows, so the latch that exists to prevent re-entrancy would cancel the very
  // quit that forceExit() had just scheduled.
  if(m_exiting)
    return true;
  m_exiting = true;
  const bool closed = m_docManager.closeAllDocuments(m_context);
  if(!closed)
    m_exiting = false; // the user cancelled a save prompt; the session continues
  return closed;
}

View* Presenter::view() const
{
  return m_view;
}

void Presenter::setupGUI()
{
  // TODO remove current menus / toolbars.

  // 1. Show the menus
  // If the menu has no parent menu, we add it to the main menu bar.
  {
    std::vector<Menu> menus;
    menus.reserve(m_menus.get().size());
    for(auto& elt : m_menus.get())
    {
      if(elt.second.toplevel())
        menus.push_back(elt.second);
    }
    std::sort(menus.begin(), menus.end(), [](auto& lhs, auto& rhs) {
      return lhs.column() < rhs.column();
    });

    if(view())
    {
      for(Menu& menu : menus)
      {
        if(auto header = view()->headerBar; header && header->menuBar())
          header->addMenu(*menu.menu(), menu.key() == Menus::About());
        else
          view()->applicationMenuBar()->addMenu(menu.menu());
      }
    }
  }

  // 2. Show the toolbars
  // Put them in a matrix corresponding to their organization
  {
    ossia::hash_map<Qt::ToolBarArea, std::vector<Toolbar>> toolbars;

    for(auto& tb : m_toolbars.get())
    {
      toolbars[(Qt::ToolBarArea)tb.second.row()].push_back(tb.second);
    }

    if(!view())
      return;

    for(auto& tb : toolbars)
    {
      ossia::sort(
          tb.second, [](auto& lhs, auto& rhs) { return lhs.column() < rhs.column(); });
    }

    {
      for(const Toolbar& tb : toolbars[Qt::TopToolBarArea])
      {
        view()->addTopToolbar(tb.toolbar());
      }
    }

    // The documents show the actions of the document toolbars; their
    // shortcuts work in the whole window, whichever view is shown
    for(const Toolbar& tb : toolbars[Qt::NoToolBarArea])
      if(auto bar = tb.toolbar())
        view()->addActions(bar->actions());

    {
      auto bw = view()->transportBar;
      auto bl = (QGridLayout*)bw->layout();
      // The gaps are those put below, not the grid's
      bl->setHorizontalSpacing(0);
      auto engine = new QToolBar{tr("Engine")};
      engine->setObjectName("EngineToolbar");
      engine->setFloatable(false);
      engine->setMovable(false);
      score::setSkinIconSize(engine, 24);
      {
        QPalette pal;
        pal.setColor(QPalette::Window, Qt::transparent);
        engine->setPalette(pal);
      }

      // Playing and recording flush left, the volume, the engine and the
      // bottom panel's buttons at the right end. Each toolbar keeps the width
      // of all its buttons: a squeezed QToolBar hides the last ones behind a
      // >> button.
      const auto& bars = toolbars[Qt::BottomToolBarArea];
      const auto setup = [](QToolBar* tb) {
        score::setSkinIconSize(tb, 24);
        tb->setFloatable(false);
        tb->setMovable(false);
        QPalette pal;
        pal.setColor(QPalette::Window, Qt::transparent);
        tb->setPalette(pal);
        tb->installEventFilter(new KeepWholeToolbar{tb});
        // No margins of its own: next to each other, toolbars read as one, with
        // the gaps below between them
        score::onSkinChange(tb, [tb] { tb->layout()->setContentsMargins(0, 0, 0, 0); });
      };
      const auto stretch = [bl](int col) {
        auto dummy = new QWidget;
        dummy->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
        bl->addWidget(dummy, 0, col, 1, 1);
        bl->setColumnStretch(col, 1);
      };
      // As wide as the space between two buttons of a toolbar
      const auto gap = [bl](int col) {
        auto sp = new QWidget;
        score::onSkinChange(sp, [sp] {
          const int w = sp->style()->pixelMetric(QStyle::PM_ToolBarItemSpacing);
          sp->setFixedSize(std::max(w, 1), 1);
        });
        bl->addWidget(sp, 0, col, Qt::AlignCenter);
      };

      int i = 0;
      for(std::size_t k = 0; k < bars.size(); k++)
      {
        const Toolbar& tb = bars[k];
        // The engine button goes at the far right of the transport strip;
        // the toolbar keeps its other actions
        if(tb.key() == StringKey<score::Toolbar>("Audio"))
        {
          for(QAction* act : tb.toolbar()->actions())
          {
            if(act->objectName() == QStringLiteral("AudioEngine"))
            {
              tb.toolbar()->removeAction(act);
              engine->addAction(act);
              // Its menu opens on a click: the button has nothing else to do
              // (and on a right-click, as the other buttons' menus)
              if(act->menu())
                if(auto btn = qobject_cast<QToolButton*>(engine->widgetForAction(act)))
                {
                  btn->setPopupMode(QToolButton::InstantPopup);
                  btn->setContextMenuPolicy(Qt::CustomContextMenu);
                  QObject::connect(
                      btn, &QWidget::customContextMenuRequested, btn,
                      &QToolButton::showMenu);
                }
              break;
            }
          }
        }
        // The last one (the volume) goes to the right end
        if(k + 1 == bars.size() && k > 0)
          stretch(i++);
        else if(k > 0)
          gap(i++);
        setup(tb.toolbar());
        bl->addWidget(tb.toolbar(), 0, i++, Qt::AlignCenter);
      }
      gap(i++);
      setup(engine);
      bl->addWidget(engine, 0, i++, Qt::AlignRight);
      // The bottom panel's buttons (the audio mixer), above which it opens
      auto bottom = view()->bottomTabs->detachButtons(Qt::BottomEdge);
      setup(bottom);
      bl->addWidget(bottom, 0, i, Qt::AlignRight);
    }
  }
}

void Presenter::optimize()
{
  score::optimize_hash_map(m_components.commands);

  score::optimize_hash_map(m_components.factories);
  for(auto& fact : m_components.factories)
  {
    fact.second->optimize();
  }

  score::optimize_hash_map(m_menus.get());
  score::optimize_hash_map(m_actions.get());
  score::optimize_hash_map(m_toolbars.get());
}
}
