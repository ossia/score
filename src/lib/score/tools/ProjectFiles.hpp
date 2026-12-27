#pragma once
#include <QHash>
#include <QSet>
#include <QString>
#include <QStringList>

#include <score_lib_base_export.h>

#include <functional>
#include <optional>
#include <string_view>
#include <vector>

namespace score
{
struct DocumentContext;

//! Category of an external file referenced by a document.
//! Drives the sub-folder a collected file is copied into.
enum class FileKind
{
  Unknown,
  Audio,
  Video,
  Image,
  Midi,
  Model3D,
  Shader,
  Script,
  Data,
  Folder,
  Plugin
};

//! Guess a file's kind from its extension. Never fails: unknown extensions
//! map to FileKind::Unknown.
SCORE_LIB_BASE_EXPORT
FileKind guessFileKind(const QString& path) noexcept;

//! Name of the project sub-folder collected files of that kind go into.
SCORE_LIB_BASE_EXPORT
QString mediaSubfolder(FileKind k) noexcept;

//! The two roots against which a document path is resolved.
//! Passing them explicitly (instead of a DocumentContext) is what lets the
//! path math be exercised without an application, and lets "save as" resolve
//! against the old folder while relativizing against the new one.
struct SCORE_LIB_BASE_EXPORT PathRoots
{
  //! Absolute path of the document *file* (not its folder). Empty, or a bare
  //! name such as "Untitled.xyz", for a never-saved document: then nothing is
  //! project-relative.
  QString documentFile;
  //! Absolute path of the user library root. May be empty.
  QString library;

