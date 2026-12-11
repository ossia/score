#pragma once
#include <Process/ProcessFactory.hpp>

#include <score/plugins/UuidKey.hpp>

#include <rapidjson/document.h>

#include <QImage>
#include <QString>
#include <QStringList>

#include <score_plugin_library_export.h>

namespace Library
{
//! Snippets are timeline content saved as a .scenario file: the processes,
//! the boxes holding them and the cables between them. The process library
//! lists them under their own branch with this key, which no process has:
//! they are not created like a process but pasted, as their file is dropped.
inline constexpr Process::ProcessModelFactory::ConcreteKey snippetKey() noexcept
{
  return_uuid("7d4f3a2e-5b9c-4e61-a8d0-2c7e9f1b3a64");
}

//! The folder of the user library where snippets are saved.
inline constexpr const char* snippetsFolder() noexcept
{
  return "snippets";
}

inline constexpr const char* snippetSuffix() noexcept
{
  return "scenario";
}

//! What a snippet says about itself, besides its content: stored in its file
//! under the "Snippet" key, which pasting the content ignores.
struct SnippetInfo
{
  QString description;
  QStringList tags;
  QImage thumbnail;
  //! Union of the actual selected processes' port types. Older snippets do
  //! not record these, which is distinct from having no ports.
  std::optional<std::vector<Process::PortType>> inputs{}, outputs{};
};

//! The information of a snippet file's content; empty for a file without a
//! "Snippet" key. The thumbnail, the costly part, only when asked for.
SCORE_PLUGIN_LIBRARY_EXPORT
SnippetInfo readSnippetInfo(const QByteArray& json, bool thumbnail = true);

SCORE_PLUGIN_LIBRARY_EXPORT
SnippetInfo readSnippetInfoFile(const QString& path, bool thumbnail = true);

//! Sets the description of the snippet file at `path`, the rest of it as it
//! is. The whole file is written or, on failure, left as it was.
SCORE_PLUGIN_LIBRARY_EXPORT
bool writeSnippetDescription(const QString& path, const QString& description);

//! The snippet content `json` with `info` added to it.
SCORE_PLUGIN_LIBRARY_EXPORT
QByteArray withSnippetInfo(const QByteArray& json, const SnippetInfo& info);

//! Adds `info` to the snippet content `doc`, in place.
SCORE_PLUGIN_LIBRARY_EXPORT
void addSnippetInfo(rapidjson::Document& doc, const SnippetInfo& info);

//! What the library's search matches of a snippet besides its name.
SCORE_PLUGIN_LIBRARY_EXPORT
QString snippetSearchText(const SnippetInfo& info);
}
