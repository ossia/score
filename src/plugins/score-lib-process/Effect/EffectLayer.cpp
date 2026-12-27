#include "EffectLayer.hpp"

#include <Process/ApplicationPlugin.hpp>
#include <Process/Commands/LoadPreset.hpp>
#include <Process/Commands/LoadPresetCommandFactory.hpp>
#include <Process/Dataflow/CableCopy.hpp>
#include <Process/Focus/FocusDispatcher.hpp>
#include <Process/Process.hpp>
#include <Process/ProcessFactory.hpp>
#include <Process/ProcessHost.hpp>
#include <Process/ProcessList.hpp>
#include <Process/ProcessMimeSerialization.hpp>
#include <Process/PresetTree.hpp>
#include <Process/Script/EditorOverlay.hpp>
#include <Process/Style/Pixmaps.hpp>
#include <Process/UIPlacement.hpp>

#include <score/selection/SelectionDispatcher.hpp>
#include <score/actions/ActionManager.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/graphics/GraphicWidgets.hpp>
#include <score/model/EntitySerialization.hpp>
#include <score/model/Skin.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <score/plugins/documentdelegate/DocumentDelegateView.hpp>
#include <score/plugins/panel/PanelDelegate.hpp>
#include <score/selection/SelectionStack.hpp>
#include <score/widgets/AppliedOnSave.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/SetIcons.hpp>

#include <core/document/Document.hpp>
#include <core/document/DocumentView.hpp>
#include <core/presenter/DocumentManager.hpp>
#include <core/view/CentralViewStack.hpp>
#include <core/view/FixedTabWidget.hpp>
#include <core/view/Window.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/hash_map.hpp>
#include <ossia/detail/thread.hpp>

#include <QActionGroup>
#include <QDialogButtonBox>
#include <QMenu>
#include <QPointer>
#include <QShortcut>
#include <QToolButton>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Process::EffectLayerPresenter)
namespace Process
{

EffectLayerView::EffectLayerView(QGraphicsItem* parent)
    : Process::LayerView{parent}
{
}

EffectLayerView::~EffectLayerView() { }

void EffectLayerView::setWidth(qreal val, qreal defaultWidth)
{
  m_defaultWidth = defaultWidth;
  LayerView::setWidth(val);
}

void EffectLayerView::paint_impl(QPainter*) const { }

EffectLayerPresenter::EffectLayerPresenter(
    const ProcessModel& model, Process::EffectLayerView* view, const Context& ctx,
    QObject* parent)
    : LayerPresenter{model, view, ctx, parent}
    , m_view{view}
{
  putToFront();
}

EffectLayerPresenter::~EffectLayerPresenter() { }

void EffectLayerPresenter::setWidth(qreal val, qreal defaultWidth)
{
  m_view->setWidth(val, defaultWidth);
}

void EffectLayerPresenter::setHeight(qreal val)
{
  m_view->setHeight(val);
}

void EffectLayerPresenter::putToFront()
{
  m_view->setVisible(true);
}

void EffectLayerPresenter::putBehind()
{
  m_view->setVisible(false);
}

void EffectLayerPresenter::on_zoomRatioChanged(ZoomRatio) { }

void EffectLayerPresenter::parentGeometryChanged() { }

void EffectLayerPresenter::fillContextMenu(
    QMenu& menu, QPoint pos, QPointF scenepos, const LayerContextMenuManager& mgr)
{
}

namespace
{
//! An icon of a header, in the colours of the skin
template <typename Button>
void setHeaderIcon(Button& btn, QPixmap Pixmaps::*pressed, QPixmap Pixmaps::*released)
{
  const auto load = [&btn, pressed, released] {
    const auto& pixmaps = Pixmaps::instance();
    btn.setPixmaps(pixmaps.*pressed, pixmaps.*released);
  };
  load();
  QObject::connect(&score::Skin::instance(), &score::Skin::changed, &btn, load);
}
}

score::QGraphicsPixmapToggle* makeFoldButton(QGraphicsItem* root)
{
  auto btn = new score::QGraphicsPixmapToggle{{}, {}, root};
  setHeaderIcon(*btn, &Pixmaps::unroll_small, &Pixmaps::roll_small);
  return btn;
}

QGraphicsItem* makeScriptButton(
    ProcessModel& effect, const score::DocumentContext& context, QObject* self,
    QGraphicsItem* root)
{
  auto& pixmaps = Process::Pixmaps::instance();
  auto& facts = context.app.interfaces<Process::LayerFactoryList>();
  auto fact = facts.findDefaultFactory(effect);
  if(effect.flags() & Process::ProcessFlags::ScriptEditingSupported)
  {
    auto ui_btn = new score::QGraphicsPixmapToggle{
        pixmaps.show_script_on, pixmaps.show_script_off, root};
    ui_btn->setToolTip(
        QObject::tr("Show/hide UI\nShow the process's script editor for JS, shaders, etc."));
    QObject::connect(
        ui_btn, &score::QGraphicsPixmapToggle::toggled, self,
        [=, &effect, &context](bool b) {
      // The button takes the click the process would have been selected by
      score::SelectionDispatcher{context.selectionStack}.select(effect);
      Process::setupScriptUI(effect, *fact, context, b);
    });

    if(effect.scriptUI)
      ui_btn->setState(true);
    QObject::connect(
        &effect, &Process::ProcessModel::scriptUIVisible, ui_btn,
        [=](bool v) { ui_btn->setState(v); });
    QObject::connect(
        ui_btn, &score::QGraphicsPixmapToggle::contextMenuRequested, self,
        [&effect, &context](QPoint pos) {
      QMenu menu;
      fillPlacementMenu(menu, effect, context, ProcessUIKind::ScriptEditor);
      menu.exec(pos);
    });
    return ui_btn;
  }
  return nullptr;
}

namespace
{
score::View* mainView() noexcept
{
  return qobject_cast<score::View*>(score::GUIAppContext().mainWindow);
}

score::CentralViewStack* centralViews(const score::DocumentContext& ctx) noexcept
{
  if(auto v = ctx.document.view())
    return &v->centralViews();
  return nullptr;
}

void showAsWindow(QWidget* win)
{
#if defined(__EMSCRIPTEN__)
  // Qt for wasm reports ShowIsFullScreen unconditionally, and QWidget::show()
  // acts on it exactly as QWindow::show() does: the window covers the page and
  // loses the frame Qt draws for it, leaving no way to close or move it.
  // Also, without an OS window manager the window would otherwise open
  // behind / unfocused: the first click on "Compile" would only activate it.
  win->setWindowFlag(Qt::WindowStaysOnTopHint, true);
  win->showNormal();
#else
  win->show();
#endif
  win->raise();
  win->activateWindow();
}

QString kindName(ProcessUIKind kind)
{
  return kind == ProcessUIKind::ScriptEditor ? QObject::tr("code") : QObject::tr("UI");
}

// "My script (code)", "My script (UI)": a process can have both open
QString processTitle(const Process::ProcessModel& proc, ProcessUIKind kind)
{
  auto n = proc.prettyName();
  if(n.isEmpty())
    n = proc.metadata().getLabel();
  return QStringLiteral("%1 (%2)").arg(n, kindName(kind));
}

/**
 * Bookkeeping attached to a process UI widget: where it is and the
 * connections that placement made, undone when it moves.
 * Deleted with the widget.
 */
class PlacedUI final : public QObject
{
public:
  PlacedUI(QWidget* win, UIPlacement p, ProcessUIKind k)
      : QObject{win}
      , placement{p}
      , kind{k}
  {
    setObjectName(QStringLiteral("PlacedUI"));
  }