  //! Absolute path of the folder holding the document.
  QString documentFolder() const noexcept;
};

//! Where a file / folder picker should open for a control whose current
//! value is @p current (absolute, document-relative, <PROJECT>: or
//! <LIBRARY>:-prefixed, or empty). In order: the folder of the current file
//! (or the current folder itself) if it exists, the document's folder, the
//! library, the user's documents folder, the working directory - the first
//! one that exists. Never empty.
SCORE_LIB_BASE_EXPORT
QString pickerStartFolder(
    const QString& current, const PathRoots& roots, const QString& userDocuments,
    const QString& workingDir) noexcept;

//! Roots of a live document.
SCORE_LIB_BASE_EXPORT
PathRoots pathRoots(const score::DocumentContext& ctx) noexcept;

//! Roots available outside of any document: the user library only.
SCORE_LIB_BASE_EXPORT
PathRoots pathRoots() noexcept;

//! Resolve a stored path (absolute, document-relative, <PROJECT>: or
//! <LIBRARY>:-prefixed) into an absolute one. A <PRESET>: path has nothing to
//! resolve against here and is returned as it is.
SCORE_LIB_BASE_EXPORT
QString locateFilePath(const QString& filename, const PathRoots& roots) noexcept;

//! Turn an absolute path into a <PROJECT>: / <LIBRARY>: one when it lives
//! under one of the roots. Paths that are already prefixed, or that live
//! elsewhere, come back unchanged.
SCORE_LIB_BASE_EXPORT
QString relativizeFilePath(const QString& filename, const PathRoots& roots) noexcept;

//! True when `path` is `folder` itself or lives below it. Both must be
//! absolute. Used as the containment guard by everything that writes or
//! deletes inside a project.
SCORE_LIB_BASE_EXPORT
bool isUnderFolder(const QString& path, const QString& folder) noexcept;

//! True if the reference is a remote stream rather than anything on disk:
//! rtsp://, udp://, srt://, http://... Such a reference cannot be located,
//! collected or relinked, and must not be reported as a missing file.
//! file:// is deliberately not remote -- it still names a local path.
SCORE_LIB_BASE_EXPORT
bool isRemoteUrl(const QString& path) noexcept;

//! True when `relative` names something inside the folder it is relative to:
//! not absolute, and not climbing out of it with "..".
SCORE_LIB_BASE_EXPORT
bool isContainedRelativePath(const QString& relative) noexcept;

//! True if the path is one of the tokens score understands as a root.
SCORE_LIB_BASE_EXPORT
bool isProjectRelativePath(const QString& path) noexcept;
SCORE_LIB_BASE_EXPORT
bool isLibraryRelativePath(const QString& path) noexcept;
//! <PRESET>: names a file relative to the folder of the preset file (.scp)
//! that stores it, so that a preset can ship with the sounds, images or
//! folders it uses next to it. It only exists in preset files: the data is
//! rewritten with resolvePresetPaths when it is read and with
//! relativizePresetPaths when it is written, and locateFilePath leaves such a
//! path as it is.
SCORE_LIB_BASE_EXPORT
bool isPresetRelativePath(const QString& path) noexcept;

//! A preset's data as read from `presetFile`: each JSON string in it, at any
//! depth, that is a <PRESET>: path becomes the file it names, as a <LIBRARY>:
//! path when that file is under `roots.library` and as an absolute one
//! otherwise. Only `roots.library` is used. Data with no such string, or that
//! is not JSON, comes back as it was, byte for byte. `absolute` gets those that
//! became absolute.
SCORE_LIB_BASE_EXPORT
QByteArray resolvePresetPaths(
    const QByteArray& data, const QString& presetFile, const PathRoots& roots,
    QStringList* absolute = nullptr) noexcept;
//! Same, with the user library of the application settings.
SCORE_LIB_BASE_EXPORT
QByteArray resolvePresetPaths(
    const QByteArray& data, const QString& presetFile,
    QStringList* absolute = nullptr) noexcept;

//! A preset's data as it is to be written to `presetFile`: each JSON string in
//! it, at any depth, that is an absolute, <PROJECT>: or <LIBRARY>: path
//! (resolved against `roots`) naming a file or folder that exists in the
//! preset file's folder or below it becomes a <PRESET>: path, with forward
//! slashes; the folder itself is "<PRESET>:.". A symbolic link counts as in
//! the folder when either the path that names it or its target is.
//! Everything else is kept, and data in which nothing changes, or that is not
//! JSON, comes back byte for byte. The files of `except`, absolute, are kept too.
SCORE_LIB_BASE_EXPORT
QByteArray relativizePresetPaths(
    const QByteArray& data, const QString& presetFile, const PathRoots& roots,
    const QStringList& except = {}) noexcept;

//! The data of objects copied from the project of `from`, for that of `to`: each JSON
//! string in it, at any depth, that is a <PROJECT>: path names the same file. Data
//! with none, or that is not JSON, comes back byte for byte.
SCORE_LIB_BASE_EXPORT
QByteArray moveProjectPaths(
    const QByteArray& data, const PathRoots& from, const PathRoots& to) noexcept;

//! The file or folder a string of a preset or document names, if it is a path for
//! sure: absolute, <PROJECT>: or <LIBRARY>:. Cleaned, whether or not it exists.
SCORE_LIB_BASE_EXPORT
std::optional<QString> pathInData(const QString& s, const PathRoots& roots) noexcept;

//! `data` with each of its JSON strings, at any depth, for which `f` gives another
//! one. The second argument is the name of the member that has it, itself or in a
//! list. Byte for byte if none is, or if it is not JSON.
SCORE_LIB_BASE_EXPORT
QByteArray rewriteJsonStrings(
    const QByteArray& data,
    const std::function<std::optional<QString>(const QString&, std::string_view)>& f);

//! The way from a folder to a file, with "..": both absolute, with forward slashes.
//! None from one Windows drive or network share to another.
SCORE_LIB_BASE_EXPORT
std::optional<QString>
relativePath(const QString& path, const QString& folder) noexcept;

//! The file a <PRESET>: path of `presetFile` names: absolute. None if it is no such
//! path.
SCORE_LIB_BASE_EXPORT
std::optional<QString>
resolvePresetPath(const QString& path, const QString& presetFile) noexcept;

//! `path` as a preset stored in `presetFile` names it, wherever it is; the
//! absolute path itself when there is no way from one to the other.
SCORE_LIB_BASE_EXPORT
QString presetPathTo(const QString& path, const QString& presetFile) noexcept;

//! Rewrite `name` into something creatable on every filesystem score runs on:
//! no reserved characters, no Windows device names, no trailing dot or space,
//! and short enough to survive a deep destination folder.
//! Any directory part is dropped: the result is a single path component.
SCORE_LIB_BASE_EXPORT
QString sanitizeFileName(const QString& name) noexcept;

//! Byte-exact comparison. Two paths pointing at the same file compare equal
//! without being read.
SCORE_LIB_BASE_EXPORT
bool sameFileContents(const QString& lhs, const QString& rhs) noexcept;

//! How a collected file is materialized in the project folder.
enum class CopyMode
{
  Copy,     //!< An independent copy. The only mode that survives archiving.
  Symlink,  //!< A symbolic link to the original. Cheap, but not portable.
  Hardlink  //!< A hard link. Same filesystem only.
};

struct SCORE_LIB_BASE_EXPORT ConsolidateOptions
{
  CopyMode mode = CopyMode::Copy;

