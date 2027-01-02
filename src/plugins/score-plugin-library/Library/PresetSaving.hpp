#pragma once
#include <Process/Preset.hpp>
#include <Process/PresetFiles.hpp>

#include <score/tools/ProjectFiles.hpp>

#include <QString>

#include <score_plugin_library_export.h>

#include <functional>
#include <optional>
#include <vector>

class QMimeData;
namespace Process
{
class ProcessModel;
}

namespace Library
{
//! A preset that is in no file yet
struct NewPreset
{
  //! Its paths are those of the document of `roots`
  Process::Preset preset;
  //! Where to write it, in a file of its name. It may not exist yet.
  QString folder;
  //! See Process::presetFiles
  std::vector<Process::PresetFile> files;
  score::PathRoots roots;
};

//! Whether saving it asks what to do with its files: some are neither beside it nor
//! in the library, and the settings say to ask. Nothing is asked without a user to
//! answer, a script for instance: they are kept where they are.
SCORE_PLUGIN_LIBRARY_EXPORT bool asksAboutFiles(const NewPreset& preset);

//! Writes it, and what is copied with it. Returns it as the library reads it, with the
//! name of its file unless that could not have the one of the preset. Nothing is
//! written if the user cancels, or if a file cannot be, which is told.
SCORE_PLUGIN_LIBRARY_EXPORT
std::optional<Process::Preset> saveNewPreset(const NewPreset& preset);

//! The same for one that is dropped: `done` is called with it. A question waits for
//! the end of the drag. False if it was not saved.
SCORE_PLUGIN_LIBRARY_EXPORT
bool saveDroppedPreset(
    NewPreset preset, std::function<void(const Process::Preset&)> done);

//! Content saved from a score, that is in no file yet: a snippet, a layer
struct NewContent
{
  //! A JSON object. Its paths are those of the document of `roots`.
  QByteArray json;
  //! Where to write it
  QString file;
  //! The user named it: its folder is made, and a file that is there replaced. Else this
  //! one has another name, in a folder that has to exist.
  bool named{};
  std::vector<Process::PresetFile> files;
  score::PathRoots roots;
};

//! As saveNewPreset, the settings are the same: see Process::storeContentFiles for the
//! difference. Returns the file written.
SCORE_PLUGIN_LIBRARY_EXPORT
std::optional<QString> saveNewContent(const NewContent& content);

//! The same for one that is dropped, whose question waits for the end of the drag.
//! False if it was not saved.
SCORE_PLUGIN_LIBRARY_EXPORT
bool saveDroppedContent(NewContent content);

//! The data of PresetItemModel::newPresetMime
SCORE_PLUGIN_LIBRARY_EXPORT
QByteArray newPresetData(const Process::ProcessModel& proc);

//! The process of the current document that is dragged by its preset button, or that
//! the new preset dragged was made from
SCORE_PLUGIN_LIBRARY_EXPORT
const Process::ProcessModel* draggedProcess(const QMimeData& mime);
}