  ~PlacedUI()
  {
    for(auto& c : connections)
      QObject::disconnect(c);
    for(auto& shortcut : shortcuts)
      delete shortcut.data();
  }

  UIPlacement placement;
  ProcessUIKind kind;
  //! The widget put in the central stack: an overlay host, or the UI itself
  QPointer<QWidget> host;
  std::vector<QMetaObject::Connection> connections;
  //! Save, Undo and Redo from a separate window. Docked, the main window's apply.
  std::vector<QPointer<QShortcut>> shortcuts;
};

PlacedUI* placedState(QWidget* win)
{
  if(!win)
    return nullptr;
  for(auto child : win->children())
    if(auto state = dynamic_cast<PlacedUI*>(child))
      return state;
  return nullptr;
}

//! The placement asked for this process, or the user's default
UIPlacement placementFor(const Process::ProcessModel& proc, ProcessUIKind kind)
{
  switch(kind)
  {
    case ProcessUIKind::ScriptEditor:
      return UIPlacementSettings::fromString(
          proc.scriptEditorPlacement(), UIPlacementSettings::scriptEditorPlacement());
    case ProcessUIKind::ExternalUI: {
      // Only UIs made of plain widgets / Qt Quick can live inside the main
      // window; plug-ins owning a native window keep opening separately.
      if(!(proc.flags() & Process::ProcessFlags::ExternalUIEmbeddable))
        return UIPlacement::Window;
      return UIPlacementSettings::fromString(
          proc.processUIPlacement(), UIPlacementSettings::processUIPlacement());
    }
  }
  return UIPlacement::Window;
}

void showPlacementMenu(
    Process::ProcessModel& proc, const score::DocumentContext& ctx, ProcessUIKind kind,
    QPoint globalPos)
{
  QMenu menu;
  fillPlacementMenu(menu, proc, ctx, kind);
  menu.exec(globalPos);
}

//! A menu button in the editor's own button row, so that it can be moved
//! from wherever it is, including from a separate window.
void addPlacementButton(
    QWidget* win, Process::ProcessModel& proc, const score::DocumentContext& ctx,
    ProcessUIKind kind)
{
  auto bbox = win->findChild<QDialogButtonBox*>();
  if(!bbox)
    return;
  if(bbox->findChild<QToolButton*>(QStringLiteral("PlacementButton")))
    return;

  auto btn = new QToolButton{bbox};
  btn->setObjectName(QStringLiteral("PlacementButton"));
  btn->setAutoRaise(true);
  btn->setPopupMode(QToolButton::InstantPopup);
  btn->setIcon(makeIcons(
      QStringLiteral(":/icons/undock_on.png"), QStringLiteral(":/icons/undock_off.png"),
      QStringLiteral(":/icons/undock_off.png")));
  btn->setToolTip(QObject::tr("Where this editor opens"));
  score::setHelp(
      btn, QObject::tr(
               "Open the editor in a separate window, in the side panel or in "
               "the central view. Remembered for this process, and becomes "
               "the default for the others."));

  auto menu = new QMenu{btn};
  QObject::connect(menu, &QMenu::aboutToShow, btn, [menu, &proc, &ctx, kind] {
    // Rebuilt on every opening; the action groups are not among what
    // clear() deletes.
    qDeleteAll(menu->findChildren<QActionGroup*>(QString{}, Qt::FindDirectChildrenOnly));
    menu->clear();
    fillPlacementMenu(*menu, proc, ctx, kind);
  });
  btn->setMenu(menu);
  bbox->addButton(btn, QDialogButtonBox::HelpRole);
}

//! The document's background when it shows one (a Background device, a
//! watched texture port)
QWidget* backgroundPreview(const score::DocumentContext& ctx)
{
  if(auto docView = ctx.document.view())
  {
    auto& delegate = docView->viewDelegate();
    if(delegate.activeBackgroundRenderer())
      return new DocumentBackgroundPreview{delegate};
  }
  return nullptr;
}

//! What a central code editor is drawn over: the document's background, when
//! asked for and when the document shows one
QWidget* makePreview(const score::DocumentContext& ctx)
{
  switch(UIPlacementSettings::scriptEditorPreview())
  {
    case PreviewSource::Background:
      return backgroundPreview(ctx);
    case PreviewSource::None:
      return nullptr;
  }
  return nullptr;
}

QAction* applicationAction(const score::DocumentContext& ctx, const char* key)
{
  auto& actions = ctx.app.actions.get();
  const auto it = actions.find(StringKey<score::Action>{key});
  return it != actions.end() ? it->second.action() : nullptr;
}

/**
 * The transport's Play and the main window's Save, Undo and Redo, from the UI of a
 * process.
 *
 * A key typed in a text field goes to the field: it takes it before shortcuts
 * are looked at.
 */
void addApplicationShortcuts(
    QWidget* win, PlacedUI& state, const score::DocumentContext& ctx)
{
  // Bound to the widgets it is added to: only the central view has it.
  if(auto* const play = applicationAction(ctx, "Play"))
    win->addAction(play);

  // The main window's do not reach the other windows. Theirs are for the document
  // the process is in, which may not be the current one.
  if(state.placement != UIPlacement::Window)
    return;
  const auto add = [&](const char* key, auto&& activated) {
    auto* const action = applicationAction(ctx, key);
    if(!action)
      return;
    auto shortcut = new QShortcut{win};
    shortcut->setObjectName(QLatin1String{key});
    shortcut->setKeys(action->shortcuts());
    QObject::connect(action, &QAction::changed, shortcut, [action, shortcut] {
      if(shortcut->keys() != action->shortcuts())
        shortcut->setKeys(action->shortcuts());
    });
    QObject::connect(
        shortcut, &QShortcut::activated, win, std::forward<decltype(activated)>(activated));
    state.shortcuts.emplace_back(shortcut);
  };
  add("Save", [&ctx, win] {
    score::AppliedOnSave::applyFrom(win, ctx.document);
    ctx.app.docManager.saveDocument(ctx.document);
  });
  // Later: this can remove the process, and its window with it
  const auto later = [](score::Document& document, void (score::CommandStack::*edit)()) {
    QMetaObject::invokeMethod(
        &document, [&document, edit] { (document.commandStack().*edit)(); },
        Qt::QueuedConnection);
  };
  add("Undo", [&ctx, later] { later(ctx.document, &score::CommandStack::undo); });
  add("Redo", [&ctx, later] { later(ctx.document, &score::CommandStack::redo); });
}

/**
 * Puts a UI created for a process (script editor, custom UI) where the
 * user wants it. The widget is expected to delete itself on close
 * (Qt::WA_DeleteOnClose): the panels it gets docked into watch for that.
 */
void placeProcessUI(
    QWidget* win, Process::ProcessModel& proc, const score::DocumentContext& ctx,
    UIPlacement placement, ProcessUIKind kind)
{
  const char* icon = kind == ProcessUIKind::ScriptEditor ? "script" : "new_window";
  const auto title = [&proc, kind] { return processTitle(proc, kind); };

  delete placedState(win);
  auto state = new PlacedUI{win, placement, kind};
  state->host = win;

  win->setWindowTitle(title());
  if(kind == ProcessUIKind::ScriptEditor)
    addPlacementButton(win, proc, ctx, kind);

  switch(placement)
  {
    case UIPlacement::Central: {
      auto views = centralViews(ctx);
      if(!views)
        break;

      QWidget* host = win;
      if(kind == ProcessUIKind::ScriptEditor)
      {
        if(auto preview = makePreview(ctx))
        {
          host = new EditorOverlayHost{win, preview};
        }
      }
      state->host = host;
      addApplicationShortcuts(win, *state, score::IDocument::documentContext(proc));

      // In the accent only while it is the view shown
      views->addView(
          host, title(),
          makeIcons(
              QStringLiteral(":/icons/%1_on.png").arg(icon),
              QStringLiteral(":/icons/%1_off.png").arg(icon),
              QStringLiteral(":/icons/%1_off.png").arg(icon)));
      views->showView(host);

      state->connections.push_back(
          QObject::connect(
              &proc.metadata(), &score::ModelMetadata::NameChanged, win,
              [host, title, v = QPointer<score::CentralViewStack>{views}] {
        if(v)
          v->setViewTitle(host, title());
      }));
      state->connections.push_back(
          QObject::connect(
              views, &score::CentralViewStack::viewContextMenuRequested, win,
              [host, &proc, &ctx, kind](QWidget* v, QPoint pos) {
        if(v == host)
          showPlacementMenu(proc, ctx, kind, pos);
      }));
      return;
    }
    case UIPlacement::SidePanel: {
      auto view = mainView();
      if(!view)
        break;

      addApplicationShortcuts(win, *state, score::IDocument::documentContext(proc));
      auto act = view->addRightPanel(
          win, score::PanelStatus{
                   false, true, Qt::RightDockWidgetArea, -100000, title(), icon,
                   QKeySequence{}});
      view->showRightPanel(win);

      state->connections.push_back(
          QObject::connect(
              &proc.metadata(), &score::ModelMetadata::NameChanged, win,
              [win, act = QPointer<QAction>{act}, view = QPointer<score::View>{view},
               title] {
        if(!act)
          return;
        act->setText(title());
        act->setIconText(title());
        act->setToolTip(title());
        // The pane's title only follows the current tab when it is shown
        if(view && act->isChecked())
          view->showRightPanel(win);
      }));
      state->connections.push_back(
          QObject::connect(
              view->rightTabs, &score::FixedTabWidget::tabContextMenuRequested, win,
              [win, &proc, &ctx, kind](QWidget* tab, QPoint pos) {
        if(tab == win)
          showPlacementMenu(proc, ctx, kind, pos);
      }));
      return;
    }
    case UIPlacement::Window:
      break;
  }

  state->placement = UIPlacement::Window;
  addApplicationShortcuts(win, *state, score::IDocument::documentContext(proc));
  showAsWindow(win);
}

//! Takes a process UI out of wherever placeProcessUI put it, without closing it
void detachProcessUI(QWidget* win, const score::DocumentContext& ctx)
{
  auto state = placedState(win);
  if(!state)
  {
    if(!win->isWindow())
      win->setParent(nullptr);
    return;
  }

  const QPointer<QWidget> host = state->host;
  switch(state->placement)
  {
    case UIPlacement::Central: {
      if(auto views = centralViews(ctx); views && host)
      {
        if(host == win)
        {
          views->removeView(win);
        }
        else if(auto overlay = qobject_cast<EditorOverlayHost*>(host.data()))
        {
          // The host closes itself once its editor is gone; its tab goes
          // now rather than with its deferred deletion
          if(overlay->editor() == win)
            overlay->releaseEditor();
          if(host)
            views->removeView(host);
        }
      }
      break;
    }
    case UIPlacement::SidePanel: {
      if(auto view = mainView())
        view->removeRightPanel(win);
      win->setParent(nullptr);
      break;
    }
    case UIPlacement::Window:
      win->hide();
      break;
  }
  delete state;
}

//! Brings back an already opened process UI in front of the user
void raiseProcessUI(QWidget* win, const score::DocumentContext& ctx)
{
  if(win->isWindow())
  {
    showAsWindow(win);
  }
  else if(auto views = centralViews(ctx))
  {
    if(auto view = views->viewContaining(win))
      views->showView(view);
    else if(auto main = mainView())
      main->showRightPanel(win);
  }
  else if(auto view = mainView())
  {
    view->showRightPanel(win);
  }
}

//! Closes a process UI, making sure it is gone when this returns.
//! True when the UI left the bookkeeping to us: the pointer was still set
//! after its close, and got reset here.
bool closeProcessUI(QWidget*& slot, const score::DocumentContext& ctx)
{
  auto win = slot;
  if(!win)
    return false;

  // close() lets the widget notify that it is going away (the script
  // dialogs and the plug-in windows reset the process's pointer themselves)
  // and, with WA_DeleteOnClose, schedules its deletion. UIs that only hide
  // on close (the Pd wrapper for instance) are deleted here.
  const QPointer<QWidget> alive = win;
  win->close();
  const bool resetHere = (slot == win);
  if(resetHere)
    slot = nullptr;
  if(!alive)
    return resetHere;

  // Out of its tab right away, not once the deferred deletion has run
  detachProcessUI(alive, ctx);
  if(alive && !alive->testAttribute(Qt::WA_DeleteOnClose))
    delete alive.data();
  return resetHere;
}
}

void setupScriptUI(
    Process::ProcessModel& proc, const Process::LayerFactory& fact,
    const score::DocumentContext& ctx, bool show)
{
  if(!show)
  {
    closeProcessUI(proc.scriptUI, ctx);
    return;
  }

  if(auto win = proc.scriptUI)
  {
    raiseProcessUI(win, ctx);
    return;
  }

  auto win = fact.makeScriptUI(proc, ctx, nullptr);
  if(!win)
    return;

  proc.scriptUI = win;
  win->setAttribute(Qt::WA_DeleteOnClose);

  placeProcessUI(
      win, proc, ctx, placementFor(proc, ProcessUIKind::ScriptEditor),
      ProcessUIKind::ScriptEditor);
  proc.scriptUIVisible(true);
}

void setupExternalUI(
    Process::ProcessModel& proc, const Process::LayerFactory& fact,
    const score::DocumentContext& ctx, bool show)
{
  if(!show)
  {
    // A UI that does not report its own closing (a window container: its
    // cleanup only runs with the deferred deletion, once the pointer is
    // gone) gets reported here.
    if(closeProcessUI(proc.externalUI, ctx))
      proc.externalUIVisible(false);
    return;
  }

  if(auto win = proc.externalUI)
  {
    raiseProcessUI(win, ctx);
    return;
  }

  auto win = fact.makeExternalUI(proc, ctx, nullptr);
  if(!win)
    return;

  proc.externalUI = win;
  placeProcessUI(
      win, proc, ctx, placementFor(proc, ProcessUIKind::ExternalUI),
      ProcessUIKind::ExternalUI);
  proc.externalUIVisible(true);
}

void moveProcessUI(
    Process::ProcessModel& proc, const score::DocumentContext& ctx, ProcessUIKind kind,
    const QString& placement)
{
  // What gets stored ends up in the document: only known names
  if(!placement.isEmpty() && !UIPlacementSettings::names().contains(placement))
    return;

  // An explicit choice is kept for this process and becomes the default
  // for the others; "default" makes this process follow it again.
  QWidget* win{};
  switch(kind)
  {
    case ProcessUIKind::ScriptEditor:
      proc.setScriptEditorPlacement(placement);
      if(!placement.isEmpty())
        UIPlacementSettings::setScriptEditorPlacement(
            UIPlacementSettings::fromString(
                placement, UIPlacementSettings::scriptEditorPlacement()));
      win = proc.scriptUI;
      break;
    case ProcessUIKind::ExternalUI:
      proc.setProcessUIPlacement(placement);
      if(!placement.isEmpty())
        UIPlacementSettings::setProcessUIPlacement(
            UIPlacementSettings::fromString(
                placement, UIPlacementSettings::processUIPlacement()));
      win = proc.externalUI;
      break;
  }
  if(!win)
    return;

  const auto target = placementFor(proc, kind);
  detachProcessUI(win, ctx);
  placeProcessUI(win, proc, ctx, target, kind);
}

void fillPlacementMenu(
    QMenu& menu, Process::ProcessModel& proc, const score::DocumentContext& ctx,
    ProcessUIKind kind)
{
  const bool isEditor = kind == ProcessUIKind::ScriptEditor;
  auto title = menu.addAction(
      isEditor ? QObject::tr("Open the editor in") : QObject::tr("Open the UI in"));
  title->setEnabled(false);

  if(!isEditor && !(proc.flags() & Process::ProcessFlags::ExternalUIEmbeddable))
  {
    auto note = menu.addAction(QObject::tr("This UI can only open in its own window"));
    note->setEnabled(false);
    return;
  }

  const QString& current
      = isEditor ? proc.scriptEditorPlacement() : proc.processUIPlacement();
  const auto userDefault = isEditor ? UIPlacementSettings::scriptEditorPlacement()
                                    : UIPlacementSettings::processUIPlacement();
  const auto displayName = [](UIPlacement p) {
    switch(p)
    {
      case UIPlacement::Window:
        return QObject::tr("Separate window");
      case UIPlacement::SidePanel:
        return QObject::tr("Side panel");
      case UIPlacement::Central:
        return QObject::tr("Central view");
    }
    return QString{};
  };

  auto group = new QActionGroup{&menu};
  group->setExclusive(true);
  const auto addChoice = [&](const QString& text, const QString& value) {
    auto act = menu.addAction(text);
    act->setCheckable(true);
    act->setChecked(value == current);
    group->addAction(act);
    QObject::connect(act, &QAction::triggered, &menu, [&proc, &ctx, kind, value] {
      moveProcessUI(proc, ctx, kind, value);
    });
  };

  addChoice(QObject::tr("Default (%1)").arg(displayName(userDefault)), QString{});
  const auto& names = UIPlacementSettings::names();
  for(int i = 0; i < names.size(); i++)
    addChoice(displayName(static_cast<UIPlacement>(i)), names[i]);

  if(!isEditor)
    return;

  // What the editor is drawn over in the central view
  menu.addSeparator();
  auto previewTitle = menu.addAction(QObject::tr("Behind the editor"));
  previewTitle->setEnabled(false);
  const auto previewName = [](PreviewSource p) {
    switch(p)
    {
      case PreviewSource::Background:
        return QObject::tr("Document background, without chrome");
      case PreviewSource::None:
        return QObject::tr("Nothing: a plain editor");
    }
    return QString{};
  };
  const auto currentPreview = UIPlacementSettings::scriptEditorPreview();
  auto previewGroup = new QActionGroup{&menu};
  previewGroup->setExclusive(true);
  for(auto src : {PreviewSource::Background, PreviewSource::None})
  {
    auto act = menu.addAction(previewName(src));
    act->setCheckable(true);
    act->setChecked(src == currentPreview);
    previewGroup->addAction(act);
    QObject::connect(act, &QAction::triggered, &menu, [&proc, &ctx, src] {
      UIPlacementSettings::setScriptEditorPreview(src);
      // Applied right away to an open central editor
      auto win = proc.scriptUI;
      auto state = placedState(win);
      if(!win || !state || state->placement != UIPlacement::Central)
        return;
      detachProcessUI(win, ctx);
      placeProcessUI(win, proc, ctx, UIPlacement::Central, ProcessUIKind::ScriptEditor);
    });
  }
}

void setupScriptUI(
    Process::ProcessModel& proc, const score::DocumentContext& ctx, bool show)
{
  if(!(proc.flags() & Process::ProcessFlags::ScriptEditingSupported))
    return;

  auto& facts = ctx.app.interfaces<Process::LayerFactoryList>();
  auto fact = facts.findDefaultFactory(proc);
  if(!fact)
    return;

  setupScriptUI(proc, *fact, ctx, show);
}

void setupExternalUI(
    Process::ProcessModel& proc, const score::DocumentContext& ctx, bool show)
{
  auto& facts = ctx.app.interfaces<Process::LayerFactoryList>();

  auto fact = facts.findDefaultFactory(proc);
  if(!fact || !fact->hasExternalUI(proc, ctx))
    return;

  setupExternalUI(proc, *fact, ctx, show);
}

QGraphicsItem* makeExternalUIButton(
    ProcessModel& effect, const score::DocumentContext& context, QObject* self,
    QGraphicsItem* root)
{
  auto& pixmaps = Process::Pixmaps::instance();
  auto& facts = context.app.interfaces<Process::LayerFactoryList>();
  auto fact = facts.findDefaultFactory(effect);
  if(fact && fact->hasExternalUI(effect, context))
  {
    auto ui_btn = new score::QGraphicsPixmapToggle{
        pixmaps.show_ui_on, pixmaps.show_ui_off, root};
    ui_btn->setToolTip(
        QObject::tr(
            "Show/hide UI\nShow the process's interface for instance for VSTs "
            "or script editor for JS, etc."));
    QObject::connect(
        ui_btn, &score::QGraphicsPixmapToggle::toggled, self,
        [=, &effect, &context](bool b) {
      Process::setupExternalUI(effect, *fact, context, b);
    });

    if(effect.externalUI)
      ui_btn->setState(true);
    QObject::connect(
        &effect, &Process::ProcessModel::externalUIVisible, ui_btn,
        [=](bool v) { ui_btn->setState(v); });
    QObject::connect(
        ui_btn, &score::QGraphicsPixmapToggle::contextMenuRequested, self,
        [&effect, &context](QPoint pos) {
      QMenu menu;
      fillPlacementMenu(menu, effect, context, ProcessUIKind::ExternalUI);
      menu.exec(pos);
    });
    return ui_btn;
  }
  return nullptr;
}

QGraphicsItem* makeFullViewButton(
    const ProcessModel& proc, const score::DocumentContext& ctx, QObject* self,
    QGraphicsItem* root)
{
  auto fact = ctx.app.interfaces<Process::LayerFactoryList>().findDefaultFactory(proc);
  if(!fact || !fact->hasFullView(proc))
    return nullptr;
  auto& pixmaps = Process::Pixmaps::instance();
  auto btn = new score::QGraphicsPixmapButton{
      pixmaps.full_view_on, pixmaps.full_view_off, root};
  // The right button is for the menu of what it sits on.
  btn->setAcceptedMouseButtons(Qt::LeftButton);
  btn->setToolTip(QObject::tr("Full view\nShow the process alone in the main view."));
  QObject::connect(
      btn, &score::QGraphicsPixmapButton::clicked, self,
      [&proc] { Process::showFullView(proc); });
  return btn;
}

bool hasFullView(const ProcessModel& proc, const score::DocumentContext& ctx) noexcept
{
  const auto fact
      = ctx.app.interfaces<Process::LayerFactoryList>().findDefaultFactory(proc);
  return fact && fact->hasFullView(proc);
}

score::QGraphicsPixmapButton* makeFullViewButton(QGraphicsItem* root)
{
  auto btn = new score::QGraphicsPixmapButton{{}, {}, root};
  setHeaderIcon(*btn, &Pixmaps::full_view, &Pixmaps::full_view);
  // The right button is for the menu of what it sits on.
  btn->setAcceptedMouseButtons(Qt::LeftButton);
  btn->setToolTip(QObject::tr("Full view\nShow it alone in the main view."));
  return btn;
}

QGraphicsItem* makeLeaveFullViewButton(
    const ProcessModel& proc, QObject* self, QGraphicsItem* root)
{
  auto& pixmaps = Process::Pixmaps::instance();
  auto btn = new score::QGraphicsPixmapButton{
      pixmaps.leave_full_view_on, pixmaps.leave_full_view_off, root};
  btn->setShapeMode(QGraphicsPixmapItem::BoundingRectShape);
  btn->setAcceptedMouseButtons(Qt::LeftButton);
  btn->setToolTip(
      QObject::tr("Back\nShow the interval or the process that holds this one."));
  // Asked again for the process shown alone, the main view leaves it
  QObject::connect(
      btn, &score::QGraphicsPixmapButton::clicked, self,
      [&proc] { Process::showFullView(proc); });
  return btn;
}

score::QGraphicsDraggablePixmap* makePresetButton(
    const ProcessModel& proc, const score::DocumentContext& context, QObject* self,
    QGraphicsItem* root)
{
  auto ui_btn = new score::QGraphicsDraggablePixmap{{}, {}, root};
  setHeaderIcon(*ui_btn, &Pixmaps::preset, &Pixmaps::preset);
  ui_btn->setToolTip(
      QObject::tr(
          "Presets\nClick to browse them in the library, where they load into "
          "this process. Drag to the library to save the current preset. Drag "
          "to a scenario or a state for a cue of the current values of the "
          "controls; hold Ctrl when dropping to choose what to drop. The mouse's "
          "Forward and Back buttons step through the presets in the library's "
          "order."));
  ui_btn->createDrag = [&proc, &context](QMimeData& mime) {
    // Dropped on a state or in a scenario it makes a cue; elsewhere a copy
    std::vector<const ProcessModel*> dragged{&proc};
    const auto& sel = context.selectionStack.currentSelection();
    if(ossia::any_of(sel, [&](const auto& obj) { return obj.data() == &proc; }))
      for(const auto& obj : sel)
        if(auto p = qobject_cast<const ProcessModel*>(obj.data()); p && p != &proc)
          dragged.push_back(p);

    QByteArray data;
    {
      JSONReader r;
      r.stream.StartObject();
      copyProcess(r, proc);
      r.obj["Path"] = score::IDocument::path(proc);
      r.obj["View"] = QStringLiteral("Nodal");
      r.stream.Key("Copy");
      r.stream.StartObject();
      copyProcesses(r, dragged, context);
      r.stream.EndObject();
      r.stream.EndObject();
      data = r.toByteArray();
    }

    mime.setData(score::mime::layerdata(), data);
    mime.setData(score::mime::processpreset(), proc.savePreset().toJson());
  };

  ui_btn->click = [&proc, &context](Qt::MouseButton btn, QPointF screenPos) {
    auto& pplug = context.app.applicationPlugin<Process::ApplicationPlugin>();

    switch(btn)
    {
      default:
        break;
      case Qt::LeftButton:
        pplug.showPresets(&proc);
        break;

      case Qt::ForwardButton:
      case Qt::BackButton: {
        const auto builtins = proc.builtinPresets();
        const PresetTree tree{proc, pplug.presets, builtins};
        // Step from the current preset, in the library's order
        const auto ordered = tree.ordered();
        const int n = std::ssize(ordered);
        if(n < 2)
          return;

        int i = -1;
        for(int j = 0; j < n; j++)
          if(isCurrentPreset(proc, *ordered[std::size_t(j)]))
          {
            i = j;
            break;
          }

        if(i < 0)
          // None loaded from here yet: start at the relevant end
          i = (btn == Qt::ForwardButton) ? 0 : (n - 1);
        else if(btn == Qt::ForwardButton)
          i = (i + 1) % n;
        else
          i = (i - 1 + n) % n;

        loadPreset(proc, *ordered[std::size_t(i)], context);
        break;
      }
    }
  };

  return ui_btn;
}

//! What is cabled to the outputs of what the process is in propagates in the copy,
//! which is not in there.
static void writeCopy(JSONReader& r, const Process::ProcessModel& proc)
{
  const auto leaves = [&](const Process::Outlet* o) { return isCabledToOutputs(*o); };
  if(ossia::none_of(proc.outlets(), leaves))
  {
    r.readFrom(proc);
    return;
  }

  JSONReader whole;
  whole.readFrom(proc);
  auto json = readJson(whole.toByteArray());
  auto& alloc = json.GetAllocator();
  const auto mark = [&](rapidjson::Value& port) {
    if(!port.IsObject())
      return;
    const auto key = port.FindMember("uuid");
    const auto id = port.FindMember("id");
    if(id == port.MemberEnd() || !id->value.IsInt())
      return;
    for(const Process::Outlet* o : proc.outlets())
    {
      if(!leaves(o) || o->id().val() != id->value.GetInt())
        continue;
      // Only an audio outlet can be saved without its kind
      if(key != port.MemberEnd()
             ? JsonValue{key->value}.to<UuidKey<Process::Port>>() != o->concreteKey()
             : !port.HasMember("Propagate"))
        continue;
      port.RemoveMember("Propagate");
      port.AddMember("Propagate", true, alloc);
    }
  };
  for(auto& member : json.GetObject())
  {
    mark(member.value);
    if(member.value.IsArray())
      for(auto& element : member.value.GetArray())
        mark(element);
  }
  json.Accept(r.stream);
}

void copyProcess(JSONReader& r, const Process::ProcessModel& proc)
{
  const auto& ctx = score::IDocument::documentContext(proc);

  std::vector<const Process::ProcessModel*> vp{&proc};
  std::vector<Path<Process::ProcessModel>> vpath{proc};
  // Object is not created here but in SlotHeader
  r.obj["PID"] = ossia::get_pid();
  r.obj["Document"] = ctx.document.id();
  // Document identifiers repeat across open documents
  r.obj["OriginDocument"] = score::IDocument::copyOrigin(ctx.document);
  r.stream.Key("Process");
  writeCopy(r, proc);
  r.obj["Cables"] = Process::cablesToCopy(vp, vpath, ctx);
}

void copyProcesses(
    JSONReader& r, const std::vector<const Process::ProcessModel*>& processes,
    const score::DocumentContext& ctx)
{
  r.stream.Key("Processes");
  r.stream.StartArray();
  for(const auto proc : processes)
    writeCopy(r, *proc);
  r.stream.EndArray();
  r.obj["Cables"] = Process::cablesToCopy(processes, ctx);
  r.stream.Key("ProcessPaths");
  r.stream.StartArray();
  for(auto proc : processes)
    r.readFrom(score::IDocument::unsafe_path(*proc));
  r.stream.EndArray();
  r.stream.Key("FoldedSizes");
  r.stream.StartArray();
  for(auto proc : processes)
    r.readFrom(proc->foldedSize());
  r.stream.EndArray();
  r.obj["OriginDocument"] = score::IDocument::copyOrigin(ctx.document);
}
}
