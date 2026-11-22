// The macros of the scripts: startMacro, endMacro, cancelMacro, withMacro.
#include <Process/Commands/SetControlValue.hpp>
#include <Process/Dataflow/Port.hpp>

#include <Scenario/Commands/CommandAPI.hpp>

#include <JS/Commands/ScriptMacro.hpp>
#include <JS/Qml/EditContext.hpp>
#include <JS/Qml/Handle.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QDebug>
#include <QPointer>
#include <QQmlEngine>
#include <QScopedValueRollback>
#include <QTimer>

#include <private/qv4engine_p.h>

namespace JS
{
//! What a script groups on one document. `macro` holds the edits that are
//! applied and not on the undo stack yet; it is null before the first one.
struct EditJsContext::MacroEntry
{
  score::Document* document{};
  std::unique_ptr<Macro> macro;
  QString name;
  QPointer<Process::ControlInlet> editedPort;
  Process::SetControlValue* lastEdit{};
  std::vector<QMetaObject::Connection> connections;
  //! DocumentEdits::count() when `macro` was made
  int64_t firstEdit{};
  int order{};
  //! Open startMacro()s, and how many of them endMacro() has to leave open
  int levels{};
  int floor{};
  //! Running withMacro()s
  int scopes{};
  //! Running Editor functions
  int calls{};
  bool announced{};

  ~MacroEntry()
  {
    for(auto& c : connections)
      QObject::disconnect(c);
  }

  bool open() const noexcept { return levels > 0 || scopes > 0; }
  bool idle() const noexcept { return scopes == 0 && calls == 0; }
  int count() const { return macro ? macro->count() : 0; }
  score::CommandStack& stack() const { return document->commandStack(); }

  void announce()
  {
    const bool pending = document && open() && count() > 0;
    if(pending == announced)
      return;
    announced = pending;
    if(!document)
      return;
    if(pending)
      stack().beginPendingStep(ScriptMacro{name}.description());
    else
      stack().endPendingStep();
  }

  void flush()
  {
    auto edits = std::exchange(macro, {});
    lastEdit = nullptr;
    if(!document)
    {
      announced = false;
      if(edits)
        edits->discard();
      return;
    }
    announce();
    if(edits)
      edits->commit();
  }

  void settle()
  {
    if(calls > 0)
      return;
    if(open())
    {
      announce();
      return;
    }
    flush();
    name.clear();
    floor = 0;
  }

