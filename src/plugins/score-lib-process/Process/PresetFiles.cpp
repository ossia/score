#include <Process/ExternalFiles.hpp>
#include <Process/PresetFiles.hpp>
#include <Process/Process.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QObject>

namespace Process
{
std::vector<PresetFile>
presetFiles(const ProcessModel& proc, const score::PathRoots& roots)
{
  std::vector<PresetFile> files;
  ExternalFileMap map{[&](const ExternalFileRef& ref) -> QString {
    const bool script
        = ref.usage == FileUsage::Script || ref.usage == FileUsage::Origin;
    // Left: a plug-in, which the other computer has where it has it
    if(!ref.rewritable && !ref.directory && !script)
      return {};
    if(ref.path.isEmpty() || score::isRemoteUrl(ref.path))
      return {};
    const QString path = score::locateFilePath(ref.path, roots);
    if(!QDir::isAbsolutePath(path))
      return {};

    PresetFile f{
        .path = QDir::cleanPath(path),
        .kind = ref.kind,
        .directory = ref.directory || QFileInfo{path}.isDir(),
        .embedded = ref.usage == FileUsage::Origin,
        .relative = !score::pathInData(ref.path, roots),
        .written = ref.usage == FileUsage::Output,
        .missing = !QFileInfo::exists(path),
        .companions = ref.companions,
        .scriptCompanions = ref.scriptCompanions};
    if(const auto it
       = ossia::find_if(files, [&](const auto& o) { return o.path == f.path; });
       it == files.end())
    {
      files.push_back(std::move(f));
    }
    else
    {
      it->written |= f.written;
      it->relative |= f.relative;
      // One that only names it does not prevent another from having it
      it->embedded &= f.embedded;
      if(it->companions.empty())
        it->companions = std::move(f.companions);
      if(!it->scriptCompanions)
        it->scriptCompanions = std::move(f.scriptCompanions);
    }
    return {};
  }};

  // Only looked at: the mapper rewrites nothing
  const_cast<ProcessModel&>(proc).mapExternalFiles(map);
  for(auto* child : proc.findChildren<ProcessModel*>())
    child->mapExternalFiles(map);
  return files;
}

//! Calls `f` on the files that are neither with the preset nor in the library, for
//! what it is to have instead.
template <typename F>
static Preset rewriteFilesElsewhere(
    Preset preset, const QString& presetFile, const std::vector<PresetFile>& files,
    const score::PathRoots& roots, const F& f)
{
  const auto find = [&](const QString& path) -> const PresetFile* {
    const auto it
        = ossia::find_if(files, [&](const auto& o) { return o.path == path; });
    return it != files.end() && !it->written && !it->missing ? &*it : nullptr;
  };
  QStringList written;
  for(const auto& o : files)
    if(o.written)
      written.push_back(o.path);

  // Its program: not a value among others
  if(const auto path = score::pathInData(preset.key.effect, roots))
    if(const auto* const file = find(*path))
    {
      if(score::isUnderFolder(*path, QFileInfo{presetFile}.absolutePath()))
        preset.key.effect = score::presetPathTo(*path, presetFile);
      else if(!score::isUnderFolder(*path, roots.library))
        if(auto res = f(*file))
          preset.key.effect = std::move(*res);
    }

  // Where a path is not one for sure: these members only have files, or the value of
  // a control
  static constexpr std::string_view members[]{"String", "FilePath", "Source"};
  const bool anyRelative
      = ossia::any_of(files, [](const auto& o) { return o.relative; });
  const score::PathRoots library{.documentFile = {}, .library = roots.library};
  // Those in the folder of the preset are <PRESET>: paths after this
  preset.data = score::rewriteJsonStrings(
      score::relativizePresetPaths(preset.data, presetFile, roots, written),
      [&](const QString& s, std::string_view member) -> std::optional<QString> {
    auto path = score::pathInData(s, roots);
    bool relative = false;
    if(!path && anyRelative && !s.isEmpty() && !s.contains('\n')
       && !score::isPresetRelativePath(s) && ossia::contains(members, member))
    {
      path = QDir::cleanPath(score::locateFilePath(s, roots));
      relative = true;
    }
    const auto* const file = path ? find(*path) : nullptr;
    if(!file || (relative && !file->relative))
      return {};
    if(const QString inLibrary = score::relativizeFilePath(*path, library);
       score::isLibraryRelativePath(inLibrary))
      return inLibrary;
    return f(*file);
  });
  return preset;
}

PresetFilesElsewhere presetFilesElsewhere(
    const Preset& preset, const QString& presetFile,
    const std::vector<PresetFile>& files, const score::PathRoots& roots)
{
  PresetFilesElsewhere res;
  QStringList seen;
  rewriteFilesElsewhere(
      preset, presetFile, files, roots,
      [&](const PresetFile& f) -> std::optional<QString> {
    if(f.directory || f.embedded || seen.contains(f.path))
      return {};
    seen.push_back(f.path);
    res.count++;
    res.size += QFileInfo{f.path}.size();
    const QDir dir = QFileInfo{f.path}.dir();
    for(const QString& rel : f.allCompanions())
      if(const QFileInfo c{dir.filePath(rel)}; c.isFile())
        res.size += c.size();
    return {};
  });
  return res;
}

PresetCopies::~PresetCopies()
{
  for(const auto& file : std::as_const(m_files))
    QFile::remove(file);
  // Only if they are empty
  while(!m_folders.isEmpty())
    QDir{}.rmdir(m_folders.takeLast());
}

void PresetCopies::createFolder(const QString& folder)
{
  QStringList created;
  for(QString dir = QFileInfo{folder}.absoluteFilePath(); !QFileInfo::exists(dir);)
  {
    created.prepend(dir);
    const QString parent = QFileInfo{dir}.absolutePath();
    if(parent == dir)
      break;
    dir = parent;
  }
  m_folders += created;
  QDir{}.mkpath(folder);
}

bool PresetCopies::copy(const QString& source, const QString& destination, QString& error)
{
  createFolder(QFileInfo{destination}.absolutePath());
  if(!score::materializeFile(source, destination, score::CopyMode::Copy, error))
    return false;
  m_files.push_back(destination);
  return true;
}

void PresetCopies::keep() noexcept
{
  m_files.clear();
  m_folders.clear();
}

std::optional<Preset> storePresetFiles(
    const Preset& preset, const QString& presetFile,
    const std::vector<PresetFile>& files, PresetFileMode mode,
    const score::PathRoots& roots, PresetCopies& copies, QString& error)
{
  const QFileInfo target{presetFile};
  QString folder = QFileInfo{target.absolutePath()}.canonicalFilePath();
  if(folder.isEmpty())
    folder = target.absolutePath();
  score::FilePlacement placement{
      folder + '/' + score::sanitizeFileName(target.completeBaseName()),
      score::ConsolidateOptions{.useKindSubfolders = false}};

  const auto copy = [&](const PresetFile& f) -> std::optional<QString> {
    const auto companions = f.allCompanions();
    const auto placed = placement.place(f.path, f.kind, companions);
    const QDir from = QFileInfo{f.path}.dir();
    const QDir to = QFileInfo{placed.destination}.dir();
    for(const QString& rel : companions)
      if(!score::isContainedRelativePath(rel))
      {
        error = QObject::tr("%1 names %2, outside of its folder: they cannot be "
                            "copied together")
                    .arg(f.path, rel);
        return {};
      }

    if(!placed.reused && !placed.alreadyInProject)
    {
      if(!copies.copy(f.path, placed.destination, error))
        return {};
      for(const QString& rel : companions)
        if(const QString c = from.filePath(rel); QFileInfo{c}.isFile())
          if(!copies.copy(c, to.filePath(rel), error))
            return {};
    }
    return score::presetPathTo(placed.destination, presetFile);
  };

  bool ok = true;
  auto stored = rewriteFilesElsewhere(
      preset, presetFile, files, roots,
      [&](const PresetFile& f) -> std::optional<QString> {
    if(!ok)
      return {};
    // A folder is not copied: it can hold anything
    if(mode == PresetFileMode::Keep || f.directory || f.embedded)
      return score::presetPathTo(f.path, presetFile);
    auto path = copy(f);
    ok = path.has_value();
    return path;
  });
  if(!ok)
    return {};
  return stored;
}
}
