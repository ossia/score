#include <JS/ApplicationPlugin.hpp>
#include <JS/JSProcessModel.hpp>
#include <JS/Executor/ExecTree.hpp>
#include <JS/Qml/EditContext.hpp>
#include <JS/Qml/DeviceContext.hpp>
#include <JS/Qml/ExecutionEditor.hpp>
#include <JS/Qml/ScriptableNames.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentInterface.hpp>

#include <core/document/Document.hpp>

#include <score/tools/ProjectFiles.hpp>

#include <QCoreApplication>
#include <QJSEngine>
#include <QQmlEngine>
#include <QThread>

#include <wobjectimpl.h>

W_OBJECT_IMPL(JS::ExecutionEditor)

namespace JS
{
namespace
{
thread_local const score::PathRoots* t_roots{};
thread_local const ExecutionEditor::Forward* t_forward{};

//! Runs Editor.<name>(args...) of the console engine on the document of
//! `process`. GUI thread.
void runForwarded(ProcessModel& process, const QString& name, const QVariantList& args)
{
  auto doc = score::IDocument::try_documentFromObject(process);
  if(!doc)
    return;
  auto& plug = score::GUIAppContext().guiApplicationPlugin<JS::ApplicationPlugin>();
  QJSEngine& engine = plug.m_consoleEngine;
  QJSValue editor = engine.globalObject().property(QStringLiteral("Score"));
  auto ctx = qobject_cast<EditJsContext*>(editor.toQObject());
  QJSValue fn = editor.property(name);
  if(!ctx || !fn.isCallable())
  {
    qWarning().noquote() << "Editor." + name + ": no such function";
    return;
  }

  QJSValueList jsArgs;
  jsArgs.reserve(args.size());
  for(const auto& a : args)
    jsArgs.push_back(engine.toScriptValue(a));

  EditJsContext::DocumentOverride on{*ctx, doc};
  auto res = fn.callWithInstance(editor, jsArgs);
  if(res.isError())
    qWarning().noquote() << "Editor." + name + ":" << res.toString();
}
}

ExecutionEditor::Scope::Scope(
    const score::PathRoots* roots, const Forward* forward) noexcept
    : m_previous{t_roots}
    , m_previousForward{t_forward}
{
  t_roots = roots;
  t_forward = forward;
}

ExecutionEditor::Scope::~Scope()
{
  t_roots = m_previous;
  t_forward = m_previousForward;
}

void ExecutionEditor::forward(QString name, QVariantList args)
{
  if(!t_forward || !*t_forward)
  {
    qWarning().noquote() << "Editor." + name
                                + ": called from a Script outside of its callbacks, ignored";
    return;
  }
  if(name == QLatin1String("withMacro"))
  {
    qWarning().noquote()
        << "Editor.withMacro: not available in a Script, whose functions cannot run on "
           "the GUI thread. Use startMacro and endMacro, or edit from the ScriptUI.";
    return;
  }
  if(holdsExecObject(QVariant{args}))
  {
    if(auto engine = qjsEngine(this))
      engine->throwError(
          "Editor." + name
          + ": objects from Self only work in the execution script; pass the "
            "editor's object for it (Editor.find, a handle) instead");
    return;
  }
  if(!std::exchange(m_warned, true))
    qWarning().noquote()
        << "Editor." + name
               + " called from a Script: it runs later on the GUI thread and returns "
                 "undefined. Edit the document from the ScriptUI instead.";
  (*t_forward)(name, args);
}

ExecutionEditor::Forward ExecutionEditor::forwarderFor(ProcessModel& process)
{
  return [p = QPointer<ProcessModel>{&process}](
             const QString& name, const QVariantList& args) {
    QMetaObject::invokeMethod(
        qApp,
        [p, name, args] {
      if(p)
        runForwarded(*p, name, args);
    },
        Qt::QueuedConnection);
  };
}

QString ExecutionEditor::locateFilePath(QString path)
{
  if(t_roots)
    return score::locateFilePath(path, *t_roots);
  return score::locateFilePath(path, score::pathRoots());
}

QString ExecutionEditor::relativizeFilePath(QString path)
{
  if(t_roots)
    return score::relativizeFilePath(path, *t_roots);
  return score::relativizeFilePath(path, score::pathRoots());
}

static constexpr auto executionEngineMarker = "score_execution_engine";

void ExecutionEditor::markExecutionEngine(QObject& engine)
{
  engine.setProperty(executionEngineMarker, true);
}

bool ExecutionEditor::isExecutionEngine(const QObject& engine)
{
  return engine.property(executionEngineMarker).toBool();
}

bool EditJsContext::onGuiThread() noexcept
{
  auto app = QCoreApplication::instance();
  return app && QThread::currentThread() == app->thread();
}

bool EditJsContext::usableIn(const QJSEngine& engine) noexcept
{
  return onGuiThread() && engine.thread() == QThread::currentThread()
         && !ExecutionEditor::isExecutionEngine(engine);
}

QJSValue EditJsContext::makeSingleton(QJSEngine& engine)
{
  if(usableIn(engine))
  {
    // Editor.Triggers / Controls / Conditions, and the Score.Triggers...
    // singletons, read the namespace of the current document as the console's
    // do.
    auto edit = new EditJsContext;
    auto global = engine.globalObject();
    auto ns = global.property(QString::fromLatin1(ScriptableNames::current));
    if(!ns.isObject())
    {
      QJSValue device;
      if(auto qml = qobject_cast<QQmlEngine*>(&engine))
        device = engine.newQObject(new DeviceContext{*qml});
      auto names = engine.newQObject(new ScriptableNames{nullptr});
      ns = ScriptableNames::makeNamespaces(engine, device, names);
      global.setProperty(QString::fromLatin1(ScriptableNames::current), ns);
    }
    edit->setNamespaces(ns);
    return engine.newQObject(edit);
  }

  // Every other name is forwarded to the GUI thread, or throws with what to do
  // instead once the script sets Editor.strict. Reading a property is
  // harmless: the promise machinery and console.log probe objects.
  auto native = new ExecutionEditor;
  QJSEngine::setObjectOwnership(native, QJSEngine::JavaScriptOwnership);
  auto make = engine.evaluate(QStringLiteral(R"_(
(function(native) {
  const allowed = { locateFilePath: true, relativizeFilePath: true };
  const refuse = (name) => function() {
    throw new Error("Editor." + name + " can only be used on the GUI thread, from a "
      + "ScriptUI, the console, --script or --ui. "
      + "A Script runs for the execution and must not touch the document: "
      + "edit it from the process's ScriptUI (the .ui.qml file), "
      + "and ask the ScriptUI with uiSend() when the Script decides.");
  };
  return new Proxy({}, {
    get(_, key) {
      if(typeof key !== "string" || key === "then" || key === "toJSON")
        return undefined;
      if(key === "strict")
        return native.strict;
      if(allowed[key])
        return (...args) => native[key](...args);
      if(native.strict)
        return refuse(key);
      return (...args) => { native.forward(key, args); return undefined; };
    },
    set(_, key, value) {
      if(key === "strict") { native.strict = !!value; return true; }
      refuse(String(key))();
      return false;
    },
    has(_, key) {
      return typeof key === "string" && (allowed[key] === true || key === "strict");
    }
  });
})
)_"));
  return make.call({engine.newQObject(native)});
}
}
