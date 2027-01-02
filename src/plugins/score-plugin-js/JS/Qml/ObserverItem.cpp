#include "ObserverItem.hpp"

#include <JS/Qml/EditContext.hpp>
#include <JS/Qml/Handle.hpp>
#include <JS/Qml/Observer.hpp>
#include <JS/Qml/QmlObjects.hpp>

#include <Process/Process.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentInterface.hpp>

#include <core/document/Document.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <QJSEngine>
#include <QQmlContext>
#include <QQmlEngine>

#include <wobjectimpl.h>

#include <memory>

W_OBJECT_IMPL(JS::ObserverItem)

namespace JS
{
namespace
{
//! The document of the ScriptUI `item` was created in, else the current one.
score::Document* documentOf(QObject& item)
{
  for(auto ctx = qmlContext(&item); ctx; ctx = ctx->parentContext())
    if(auto ui = qobject_cast<ScriptUI*>(ctx->contextObject()))
      if(auto proc = ui->process())
        if(auto doc = score::IDocument::try_documentFromObject(*proc))
          return doc;
  return score::GUIAppContext().documents.currentDocument();
}
}

ObserverItem::ObserverItem(QObject* parent)
    : QObject{parent}
{
}

ObserverItem::~ObserverItem()
{
  stop();
}

void ObserverItem::classBegin() { }

void ObserverItem::componentComplete()
{
  m_complete = true;
  rebuild();
}

void ObserverItem::setTarget(const QJSValue& t)
{
  if(t.strictlyEquals(m_target))
    return;
  // A binding on a property of a handle gives a new handle of the same place
  // each time it is evaluated, which is after every edit.
  auto before = qobject_cast<Handle*>(m_target.toQObject());
  auto after = qobject_cast<Handle*>(t.toQObject());
  if(before && after && before->samePlace(*after))
  {
    m_target = t;
    return;
  }
  m_target = t;
  targetChanged();
  rebuild();
}

void ObserverItem::setWhat(const QString& w)
{
  if(w == m_what)
    return;
  m_what = w;
  whatChanged();
  rebuild();
}

void ObserverItem::setEnabled(bool e)
{
  if(e == m_enabled)
    return;
  m_enabled = e;
  enabledChanged();
  rebuild();
}

void ObserverItem::setInitial(bool i)
{
  if(i == m_initial)
    return;
  m_initial = i;
  initialChanged();
  rebuild();
}

void ObserverItem::observed(QJSValue v)
{
  m_value = std::move(v);
  valueChanged();
}

void ObserverItem::stop()
{
  if(m_observation)
  {
    m_observation->dispose();
    delete m_observation.data();
  }
  m_observation = nullptr;
}

void ObserverItem::rebuild()
{
  stop();
  if(!m_complete || !m_enabled || m_what.isEmpty())
    return;

  auto engine = qjsEngine(this);
  if(!engine)
    return;
  if(!EditJsContext::usableIn(*engine))
  {
    qWarning().noquote()
        << "Observer: not available in a Script, which runs for the execution. Observe "
           "the document from the ScriptUI and tell the Script with executionSend().";
    return;
  }

  const auto kind = Observation::parse(m_what);
  if(!kind)
  {
    qWarning().noquote() << QStringLiteral("Observer: unknown \"%1\", expected one of: %2")
                                .arg(m_what, Observation::accepted());
    return;
  }

  score::Document* doc{};
  std::unique_ptr<Handle> owned;
  const Handle* target{};
  if(!Observation::isDocumentLevel(*kind))
  {
    auto obj = m_target.toQObject();
    if(!obj)
      return;
    target = qobject_cast<Handle*>(obj);
    if(!target)
    {
      owned.reset(Handle::make(obj));
      target = owned.get();
    }
    if(!target)
    {
      qWarning().noquote() << "Observer: the target is not part of a document";
      return;
    }
    // An undone target is observed too: the observation follows it back.
    doc = target->document();
  }
  else
  {
    doc = documentOf(*this);
  }
  if(!doc)
    return;

  auto make = engine->evaluate(QStringLiteral(
      "(function(o) { return function(v) { o.observed(v); }; })"));
  auto callback = make.call({engine->newQObject(this)});
  m_observation
      = new Observation{*engine, *doc, target, *kind, callback, this, m_initial};
}
}
