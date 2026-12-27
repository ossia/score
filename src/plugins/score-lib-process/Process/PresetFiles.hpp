#pragma once
#include <Process/Preset.hpp>

#include <score/tools/ProjectFiles.hpp>

#include <QString>
#include <QStringList>

#include <score_lib_process_export.h>

#include <functional>
#include <optional>
#include <vector>

namespace Process
{
class ProcessModel;

//! A file or folder a process uses, for the preset it is saved in.
struct PresetFile
{
  //! Absolute, cleaned
  QString path;
  score::FileKind kind{};
  bool directory{};
  //! The process holds its contents: named, and not copied
  bool embedded{};
  //! Typed relative to the project, without <PROJECT>:
  bool relative{};
  //! Written by the process, a recorder: its path stays that of the project
  bool written{};
  //! Not there when it was listed: left as it is
  bool missing{};
  //! See ExternalFileRef::companions, and scriptCompanions
  std::vector<QString> companions;
  std::function<std::vector<QString>()> scriptCompanions;

  std::vector<QString> allCompanions() const
  {
    return scriptCompanions ? scriptCompanions() : companions;
  }
};

//! What a preset does with the files that are neither in its folder nor in the
//! library.
enum class PresetFileMode
{
  Keep, //!< Names them where they are, relative to it
  Copy  //!< Has its own copies, in a folder of its name beside it
};

//! The files used by a process and by all that is in it: what a scenario, a nodal
//! box... holds.
SCORE_LIB_PROCESS_EXPORT
std::vector<PresetFile>
presetFiles(const ProcessModel& proc, const score::PathRoots& roots);

struct PresetFilesElsewhere
{
  int count{};
  qint64 size{};
};

//! Those that Copy would copy, of the files that a preset names.
SCORE_LIB_PROCESS_EXPORT
PresetFilesElsewhere presetFilesElsewhere(
    const Preset& preset, const QString& presetFile,
    const std::vector<PresetFile>& files, const score::PathRoots& roots);

//! What is created on disk for a preset, removed unless it is kept.
class SCORE_LIB_PROCESS_EXPORT PresetCopies
{
public:
  PresetCopies() = default;
  PresetCopies(const PresetCopies&) = delete;
  PresetCopies& operator=(const PresetCopies&) = delete;
  ~PresetCopies();

  void createFolder(const QString& folder);
  bool copy(const QString& source, const QString& destination, QString& error);
  void keep() noexcept;

private:
  QStringList m_files;
  QStringList m_folders;
};

//! A preset as it is to be written to `presetFile`, its files named for it. Nothing
//! if one could not be copied, `error` saying which.
SCORE_LIB_PROCESS_EXPORT
std::optional<Preset> storePresetFiles(
    const Preset& preset, const QString& presetFile,
    const std::vector<PresetFile>& files, PresetFileMode mode,
    const score::PathRoots& roots, PresetCopies& copies, QString& error);
}
