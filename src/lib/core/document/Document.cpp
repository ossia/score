// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/model/Identifier.hpp>
#include <score/plugins/documentdelegate/DocumentDelegateView.hpp>
#include <score/plugins/panel/PanelDelegate.hpp>
#include <score/selection/Selection.hpp>
#include <score/selection/SelectionStack.hpp>
#include <score/tools/Bind.hpp>

#include <core/application/ApplicationSettings.hpp>
#include <core/document/Document.hpp>
#include <core/document/DocumentBackupManager.hpp>
#include <core/document/DocumentModel.hpp>
#include <core/document/DocumentPresenter.hpp>
#include <core/document/DocumentView.hpp>

#include <QObject>
#include <QWidget>

#include <wobjectimpl.h>

#include <vector>

W_OBJECT_IMPL(score::Document)
class Selection;
OngoingCommandDispatcher::OngoingCommandDispatcher(
    const score::CommandStackFacade& stack)
    : ICommandDispatcher{stack}
{
}
OngoingCommandDispatcher::~OngoingCommandDispatcher() { }

void OngoingCommandDispatcher::unwatch(const QObject* obj)
{
  m_watched = nullptr;
}

void OngoingCommandDispatcher::watch(const QObject* obj)
{
  // submit() runs on every mouse move, and commit() deliberately leaves
  // m_watched alone, so re-editing the same object costs nothing: a document
  // ends up with at most one connection per object the user has ever edited,
  // rather than one per mouse move.
  if(obj == m_watched)
    return;

  m_watched = obj;
  if(obj)
  {
    score::Document& doc = this->stack().context().document;

    QObject::connect(obj, &QObject::destroyed, &doc.model(), [d = &doc, obj] {
      // Only when this is still the interaction in progress. Connections from
      // earlier, long-finished edits outlive them, and one of those objects
      // dying must not tear down the command the user is building now.
      auto& disp = d->context().dispatcher;
      if(disp.watching(obj))
        disp.rollback_without_undo();
    });
  }
}

void OngoingCommandDispatcher::redo()
{
  score::SelectionStack::Batch b{stack().selectionStack()};
  m_cmd->redo(stack().context());
}

//! When the command is finished and can be sent to the undo - redo stack.
//! For instance on mouse release.
void OngoingCommandDispatcher::commit()
{
  if(m_cmd)
  {
    SendStrategy::Quiet::send(stack(), m_cmd.release());
    stack().enableActions();
  }

  // m_watched is kept: it makes the next edit of the same object reuse the
  // connection watch() already made. Nothing else reads it while no command is
  // open -- the destroyed handler's rollback_without_undo() is a no-op then.
}

//! If the command has to be reverted, for instance when pressing escape.
void OngoingCommandDispatcher::rollback()
{
  if(m_watched)
    unwatch(m_watched);
  if(m_cmd)
  {
    {
      score::SelectionStack::Batch b{stack().selectionStack()};
      m_cmd->undo(stack().context());
    }
    stack().enableActions();
  }
  m_cmd.reset();
  m_watched = nullptr;
}

void OngoingCommandDispatcher::rollback_without_undo()
{
  if(m_watched)
    unwatch(m_watched);
  if(m_cmd)
  {
    stack().enableActions();
  }
  m_cmd.reset();
  m_watched = nullptr;
}