  //! Also collect files that resolve through the user library (<LIBRARY>:).
  //! Off by default: the library is expected to be installed on the target
  //! machine, and collecting it can mean gigabytes of shared content.
  bool collectLibraryFiles = false;

  //! Group collected files per kind (Audio/, Video/, Images/...) rather than
  //! dropping everything next to the document.
  bool useKindSubfolders = true;

  //! Keep the name of the source's parent folder as an extra level, so that
  //! e.g. Kicks/kick.wav and Snares/kick.wav stay distinguishable by name.
  bool keepSourceFolderName = false;
};

/**
 * @brief Decides where each source file goes inside a project folder.
 *
 * Two properties matter and are both enforced here:
 *
 * - a source referenced N times is placed once (the same destination comes
 *   back for every reference), and
 * - two *different* sources never end up claiming the same destination, even
 *   when they share a file name, and even on a case-insensitive filesystem.
 *
 * A destination that already holds a byte-identical file is reused instead of
 * being duplicated, which is what makes running a consolidation twice a no-op.
 */
class SCORE_LIB_BASE_EXPORT FilePlacement
{
public:
  explicit FilePlacement(QString projectFolder, ConsolidateOptions opts = {}) noexcept;

  struct Placement
  {
    //! Absolute destination path.
    QString destination;
    //! The source already lives inside the project folder: nothing to copy.
    bool alreadyInProject{};
    //! The destination already holds this exact content, or this source was
    //! already placed: nothing to copy.
    bool reused{};
  };

  /**
   * `companions` are files the source names relative to its own folder (a
   * drumkit's samples). Such a source gets a folder of its own, named after
   * the one it comes from, where the companions keep their relative paths.
   * An existing folder is only reused when the source and every companion
   * found next to it are byte-identical to what it holds.
   */
  Placement place(
      const QString& absoluteSource, FileKind kind,
      const std::vector<QString>& companions = {});

  const QString& projectFolder() const noexcept { return m_root; }
  const ConsolidateOptions& options() const noexcept { return m_opts; }

private:
  QString subfolderFor(const QString& absoluteSource, FileKind kind) const;
  Placement placeWithCompanions(
      const QString& canonicalSource, FileKind kind,
      const std::vector<QString>& companions);

  QString m_root;
  QString m_canonicalRoot;
  ConsolidateOptions m_opts;
  QHash<QString, Placement> m_placed;
  //! Lower-cased destinations taken, files and companion folders alike.
  QSet<QString> m_claimed;
  //! Lower-cased folders single files were placed in: never handed to a
  //! source with companions, whose folder must hold nothing else.
  QSet<QString> m_fileFolders;
};

//! Create `destination` (and its parent folders) from `source` according to
//! `mode`. Returns false and fills `error` on failure; never overwrites an
//! existing destination.
SCORE_LIB_BASE_EXPORT
bool materializeFile(
    const QString& source, const QString& destination, CopyMode mode, QString& error);
}