  void revertTo(int size, int64_t since)
  {
    if(!document || count() <= size)
      return;
    lastEdit = nullptr;
    ++calls;
    while(count() > size)
    {
      const auto cmd = macro->takeLast();
      stack().revert(*cmd);
    }
    --calls;
    DocumentEdits::instance().rolledBack(document, since);
  }
};

EditJsContext::MacroCall::MacroCall(std::shared_ptr<MacroEntry> e)
    : m_entry{std::move(e)}
    , m_size{m_entry->count()}
    , m_since{DocumentEdits::instance().begin()}
{
}

EditJsContext::MacroCall::~MacroCall()
{
  if(--m_entry->calls > 0)
    return;
  if(m_entry->document)
    DocumentEdits::instance().edited(m_entry->document);
  m_entry->settle();
}

void EditJsContext::MacroCall::rollback()
{
  m_entry->revertTo(m_size, m_since);
}

EditJsContext::~EditJsContext()
{
  for(const auto& e : m_macros)
    e->flush();
}

bool EditJsContext::scriptRunning() const
{
  auto engine = qjsEngine(this);
  return engine && engine->handle()->currentStackFrame;
}

std::shared_ptr<EditJsContext::MacroEntry>
EditJsContext::findMacro(const score::Document& doc) const
{
  auto it = ossia::find_if(m_macros, [&](const auto& e) { return e->document == &doc; });
  return it != m_macros.end() ? *it : nullptr;
}

std::shared_ptr<EditJsContext::MacroEntry> EditJsContext::openedMacro()
{
  if(auto doc = ctx())
    if(auto e = findMacro(doc->document); e && e->open())
      return e;
  std::shared_ptr<MacroEntry> last;
  for(const auto& e : m_macros)
    if(e->open() && (!last || e->order > last->order))
      last = e;
  return last;
}

std::shared_ptr<EditJsContext::MacroEntry>
EditJsContext::macroEntry(score::Document& doc)
{
  if(auto e = findMacro(doc))
    return e;

  auto entry = std::make_shared<MacroEntry>();
  entry->document = &doc;
  m_macros.push_back(entry);

  auto e = entry.get();
  auto& stack = doc.commandStack();
  const auto undone = [e] {
    if(!e->idle())
      return;
    e->levels = 0;
    e->settle();
  };
  e->connections
      = {connect(
             &stack, &score::CommandStack::aboutToChange, this,
             [e] {
    if(e->idle())
      e->flush();
  }),
         connect(&stack, &score::CommandStack::sig_undo, this, undone),
         connect(&stack, &score::CommandStack::sig_redo, this, undone),
         connect(
             &DocumentEdits::instance(), &DocumentEdits::closing, this,
             [this, e](score::Document* d) {
    if(e->document != d)
      return;
    e->document = nullptr;
    e->levels = 0;
    if(e->idle())
      e->flush();
    std::erase_if(m_macros, [e](const auto& other) { return other.get() == e; });
  })};
  return entry;
}

bool EditJsContext::inMacro(const score::DocumentContext& doc) const
{
  auto e = findMacro(doc.document);
  return e && (e->open() || e->calls > 0);
}

EditJsContext::MacroClear EditJsContext::macro(const score::DocumentContext& doc)
{
  auto entry = macroEntry(doc.document);
  // An edit in progress elsewhere was applied first: it goes on the stack first.
  if(entry->calls == 0)
    doc.dispatcher.commit();
  if(++entry->calls == 1)
    entry->stack().aboutToChange();

  entry->lastEdit = nullptr;
  if(!entry->macro)
  {
    entry->macro = std::make_unique<Macro>(new ScriptMacro{entry->name}, doc);
    entry->firstEdit = DocumentEdits::instance().count();
  }
  return MacroClear{entry->macro, MacroCall{entry}};
}

void EditJsContext::editInMacro(
    const score::DocumentContext& doc, Process::ControlInlet& port, ossia::value value)
{
  doc.dispatcher.commit();
  auto entry = macroEntry(doc.document);
  if(entry->calls == 0 && entry->lastEdit && entry->editedPort == &port)
  {
    entry->lastEdit->update(port, std::move(value));
    // Nothing may close the macro meanwhile
    QScopedValueRollback calls{entry->calls, entry->calls + 1};
    entry->stack().apply(*entry->lastEdit, [&entry](score::Command* edit) {
      entry->lastEdit = nullptr;
      if(entry->macro)
        entry->macro->addApplied(edit);
      else
        entry->stack().push(edit);
    });
    return;
  }

  const int before = entry->count();
  auto cmd = new Process::SetControlValue{port, std::move(value)};
  {
    auto [m, _] = macro(doc);
    m->submit(cmd);
  }
  if(entry->calls == 0 && entry->count() == before + 1)
  {
    entry->editedPort = &port;
    entry->lastEdit = cmd;
  }
}

void EditJsContext::openMacro(
    MacroEntry& entry, QString name, const score::DocumentContext& doc)
{
  doc.dispatcher.commit();
  entry.name = std::move(name);
  entry.order = ++m_macroOrder;

  if(m_watchingErrors)
    return;
  m_watchingErrors = true;
  if(auto engine = qobject_cast<QQmlEngine*>(qjsEngine(this)))
    connect(engine, &QQmlEngine::warnings, this, [this] { onScriptFailed(); });
  connect(
      &DocumentEdits::instance(), &DocumentEdits::scriptFailed, this,
      [this](QObject* engine) {
    if(engine == qjsEngine(this))
      onScriptFailed();
  });
}

void EditJsContext::onScriptFailed()
{
  if(scriptRunning())
    return;
  for(const auto& e : std::vector{m_macros})
  {
    if(e->levels == 0 || !e->idle())
      continue;
    e->levels = 0;
    e->settle();
    qWarning() << "Editor.startMacro: a script failed while the macro was open. What it"
               << "had done is one undo step, and the macro is closed";
  }
}

void EditJsContext::startMacro()
{
  startMacro(QString{});
}

void EditJsContext::startMacro(QString name)
{
  auto doc = ctx();
  if(!doc)
    return;
  auto entry = macroEntry(doc->document);
  if(!entry->open())
    openMacro(*entry, std::move(name), *doc);
  if(++entry->levels > 1)
    QMetaObject::invokeMethod(this, [this, e = std::weak_ptr{entry}] {
      closeForgottenLevels(e);
    }, Qt::QueuedConnection);
}

void EditJsContext::closeForgottenLevels(std::weak_ptr<MacroEntry> entry)
{
  auto e = entry.lock();
  if(!e || e->levels <= 1)
    return;
  // The script may be running an event loop of its own, for a dialog.
  if(!e->idle() || scriptRunning())
    QTimer::singleShot(20, this, [this, entry] { closeForgottenLevels(entry); });
  else
    e->levels = 1;
}

void EditJsContext::endMacro()
{
  auto e = openedMacro();
  if(!e || e->levels <= e->floor)
    return;
  --e->levels;
  e->settle();
}

bool EditJsContext::closeMacro(const score::DocumentContext& doc, const char* function)
{
  auto e = findMacro(doc.document);
  if(!e)
    return true;
  if(!e->idle())
  {
    raise(QStringLiteral(
              "Editor.%1: not possible while withMacro() or another edit is "
              "running")
              .arg(QLatin1String(function)));
    return false;
  }
  e->levels = 0;
  e->settle();
  return true;
}

bool EditJsContext::readyToSave(const score::DocumentContext& doc, const char* function)
{
  if(auto e = findMacro(doc.document); e && !e->idle())
  {
    raise(QStringLiteral(
              "Editor.%1: not possible while withMacro() or another edit is "
              "running")
              .arg(QLatin1String(function)));
    return false;
  }
  doc.dispatcher.commit();
  return true;
}

void EditJsContext::cancelMacro()
{
  auto e = openedMacro();
  if(!e)
    return;
  if(!e->idle())
  {
    raise(QStringLiteral(
        "Editor.cancelMacro: withMacro() is running; throw from its "
        "function to revert what it did"));
    return;
  }
  QScopedValueRollback reverting{m_reverting, true};
  e->revertTo(0, e->firstEdit);
  e->levels = 0;
  e->settle();
}

void EditJsContext::withMacro(QJSValue fn)
{
  withMacro(QString{}, std::move(fn));
}

void EditJsContext::withMacro(QString name, QJSValue fn)
{
  if(!fn.isCallable())
  {
    fail(QStringLiteral("Editor.withMacro: the argument is not a function"));
    return;
  }
  auto doc = ctx();
  QPointer engine = qjsEngine(this);
  if(!doc || !engine)
    return;

  // QJSValue::call() cannot tell a thrown string from a returned one, nor a
  // returned Error from a thrown one.
  if(!m_catch.isCallable())
    m_catch = engine->evaluate(QStringLiteral(
        "(function(f) { try { f(); return null; } catch(e) { return [e]; } })"));

  auto entry = macroEntry(doc->document);
  if(!entry->open())
    openMacro(*entry, std::move(name), *doc);

  const QPointer self{this};
  const QPointer stack{&entry->stack()};
  const int size = entry->count();
  const int64_t since = DocumentEdits::instance().count();
  const int levels = entry->levels;
  const int floor = std::exchange(entry->floor, levels);
  entry->lastEdit = nullptr;
  ++entry->scopes;
  stack->lockHistory();

  const auto res = QJSValue{m_catch}.call({fn});
  const bool threw = res.isArray() || res.isError();

  if(threw && self)
  {
    QScopedValueRollback reverting{m_reverting, true};
    entry->revertTo(size, since);
  }
  entry->lastEdit = nullptr;
  entry->levels = entry->document ? levels : 0;
  entry->floor = floor;
  --entry->scopes;
  if(stack)
    stack->unlockHistory();
  entry->settle();

  if(!threw || !engine)
    return;
  const auto error = res.isArray() ? res.property(0) : res;
  if(engine->handle()->currentStackFrame)
    engine->throwError(error);
  else
    qWarning().noquote() << "Editor.withMacro: the function threw, nothing was applied:"
                         << error.toString();
}
}