namespace score
{
DocumentContext::DocumentContext(Document& d)
    : app{score::GUIAppContext()}
    , document{d}
    , commandStack{d.m_commandStack}
    , selectionStack{d.selectionStack()}
    , objectLocker{d.locker()}
    , focus{d.focusManager()}
    , coarseUpdateTimer{d.m_documentCoarseUpdateTimer}
    , execTimer{d.m_execTimer}
    , dispatcher{d.m_disp}
{
}

const std::vector<DocumentPlugin*>& DocumentContext::pluginModels() const
{
  return document.model().pluginModels();
}

void Document::setScriptSink(ScriptSink s)
{
  m_scriptSink = std::move(s);
}

const Document::ScriptSink& Document::scriptSink() const noexcept
{
  return m_scriptSink;
}

score::Environment& DocumentContext::environment() const noexcept
{
  return document.environment();
}

score::DocumentRole DocumentContext::role() const noexcept
{
  return document.role();
}

Document::Document(
    const QString& name, const Id<DocumentModel>& id, DocumentDelegateFactory& factory,
    QWidget* parentview, QObject* parent)
    : QObject{parent}
    , m_metadata{name}
    , m_commandStack{*this}
    , m_objectLocker{this}
    , m_backupMgr{nullptr}
    , m_context{*this}
    , m_virgin{true}
{
  /// Construction of the document model

  // Note : we have to separate allocation
  // because the model delegates init might call IDocument::path()
  // which requires the pointer to m_model to be initialized.
  std::allocator<DocumentModel> allocator;
  m_model = allocator.allocate(1);
  new(m_model) DocumentModel(id, m_context, factory, this);

  // TODO don't build them / destroy them if !application.gui.
  if(parentview)
  {
    m_view = new DocumentView{factory, *this, parentview};
    m_presenter = new DocumentPresenter{m_context, factory, *m_model, *m_view, this};
  }

  init();

  //    connect(m_model, &DocumentModel::fileNameChanged,
  //            this, &Document::fileNameChanged);
}

score::Environment& Document::environment() const noexcept
{
  if(!m_environment)
    m_environment = std::make_unique<score::LocalEnvironment>(m_context);
  return *m_environment;
}

void Document::setEnvironment(std::unique_ptr<score::Environment> env)
{
  SCORE_ASSERT(env);
  m_environment = std::move(env);
}

void Document::init()
{
  if(this->m_context.app.applicationSettings.gui)
  {
    con(m_selectionStack, &SelectionStack::currentSelectionChanged, this,
        [&](const Selection& old, const Selection& s) {
      Selection oldfiltered = old;
      oldfiltered.removeAll(nullptr);
      Selection filtered = s;
      filtered.removeAll(nullptr);
      for(auto& panel : m_context.app.panels())
      {
        panel.setNewSelection(filtered);
      }
      // m_presenter only exists when the document has a view (a windowed GUI).
      // An offscreen / headless GUI app has no view, so guard the deref.
      if(m_presenter)
        m_presenter->setNewSelection(oldfiltered, filtered);
    });
  }

  updateTimers();

  m_documentCoarseUpdateTimer.start();
}

void Document::updateTimers()
{
  int rate = m_context.app.applicationSettings.uiEventRate;
  rate = std::max(1, rate);

  m_documentCoarseUpdateTimer.setInterval(rate * 2);
  m_execTimer.setInterval(rate);
}

void Document::ready()
{
  if(m_view)
    m_view->viewDelegate().ready();

  if(m_initialData)
  {
    // when we load / restore from a crash, we reuse the original data in order to
    // restore from the exact same state again in case of another crash

    m_backupMgr = new DocumentBackupManager{*std::move(m_initialData), *this};
    m_initialData.reset();

    // when we restore, we call updateBackupData later, when *all* documents are restored,
    // in order to make sure that we don't loose data
  }
  else
  {
    m_backupMgr = new DocumentBackupManager{saveAsByteArray(), *this};
    m_backupMgr->updateBackupData();
  }

  m_loaded = true;
}

Document::~Document()
{
  // We need a custom destructor because
  // for the sake of simplicity, we want the presenter
  // to be deleted before the model.
  // (Else we would have to fine-grain the deletion of the selection stack).

  blockAllSignals();
  // Disconnects the selection from every selected object, so that the model
  // does not prune it once per object as it is destroyed.
  m_selectionStack.clear();
  delete m_presenter;
  delete m_view;
  delete m_model;
}

void Document::blockAllSignals()
{
  m_commandStack.blockSignals(true);
  m_selectionStack.blockSignals(true);
  m_focus.blockSignals(true);
}

const Id<DocumentModel>& Document::id() const noexcept
{
  return m_model->id();
}
}
