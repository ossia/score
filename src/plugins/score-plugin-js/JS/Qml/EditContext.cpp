#include <score/model/path/ObjectPath.hpp>
#include <JS/Qml/EditContext.hpp>
#include <JS/Qml/QmlObjects.hpp>
#include <Process/Process.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/ModelMetadata.hpp>
#include <score/plugins/documentdelegate/plugin/DocumentPlugin.hpp>
#include <score/plugins/settingsdelegate/SettingsDelegateFactory.hpp>
#include <score/plugins/settingsdelegate/SettingsDelegateModel.hpp>
#include <score/selection/Selection.hpp>
#include <score/selection/SelectionStack.hpp>
#include <score/tools/File.hpp>
#include <score/tools/Zip.hpp>

#include <Process/ProjectArchive.hpp>
#include <Process/ProjectConsolidation.hpp>

#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <QFile>
#include <QQmlEngine>

namespace JS
{

QJSValue EditJsContext::controls() const noexcept
{
  return m_namespaces.property(QStringLiteral("Controls"));
}

QJSValue EditJsContext::triggers() const noexcept
{
  return m_namespaces.property(QStringLiteral("Triggers"));
}

QJSValue EditJsContext::conditions() const noexcept
{
  return m_namespaces.property(QStringLiteral("Conditions"));
}

void EditJsContext::setNamespaces(QJSValue ns)
{
  m_namespaces = std::move(ns);
}

const score::DocumentContext* EditJsContext::ctx()
{
  if(!onGuiThread())
  {
    fail(QStringLiteral(
        "Editor: the document can only be edited from the GUI thread: from a "
        "ScriptUI, the console, --script or --ui"));
    return nullptr;
  }
  if(m_reverting)
  {
    raise(QStringLiteral("Editor: the edits of a macro are being reverted"));
    return nullptr;
  }
  auto doc = currentDocument();
  if(!doc)
    return nullptr;
  auto model = qobject_cast<Scenario::ScenarioDocumentModel*>(
      &doc->model().modelDelegate());
  if(model && model->closing())
    return nullptr;
  return &doc->context();
}

score::Document* EditJsContext::currentDocument() const
{
  if(m_documentOverride)
    return m_documentOverride;
  if(auto ui = qobject_cast<ScriptUI*>(callingScriptUI()))
    if(auto proc = ui->process())
      if(auto doc = score::IDocument::try_documentFromObject(*proc))
        return doc;
  return score::GUIAppContext().documents.currentDocument();
}

score::Document*
EditJsContext::shownDocumentOf(const QObject& obj, const char* function) const
{
  auto doc = score::IDocument::try_documentFromObject(obj);
  if(doc && doc == score::GUIAppContext().documents.currentDocument())
    return doc;
  raise(QStringLiteral("Editor.%1: %2 is not in the document shown, the one that plays")
            .arg(QLatin1String(function), describeObject(&obj)));
  return nullptr;
}

bool EditJsContext::onShownDocument(const char* function) const
{
  if(currentDocument() == score::GUIAppContext().documents.currentDocument())
    return true;
  fail(QStringLiteral(
           "Editor.%1: the document of this script is not the one shown, which is "
           "the one that plays")
           .arg(QLatin1String(function)));
  return false;
}

QObject* EditJsContext::metadata(QObject* obj) const noexcept
{
  obj = unwrap(obj);
  if(!obj)
    return nullptr;
  return obj->findChild<score::ModelMetadata*>({}, Qt::FindDirectChildrenOnly);
}

QObject* EditJsContext::documentMetadata() const noexcept
{
  auto doc = currentDocument();
  if(!doc)
    return nullptr;

  auto& meta = doc->metadata();
  // It is a member of the Document and has no QObject parent, so the engine
  // would take it for its own and delete it: the document then frees it a
  // second time on the way out.
  QQmlEngine::setObjectOwnership(&meta, QQmlEngine::CppOwnership);
  return &meta;
}

QString EditJsContext::documentName() const noexcept
{
  auto doc = currentDocument();
  if(!doc)
    return {};
  return doc->metadata().documentName();
}

void EditJsContext::setDocumentName(QString name)
{
  auto doc = ctx();
  if(!doc)
    return;
  doc->document.metadata().setFileName(std::move(name));
}

void EditJsContext::undo()
{
  auto doc = ctx();
  if(!doc)
    return;
  if(!closeMacro(*doc, "undo"))
    return;
  doc->dispatcher.commit();

  auto& stack = doc->document.commandStack();
  if(stack.canUndo())
    stack.undo();
}

bool EditJsContext::canUndo()
{
  auto doc = ctx();
  return doc ? doc->document.commandStack().canUndo() : false;
}

bool EditJsContext::canRedo()
{
  auto doc = ctx();
  return doc ? doc->document.commandStack().canRedo() : false;
}

int EditJsContext::undoIndex()
{
  auto doc = ctx();
  return doc ? doc->document.commandStack().currentIndex() : 0;
}

int EditJsContext::undoCount()
{
  auto doc = ctx();
  return doc ? doc->document.commandStack().size() : 0;
}

QString EditJsContext::undoText()
{
  auto doc = ctx();
  if(!doc)
    return {};
  // CommandStack returns a localised placeholder on an empty stack.
  auto& stack = doc->document.commandStack();
  return stack.canUndo() ? stack.undoText() : QString{};
}

QString EditJsContext::redoText()
{
  auto doc = ctx();
  if(!doc)
    return {};
  auto& stack = doc->document.commandStack();
  return stack.canRedo() ? stack.redoText() : QString{};
}

void EditJsContext::redo()
{
  auto doc = ctx();
  if(!doc)
    return;
  if(!closeMacro(*doc, "redo"))
    return;
  doc->dispatcher.commit();

  auto& stack = doc->document.commandStack();
  if(stack.canRedo())
    stack.redo();
}

QObject* EditJsContext::find(QString p)
{
  auto doc = document();
  if(!doc)
    return ret(nullptr);

  const auto meta = doc->findChildren<score::ModelMetadata*>();
  for(auto m : meta)
  {
    if(m->getName() == p)
    {
      return ret(m->parent());
    }
  }
  return ret(nullptr);
}

QObject* EditJsContext::findByLabel(QString p)
{
  auto doc = document();
  if(!doc)
    return ret(nullptr);
  const auto meta = doc->findChildren<score::ModelMetadata*>();
  for(auto m : meta)
  {
    if(m->getLabel() == p)
    {
      return ret(m->parent());
    }
  }
  return ret(nullptr);
}

QString EditJsContext::path(QObject* obj)
{
  obj = unwrap(obj);
  auto doc = ctx();
  if(!doc || !obj)
    return {};
  try
  {
    auto full = ObjectPath::pathBetweenObjects(&doc->document.model(), obj);
    auto& v = full.vec();
    return ObjectPath{{v.begin() + 1, v.end()}}.toString();
  }
  catch(...)
  {
    return {};
  }
}

QObject* EditJsContext::findByPath(QString path)
{
  auto doc = ctx();
  if(!doc)
    return ret(nullptr);
  return ret(ObjectPath::fromString(path).findObject(*doc));
}

void EditJsContext::load(QString doc)
{
  auto& documents = score::GUIAppContext().docManager;
  documents.loadFile(score::GUIAppContext(), doc);
}

void EditJsContext::save()
{
  auto doc = (score::Document*)document();
  if(!doc || !readyToSave(doc->context(), "save"))
    return;

  auto& documents = score::GUIAppContext().docManager;
  documents.saveDocument(*doc);
}

void EditJsContext::saveAs(QString path)
{
  auto doc = (score::Document*)document();
  if(!doc || !readyToSave(doc->context(), "saveAs"))
    return;

  auto& documents = score::GUIAppContext().docManager;
  documents.saveDocumentAs(*doc, path);
}

QVariantList EditJsContext::consolidate(bool collectLibraryFiles)
{
  auto doc = (score::Document*)document();
  if(!doc || doc->metadata().projectFolder().isEmpty())
    return {};
  if(!readyToSave(doc->context(), "consolidate"))
    return {};

  score::ConsolidateOptions opts;
  opts.collectLibraryFiles = collectLibraryFiles;
  const auto report = Process::consolidateProjectFiles(doc->context(), opts);
  score::GUIAppContext().docManager.saveDocument(*doc);

  QVariantList res;
  for(const auto& e : report.entries)
  {
    res.push_back(QVariantMap{
        {QStringLiteral("path"), e.storedPath},
        {QStringLiteral("newPath"), e.newStoredPath},
        {QStringLiteral("source"), e.sourcePath},
        {QStringLiteral("action"), Process::toString(e.action)},
        {QStringLiteral("note"), e.note}});
  }
  return res;
}

QString EditJsContext::archive(QString zipPath, bool collectLibraryFiles)
{
  auto doc = (score::Document*)document();
  if(!doc || doc->metadata().projectFolder().isEmpty())
    return QStringLiteral("The document has not been saved");
  if(!readyToSave(doc->context(), "archive"))
    return QStringLiteral("An edit is running");

  score::ConsolidateOptions opts;
  opts.collectLibraryFiles = collectLibraryFiles;
  const auto report = Process::consolidateProjectFiles(doc->context(), opts);
  score::GUIAppContext().docManager.saveDocument(*doc);

  const auto contents = Process::projectArchiveContents(doc->context(), report);
  if(contents.empty())
    return QStringLiteral("Nothing to archive");

  QString error;
  if(!score::writeZipArchive(zipPath, contents, /*level=*/1, error))
    return error;
  return {};
}

QObject* EditJsContext::document()
{
  if(!ctx())
    return nullptr;
  return currentDocument();
}

QString EditJsContext::readFile(QString path)
{
  auto doc = ctx();
  if(!doc)
    return {};

  auto actual = score::locateFilePath(path, *doc);
  if(QFile f{actual}; f.exists() && f.open(QIODevice::ReadOnly))
  {
    return score::readFileAsQString(f);
  }
  else
  {
    return {};
  }
}

QString EditJsContext::relativizeFilePath(QString path)
{
  auto doc = ctx();
  if(!doc)
    return path;

  return score::relativizeFilePath(path, *doc);
}

QString EditJsContext::locateFilePath(QString path)
{
  auto doc = ctx();
  if(!doc)
    return path;

  return score::locateFilePath(path, *doc);
}

QObject* EditJsContext::selectedObject()
{
  auto doc = ctx();
  if(!doc)
    return {};

  const auto& cur = doc->selectionStack.currentSelection();
  if(cur.empty())
    return ret(nullptr);

  return ret(*cur.begin());
}

QVariantList EditJsContext::selectedObjects()
{
  auto doc = ctx();
  if(!doc)
    return {};

  const auto& cur = doc->selectionStack.currentSelection();
  if(cur.empty())
    return {};

  QVariantList list;
  for(auto& c : cur)
    list.push_back(QVariant::fromValue(ret(const_cast<IdentifiedObjectAbstract*>(c.data()))));
  return list;
}

void EditJsContext::select(QObject* obj)
{
  obj = unwrap(obj);
  auto doc = ctx();
  if(!doc)
    return;

  auto identified = qobject_cast<IdentifiedObjectAbstract*>(obj);
  if(!identified)
    doc->selectionStack.deselect();
  else
    doc->selectionStack.pushNewSelection(Selection{identified});
}

void EditJsContext::select(QVariantList objs)
{
  auto doc = ctx();
  if(!doc)
    return;

  Selection sel;
  for(const auto& v : objs)
    if(auto obj = qobject_cast<IdentifiedObjectAbstract*>(unwrap(v.value<QObject*>())))
      sel.append(obj);

  doc->selectionStack.pushNewSelection(sel);
}

QObject* EditJsContext::documentPlugin(QString key)
{
  auto doc = ctx();
  if(!doc)
    return nullptr;

  auto uuid = key.toLatin1();
  if(uuid.length() != 36)
    return nullptr;
  auto uid = score::uuids::string_generator::compute(uuid.begin(), uuid.end());
  if(uid.is_nil())
    return nullptr;
  auto k = UuidKey<score::DocumentPluginFactory>{uid};
  for(auto* plug : doc->pluginModels())
  {
    if(auto p = qobject_cast<score::SerializableDocumentPlugin*>(plug))
    {
      if(p->concreteKey() == k)
      {
        return p;
      }
    }
  }
  return nullptr;
}
}
