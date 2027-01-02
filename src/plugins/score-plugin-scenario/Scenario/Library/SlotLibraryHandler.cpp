#include <State/MessageListSerialization.hpp>

#include <Process/PresetFiles.hpp>
#include <Process/ProcessMimeSerialization.hpp>

#include <Scenario/Document/State/ItemModel/MessageItemModel.hpp>
#include <Scenario/Library/SlotLibraryHandler.hpp>
#include <Scenario/Library/Snippets.hpp>

#include <Library/FileSystemModel.hpp>
#include <Library/PresetFile.hpp>
#include <Library/PresetSaving.hpp>
#include <Library/ProcessesItemModel.hpp>
#include <Library/Snippet.hpp>
#include <Library/ProcessWidget.hpp>

#include <score/model/tree/TreeNodeSerialization.hpp>
#include <score/application/GUIApplicationContext.hpp>
#include <score/tools/File.hpp>
#include <score/tools/ProjectFiles.hpp>

#include <core/document/Document.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <QLabel>
#include <QMimeData>
#include <QPixmap>

#include <algorithm>

namespace Scenario
{

//! `json`, which is the contents of `data`, with the files it uses
static bool saveDropped(
    const rapidjson::Document& json, const QByteArray& data, const QDir& folder,
    const QString& name)
{
  Library::NewContent content{.json = data, .file = folder.absolutePath() + "/" + name};
  if(const auto* doc = score::GUIAppContext().docManager.currentDocument())
  {
    content.files = copiedFiles(json, doc->context());
    content.roots = score::pathRoots(doc->context());
  }
  return Library::saveDroppedContent(std::move(content));
}

bool SlotLibraryHandler::onDrop(
    const QMimeData& mime, int row, int column, const QDir& parent)
{
  if(!mime.hasFormat(score::mime::layerdata()))
    return false;
  if(mime.hasFormat(score::mime::processpreset()))
    return false; // it is handled in Library::PresetLibraryHandler{}

  auto json = readJson(mime.data(score::mime::layerdata()));
  if(!json.HasMember("Path") || !json.HasMember("Duration"))
    return false;

  auto basename = JsonValue{json["Process"]["Metadata"]["ScriptingName"]}.toString();
  if(basename.isEmpty())
    basename = "Process";

  json.RemoveMember("PID");
  return saveDropped(json, jsonToByteArray(json), parent, basename + ".layer");
}

QSet<QString> SlotLibraryHandler::acceptedMimeTypes() const noexcept
{
  return {score::mime::layerdata()};
}

QSet<QString> SlotLibraryHandler::acceptedFiles() const noexcept
{
  return {"layer"};
}

bool ScenarioLibraryHandler::onDrop(
    const QMimeData& mime, int row, int column, const QDir& parent)
{
  if(mime.hasFormat(score::mime::scenariodata()))
  {
    const auto obj = readJson(mime.data(score::mime::scenariodata()));
    if(!obj.IsObject())
      return false;
    const auto first = [&obj](const char* key) -> const rapidjson::Value* {
      const auto it = obj.FindMember(key);
      return it != obj.MemberEnd() && it->value.IsArray() && !it->value.Empty()
                 ? &it->value[0]
                 : nullptr;
    };
    const auto first_state = first("States");
    const auto first_interval = first("Intervals");
    if(!first_state && !first_interval)
      return false;

    // A cue only has messages
    const auto has_processes = [](const rapidjson::Value& state) {
      const auto it = state.FindMember("StateProcesses");
      return it != state.MemberEnd() && it->value.IsArray() && !it->value.Empty();
    };
    if(!first_interval && obj["States"].Size() == 1 && !has_processes(*first_state))
    {
      const auto& state = *first_state;

      // Go from a tree to a list
      const State::MessageList& flattened
          = flatten(JsonValue{state["Messages"]}.to<Process::MessageNode>());

      auto basename = JsonValue{state["Metadata"]["ScriptingName"]}.toString();
      QString filename
          = score::addUniqueSuffix(parent.absolutePath() + "/" + basename + ".cues");
      return Library::writePresetData(
          filename, score::marshall<JSONObject>(flattened).toByteArray());
    }
    else
    {
      const auto& named = first_interval ? *first_interval : *first_state;
      auto basename = JsonValue{named["Metadata"]["ScriptingName"]}.toString();

      return saveDropped(
          obj, mime.data(score::mime::scenariodata()), parent, basename + ".scenario");
    }
  }
  else if(mime.hasFormat(score::mime::messagelist()))
  {
    QString filename = score::addUniqueSuffix(parent.absolutePath() + "/Messages.cues");
    return Library::writePresetData(filename, mime.data(score::mime::messagelist()));
  }
  return false;
}

QSet<QString> ScenarioLibraryHandler::acceptedMimeTypes() const noexcept
{
  return {score::mime::scenariodata(), score::mime::messagelist()};
}

QSet<QString> ScenarioLibraryHandler::acceptedFiles() const noexcept
{
  return {"scenario", "cues"};
}

QStringList snippetCategories(std::string_view absoluteDir)
{
  const QStringList parts
      = QString::fromUtf8(absoluteDir.data(), absoluteDir.size())
            .split('/', Qt::SkipEmptyParts);
  const auto it = std::find(parts.rbegin(), parts.rend(), Library::snippetsFolder());
  if(it != parts.rend())
    return parts.mid(parts.size() - std::distance(parts.rbegin(), it));
  if(parts.isEmpty())
    return {};
  return {parts.back()};
}

void ScenarioLibraryHandler::setup(
    Library::ProcessesItemModel& model, const score::GUIApplicationContext& ctx)
{
  model.addContainer(
      Library::snippetKey(), QObject::tr("Snippets"),
      Process::getCategoryIcon(QStringLiteral("Snippets")));
}

std::optional<Library::ProcessEntry>
ScenarioLibraryHandler::scanPath(std::string_view path)
{
  return snippetEntry(path);
}

std::optional<Library::ProcessEntry> snippetEntry(std::string_view path)
{
  score::PathInfo info{path};
  const std::string suffix = std::string{"."} + Library::snippetSuffix();
  if(!info.fileName.ends_with(suffix))
    return std::nullopt;

  Library::ProcessData data;
  data.key = Library::snippetKey();
  data.prettyName
      = QString::fromUtf8(info.completeBaseName.data(), info.completeBaseName.size());
  data.customData
      = QString::fromUtf8(info.absoluteFilePath.data(), info.absoluteFilePath.size());
  // Its words, not its thumbnail: there may be many to scan
  data.searchText
      = Library::snippetSearchText(Library::readSnippetInfoFile(data.customData, false));
  return Library::ProcessEntry{
      data.key, snippetCategories(info.absolutePath), {std::move(data), {}}};
}

QWidget* ScenarioLibraryHandler::previewWidget(const QString& path, QWidget* parent) const noexcept
{
  if(!path.endsWith(QLatin1Char('.') + QLatin1String(Library::snippetSuffix())))
    return nullptr;
  const auto info = Library::readSnippetInfoFile(path);
  if(info.thumbnail.isNull())
    return nullptr;
  auto label = new QLabel{parent};
  label->setPixmap(QPixmap::fromImage(info.thumbnail));
  label->setAlignment(Qt::AlignCenter);
  return label;
}
}
