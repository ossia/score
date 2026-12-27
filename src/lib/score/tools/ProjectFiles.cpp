#include <score/tools/ProjectFiles.hpp>

#include <score/serialization/JSONParseFlags.hpp>
#include <score/tools/FileCompanions.hpp>

#include <core/document/Document.hpp>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QObject>
#include <QSettings>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/json.hpp>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <optional>
#include <type_traits>

namespace score
{
static const QString project_prefix = QStringLiteral("<PROJECT>:");
static const QString library_prefix = QStringLiteral("<LIBRARY>:");
static const QString preset_prefix = QStringLiteral("<PRESET>:");

bool isRemoteUrl(const QString& path) noexcept
{
  // Same rule the video decoder applies in urlIsLiveSource(): a scheme, then
  // "://", and anything but file. Kept deliberately narrow so a Windows drive
  // letter or a stray colon in a name is not mistaken for one.
  const int sep = path.indexOf(QStringLiteral("://"));
  if(sep <= 0)
    return false;

  for(int i = 0; i < sep; i++)
  {
    const QChar c = path[i];
    if(!c.isLetterOrNumber() && c != '+' && c != '-' && c != '.')
      return false;
  }

  return path.left(sep).compare(QStringLiteral("file"), Qt::CaseInsensitive) != 0;
}

bool isContainedRelativePath(const QString& relative) noexcept
{
  if(relative.isEmpty() || QDir::isAbsolutePath(relative))
    return false;

  const QString clean = QDir::cleanPath(QString{relative}.replace('\\', '/'));
  return clean != QStringLiteral(".") && clean != QStringLiteral("..")
         && !clean.startsWith(QStringLiteral("../"));
}

bool isProjectRelativePath(const QString& path) noexcept
{
  return path.startsWith(project_prefix);
}

bool isLibraryRelativePath(const QString& path) noexcept
{
  return path.startsWith(library_prefix);
}

bool isPresetRelativePath(const QString& path) noexcept
{
  return path.startsWith(preset_prefix);
}

FileKind guessFileKind(const QString& path) noexcept
{
  const QString ext = QFileInfo{path}.suffix().toLower();
  if(ext.isEmpty())
    return FileKind::Unknown;

  static const QSet<QString> audio{"wav", "aif",  "aiff", "aifc", "caf", "flac", "ogg",
                                   "oga", "opus", "mp3",  "m4a",  "aac", "wv",   "ape",
                                   "caf", "w64",  "rf64", "au",   "snd", "mp2",  "wma",
                                   "voc", "iff",  "8svx", "sf2",  "sfz", "mpc"};
  static const QSet<QString> video{
      "mp4", "mov", "avi", "mkv", "webm", "mpg", "mpeg", "m4v",
      "wmv", "flv", "ogv", "mxf", "dv",   "m2v", "mts",  "vob"};
  static const QSet<QString> image{
      "png", "jpg", "jpeg", "bmp", "tga", "tif", "tiff", "gif", "webp",
      "exr", "hdr", "dds",  "ppm", "pgm", "pbm", "svg",  "qoi", "ico"};
  static const QSet<QString> midi{"mid", "midi", "smf"};
  static const QSet<QString> model3d{
      "obj", "ply", "stl", "gltf", "glb", "fbx", "dae", "3ds", "pcd", "las", "laz"};
  static const QSet<QString> shader{
      "frag", "vert", "glsl", "fs", "vs", "isf", "comp", "shader", "vsa", "csf"};
  static const QSet<QString> script{
      "js", "mjs", "qml", "pd", "py", "lua", "dsp", "jsfx", "sh", "cpp", "hpp", "c", "h"};
  static const QSet<QString> data{
      "json", "jsonl", "ndjson", "xml", "csv", "tsv", "txt", "yaml", "yml", "h5", "hdf5",
      "npy",  "sofa", "ttf", "otf", "srt", "gdtf", "ies", "mtl"};

  if(audio.contains(ext))
    return FileKind::Audio;
  if(video.contains(ext))
    return FileKind::Video;
  if(image.contains(ext))
    return FileKind::Image;
  if(midi.contains(ext))
    return FileKind::Midi;
  if(model3d.contains(ext))
    return FileKind::Model3D;
  if(shader.contains(ext))
    return FileKind::Shader;
  if(script.contains(ext))
    return FileKind::Script;
  if(data.contains(ext))
    return FileKind::Data;
  return FileKind::Unknown;
}

QString mediaSubfolder(FileKind k) noexcept
{
  switch(k)
  {
    case FileKind::Audio:
      return QStringLiteral("Audio");
    case FileKind::Video:
      return QStringLiteral("Video");
    case FileKind::Image:
      return QStringLiteral("Images");
    case FileKind::Midi:
      return QStringLiteral("Midi");
    case FileKind::Model3D:
      return QStringLiteral("Models");
    case FileKind::Shader:
      return QStringLiteral("Shaders");
    case FileKind::Script:
      return QStringLiteral("Scripts");
    case FileKind::Data:
      return QStringLiteral("Data");
    case FileKind::Folder:
      return QStringLiteral("Folders");
    case FileKind::Plugin:
      return QStringLiteral("Plugins");
    case FileKind::Unknown:
    default:
      return QStringLiteral("Files");
  }
}

QString PathRoots::documentFolder() const noexcept
{
  if(documentFile.isEmpty())
    return {};

  const QFileInfo fi{documentFile};
  if(fi.exists())
  {
    // Beware: canonicalPath() does not return an empty string for a file that
    // does not exist -- it returns ".", which would silently anchor every
    // project-relative path to the current working directory.
    if(const auto p = fi.canonicalPath(); !p.isEmpty() && p != QStringLiteral("."))
      return p;
  }

  // A document never saved anywhere is named "Untitled.xyz", without a folder.
  // Anchoring that to the working directory would make everything below it
  // project-relative -- and point elsewhere once the document is saved.
  if(fi.isRelative())
    return {};

  // The document has not been written yet, or is being saved somewhere else:
  // use the lexical parent, resolved if that folder already exists so the
  // result still compares equal to a canonical media path.
  const QString parent = fi.absolutePath();
  if(const auto c = QFileInfo{parent}.canonicalFilePath(); !c.isEmpty())
    return c;
  return parent;
}

PathRoots pathRoots() noexcept
{
  PathRoots r;
  QSettings set;
  if(auto lib = set.value("Library/RootPath").toString(); QDir{lib}.exists())
    r.library = QFileInfo{lib}.canonicalFilePath();
  return r;
}

PathRoots pathRoots(const score::DocumentContext& ctx) noexcept
{
  PathRoots r = pathRoots();
  r.documentFile = ctx.document.metadata().fileName();
  return r;
}

QString locateFilePath(const QString& filename, const PathRoots& roots) noexcept
{
  if(filename.isEmpty())
    return {};

  // Only meaningful next to the preset file it was read from: anchoring it to
  // the document folder would name a file that has nothing to do with it.
  if(isPresetRelativePath(filename))
    return filename;

  QString path = filename;
  if(isProjectRelativePath(filename))
  {
    const auto folder = roots.documentFolder();
    path.replace(project_prefix, folder.isEmpty() ? QString{} : folder + "/");
  }
  else if(isLibraryRelativePath(filename))
  {
    if(roots.library.isEmpty())
    {
      // Nothing to resolve against: stripping the prefix is all that can be
      // done, and the remainder must be handed back verbatim. It must NOT go
      // through absoluteFilePath() below -- on Windows "/x.fs" is not absolute
      // in Qt's sense (no drive letter), so it would be anchored and come back
      // as "//x.fs", a UNC share pointing at a host named "x.fs".
      return filename.mid(library_prefix.size());
    }
    path.replace(library_prefix, roots.library + "/");
  }
  else if(!QFileInfo{filename}.isAbsolute())
  {
    const auto folder = roots.documentFolder();
    if(folder.isEmpty())
      return QFileInfo{filename}.absoluteFilePath();

    path = folder;
    if(!path.endsWith('/'))
      path += '/';
    path += filename;
  }

  // A path that is already absolute needs no anchoring, and must not be sent
  // through absoluteFilePath() on Windows: a rooted path carrying no drive
  // letter comes back with its leading slash doubled -- "/x.fs" becomes
  // "//x.fs" and "/elsewhere/x.wav" becomes "//elsewhere/x.wav". On Windows a
  // leading "//" is a UNC share, so score would go looking for a host named
  // "x.fs" and can block on a network timeout rather than failing to find a
  // local file. cleanPath() normalises separators and "." / ".."
  // without inventing an anchor, and leaves a genuine UNC path alone.
  if(QFileInfo{path}.isAbsolute())
    return QDir::cleanPath(path);

  return QFileInfo{path}.absoluteFilePath();
}

bool isUnderFolder(const QString& path, const QString& root) noexcept
{
  if(root.isEmpty() || path.isEmpty())
    return false;

#if defined(_WIN32)
  constexpr auto cs = Qt::CaseInsensitive;
#else
  constexpr auto cs = Qt::CaseSensitive;
#endif

  if(!path.startsWith(root, cs))
    return false;

  // "/home/me/projA" must not match "/home/me/projAB/x.wav".
  if(path.size() == root.size())
    return true;
  return path[root.size()] == QChar('/') || root.endsWith('/');
}

QString relativizeFilePath(const QString& filename, const PathRoots& roots) noexcept
{
  if(filename.isEmpty())
    return filename;
  if(isProjectRelativePath(filename) || isLibraryRelativePath(filename))
    return filename;

  const QFileInfo info{filename};
  if(!info.isAbsolute())
    return filename;

  // Resolve symlinks so that the comparison matches documentFolder(), which is
  // canonical too. A file that does not exist yet keeps its lexical path.
  QString path = info.canonicalFilePath();
  if(path.isEmpty())
    path = filename;

  // -> QString, not auto: with QT_USE_QSTRINGBUILDER `prefix + out` is an
  // expression template holding references to these locals.
  const auto strip = [&](const QString& root, const QString& prefix) -> QString {
    QString out = path.mid(root.size());
    while(out.startsWith('/'))
      out.remove(0, 1);
    return prefix + out;
  };

  if(const auto folder = roots.documentFolder(); isUnderFolder(path, folder))
    return strip(folder, project_prefix);
  if(isUnderFolder(path, roots.library))
    return strip(roots.library, library_prefix);

  // Under no root: returned as given, symlinks unresolved.
  return filename;
}

namespace
{
//! Calls `f` on every string of `v`, at any depth, and replaces the ones for
//! which it returns a value. Object keys are names, not values: left alone.
template <typename F>
bool rewriteJsonStrings(
    rapidjson::Value& v, rapidjson::Document::AllocatorType& alloc, const F& f,
    std::string_view member = {})
{
  bool changed = false;
  if(v.IsString())
  {
    const auto s = QString::fromUtf8(v.GetString(), qsizetype(v.GetStringLength()));
    std::optional<QString> res;
    if constexpr(std::is_invocable_v<F, const QString&, std::string_view>)
      res = f(s, member);
    else
      res = f(s);
    if(res)
    {
      const QByteArray utf8 = res->toUtf8();
      v.SetString(utf8.constData(), rapidjson::SizeType(utf8.size()), alloc);
      changed = true;
    }
  }
  else if(v.IsArray())
  {
    for(auto& e : v.GetArray())
      changed |= rewriteJsonStrings(e, alloc, f, member);
  }
  else if(v.IsObject())
  {
    for(auto& m : v.GetObject())
      changed |= rewriteJsonStrings(
          m.value, alloc, f, {m.name.GetString(), m.name.GetStringLength()});
  }
  return changed;
}

//! `data` with its strings rewritten by `f`, in the format score writes JSON
//! in (the writer of JSONReader, which saves a process's controls); `data`
//! itself, unparsed and unwritten, when `f` changes nothing.
template <typename F>
QByteArray rewriteStrings(const QByteArray& data, const F& f)
{
  rapidjson::Document doc;
  doc.Parse<score::jsonParseFlags>(data.constData(), std::size_t(data.size()));
  if(doc.HasParseError())
    return data;

  if(!rewriteJsonStrings(doc, doc.GetAllocator(), f))
    return data;

  rapidjson::StringBuffer buf;
  ossia::json_writer w{buf};
  doc.Accept(w);
  return QByteArray(buf.GetString(), qsizetype(buf.GetSize()));
}

//! The folder of a preset file, lexically and with its links resolved: what
//! lies below either of them is in it.
struct PresetFolder
{
  QString lexical;
  QString canonical;

  explicit PresetFolder(const QString& presetFile)
      : lexical{QDir::cleanPath(QFileInfo{presetFile}.absolutePath())}
      , canonical{QFileInfo{lexical}.canonicalFilePath()}
  {
    if(canonical.isEmpty())
      canonical = lexical;
  }
};
}

static QString fileOfPresetPath(const QString& path, const PresetFolder& folder)
{
  // Written with forward slashes; a file edited by hand on Windows may not be.
  const QString rest = path.mid(preset_prefix.size()).replace('\\', '/');
  return QDir::cleanPath(folder.canonical + '/' + rest);
}

std::optional<QString>
resolvePresetPath(const QString& path, const QString& presetFile) noexcept
{
  if(presetFile.isEmpty() || !isPresetRelativePath(path))
    return {};
  return fileOfPresetPath(path, PresetFolder{presetFile});
}

QByteArray resolvePresetPaths(
    const QByteArray& data, const QString& presetFile, const PathRoots& roots,
    QStringList* absolute) noexcept
{
  // Most presets have none: no need to parse them.
  if(presetFile.isEmpty() || !data.contains(preset_prefix.toUtf8()))
    return data;

  const PresetFolder folder{presetFile};
  const PathRoots library{.documentFile = {}, .library = roots.library};
  return rewriteStrings(data, [&](const QString& s) -> std::optional<QString> {
    if(!isPresetRelativePath(s))
      return {};
    const QString path = relativizeFilePath(fileOfPresetPath(s, folder), library);
    if(absolute && !isLibraryRelativePath(path))
      absolute->push_back(path);
    return path;
  });
}

QByteArray resolvePresetPaths(
    const QByteArray& data, const QString& presetFile, QStringList* absolute) noexcept
{
  if(!data.contains(preset_prefix.toUtf8()))
    return data;
  return resolvePresetPaths(data, presetFile, pathRoots(), absolute);
}

QByteArray moveProjectPaths(
    const QByteArray& data, const PathRoots& from, const PathRoots& to) noexcept
{
  if(!data.contains(project_prefix.toUtf8()) || from.documentFolder().isEmpty()
     || from.documentFolder() == to.documentFolder())
    return data;
  return rewriteStrings(data, [&](const QString& s) -> std::optional<QString> {
    if(!isProjectRelativePath(s))
      return {};
    return relativizeFilePath(locateFilePath(s, from), to);
  });
}

std::optional<QString> pathInData(const QString& s, const PathRoots& roots) noexcept
{
  // A bare word ("kick", a script's name) is a value, even if a file of that
  // name happens to sit next to the preset. A script's source has line breaks:
  // not a path either, and not worth asking the file system about.
  if(s.isEmpty() || s.size() > 4096 || s.contains('\n'))
    return {};
  if(!isProjectRelativePath(s) && !isLibraryRelativePath(s) && !QDir::isAbsolutePath(s))
    return {};
  if(isRemoteUrl(s))
    return {};
  // Of no project: not a file of the working directory
  if(isProjectRelativePath(s) && roots.documentFolder().isEmpty())
    return {};

  const QString path = locateFilePath(s, roots);
  if(path.isEmpty() || !QDir::isAbsolutePath(path))
    return {};
  return QDir::cleanPath(path);
}

QByteArray rewriteJsonStrings(
    const QByteArray& data,
    const std::function<std::optional<QString>(const QString&, std::string_view)>& f)
{
  return rewriteStrings(data, f);
}

std::optional<QString> relativePath(const QString& path, const QString& folder) noexcept
{
  // What a path cannot leave with "..": a drive ("C:"), a share ("//server/share")
  const auto split = [](const QString& p) {
    std::pair<QString, QStringList> r;
    r.second = p.split('/', Qt::SkipEmptyParts);
    qsizetype root = 0;
    if(p.startsWith(QStringLiteral("//")))
      root = std::min<qsizetype>(2, r.second.size());
    else if(p.size() >= 2 && p[1] == ':' && p[0].isLetter())
      root = 1;
    r.first = r.second.mid(0, root).join('/').toLower();
    r.second.remove(0, root);
    return r;
  };

  const auto [toRoot, to] = split(path);
  const auto [fromRoot, from] = split(folder);
  if(toRoot != fromRoot)
    return {};

  const auto [a, b] = std::mismatch(to.begin(), to.end(), from.begin(), from.end());
  QStringList out(std::distance(b, from.end()), QStringLiteral(".."));
  out.append(QStringList(a, to.end()));
  return out.isEmpty() ? QStringLiteral(".") : out.join('/');
}

QString presetPathTo(const QString& path, const QString& presetFile) noexcept
{
  // From the folder resolvePresetPaths starts from
  const auto rel = relativePath(path, PresetFolder{presetFile}.canonical);
  return rel ? QString{preset_prefix + *rel} : path;
}

QByteArray relativizePresetPaths(
    const QByteArray& data, const QString& presetFile, const PathRoots& roots,
    const QStringList& except) noexcept
{
  if(presetFile.isEmpty())
    return data;

  const PresetFolder folder{presetFile};
  const auto relative = [](const QString& path, const QString& root) -> QString {
    QString out = path.mid(root.size());
    while(out.startsWith('/'))
      out.remove(0, 1);
    return preset_prefix + (out.isEmpty() ? QStringLiteral(".") : out);
  };

  return rewriteStrings(data, [&](const QString& s) -> std::optional<QString> {
    // cleanPath has removed any "..": a path that climbs out of the folder
    // is not in it.
    const auto path = pathInData(s, roots);
    if(!path || except.contains(*path))
      return {};
    const QString& lexical = *path;
    const QFileInfo info{lexical};
    if(!info.exists())
      return {};

    if(isUnderFolder(lexical, folder.lexical))
      return relative(lexical, folder.lexical);
    if(const QString canonical = info.canonicalFilePath();
       !canonical.isEmpty() && isUnderFolder(canonical, folder.canonical))
      return relative(canonical, folder.canonical);
    return {};
  });
}

QString sanitizeFileName(const QString& name) noexcept
{
  // Drop any directory part, honouring both separators: a document authored on
  // Windows can carry "C:\media\kick.wav" on a Unix machine.
  QString n = name;
  if(const int i = std::max(n.lastIndexOf('/'), n.lastIndexOf('\\')); i >= 0)
    n = n.mid(i + 1);

  QString out;
  out.reserve(n.size());
  for(const QChar c : std::as_const(n))
  {
    const char16_t u = c.unicode();
    switch(u)
    {
      case u'<':
      case u'>':
      case u':':
      case u'"':
      case u'/':
      case u'\\':
      case u'|':
      case u'?':
      case u'*':
        out += QChar('_');
        continue;
      default:
        break;
    }
    out += (u < 0x20 || u == 0x7f) ? QChar('_') : c;
  }

  // Windows rejects a trailing dot or space outright.
  while(!out.isEmpty() && (out.endsWith('.') || out.endsWith(' ')))
    out.chop(1);
  while(out.startsWith(' '))
    out.remove(0, 1);

  if(out.isEmpty())
    return QStringLiteral("file");

  // Reserved DOS device names are unusable with or without an extension.
  static const QSet<QString> reserved{
      "con",  "prn",  "aux",  "nul",  "com1", "com2", "com3", "com4", "com5",
      "com6", "com7", "com8", "com9", "lpt1", "lpt2", "lpt3", "lpt4", "lpt5",
      "lpt6", "lpt7", "lpt8", "lpt9"};
  if(reserved.contains(out.section('.', 0, 0).toLower()))
    out.prepend('_');

  // Leave room for the project folder itself under the Windows 260-char limit.
  constexpr int max_len = 96;
  if(out.size() > max_len)
  {
    const int dot = out.lastIndexOf('.');
    QString suffix = (dot > 0 && out.size() - dot <= 12) ? out.mid(dot) : QString{};
    out.truncate(std::max(qsizetype(1), qsizetype(max_len) - suffix.size()));
    out += suffix;
  }

  return out;
}

bool sameFileContents(const QString& lhs, const QString& rhs) noexcept
{
  if(lhs == rhs)
    return true;

  const QFileInfo a{lhs}, b{rhs};
  if(!a.exists() || !b.exists())
    return false;
  if(a.size() != b.size())
    return false;
  if(const auto ca = a.canonicalFilePath();
     !ca.isEmpty() && ca == b.canonicalFilePath())
    return true;

  QFile fa{lhs}, fb{rhs};
  if(!fa.open(QIODevice::ReadOnly) || !fb.open(QIODevice::ReadOnly))
    return false;

  constexpr qint64 chunk = 64 * 1024;
  QByteArray ba(chunk, Qt::Uninitialized), bb(chunk, Qt::Uninitialized);
  for(;;)
  {
    const qint64 ra = fa.read(ba.data(), chunk);
    const qint64 rb = fb.read(bb.data(), chunk);
    if(ra != rb || ra < 0)
      return false;
    if(ra == 0)
      return true;
    if(std::memcmp(ba.constData(), bb.constData(), ra) != 0)
      return false;
  }
}

FilePlacement::FilePlacement(QString projectFolder, ConsolidateOptions opts) noexcept
    : m_root{std::move(projectFolder)}
    , m_opts{opts}
{
  while(m_root.size() > 1 && m_root.endsWith('/'))
    m_root.chop(1);

  m_canonicalRoot = QFileInfo{m_root}.canonicalFilePath();
  if(m_canonicalRoot.isEmpty())
    m_canonicalRoot = m_root; // does not exist yet: keep the lexical path
  else
    // Build destinations from the resolved root so that they compare equal to
    // the canonical paths relativizeFilePath() works with.
    m_root = m_canonicalRoot;
}

QString FilePlacement::subfolderFor(const QString& absoluteSource, FileKind kind) const
{
  QString sub;
  if(m_opts.useKindSubfolders)
    sub = mediaSubfolder(kind);

  if(m_opts.keepSourceFolderName)
  {
    const QString parent = QFileInfo{absoluteSource}.dir().dirName();
    if(!parent.isEmpty() && parent != QStringLiteral("."))
    {
      const QString clean = sanitizeFileName(parent);
      sub = sub.isEmpty() ? clean : sub + '/' + clean;
    }
  }
  return sub;
}

FilePlacement::Placement FilePlacement::place(
    const QString& absoluteSource, FileKind kind,
    const std::vector<QString>& companions)
{
  const QFileInfo src{absoluteSource};
  // Two links to one script can have different UIs and imports beside them.
  QString key = src.canonicalFilePath();
  if(key.isEmpty() || (kind == FileKind::Script && !companions.empty()))
    key = src.absoluteFilePath();

  if(const auto it = m_placed.constFind(key); it != m_placed.constEnd())
  {
    Placement p = *it;
    p.reused = true;
    return p;
  }

  Placement out;
  if(isUnderFolder(key, m_canonicalRoot))
  {
    // Already collected (or authored) in the project: leave it in place, which
    // is what makes a second consolidation a no-op.
    out.destination = key;
    out.alreadyInProject = true;
    m_placed.insert(key, out);
    m_claimed.insert(key.toLower());
    return out;
  }

  if(!companions.empty())
    return placeWithCompanions(key, kind, companions);

  const QString sub = subfolderFor(key, kind);
  const QString dir = sub.isEmpty() ? m_root : m_root + '/' + sub;
  const QString name = sanitizeFileName(src.fileName());
  m_fileFolders.insert(dir.toLower());

  const int dot = name.lastIndexOf('.');
  const QString stem = dot > 0 ? name.left(dot) : name;
  const QString suffix = dot > 0 ? name.mid(dot) : QString{};

  for(int i = 0;; ++i)
  {
    const QString candidate
        = i == 0 ? QString{dir + '/' + name}
                 : QString{dir + '/' + stem + QStringLiteral(" (%1)").arg(i) + suffix};

    if(m_claimed.contains(candidate.toLower()))
      continue;

    if(QFileInfo::exists(candidate))
    {
      // Re-use a byte-identical file rather than piling up "kick (1).wav".
      if(!sameFileContents(key, candidate))
        continue;
      out.reused = true;
    }

    out.destination = candidate;
    m_claimed.insert(candidate.toLower());
    m_placed.insert(key, out);
    return out;
  }
}

FilePlacement::Placement FilePlacement::placeWithCompanions(
    const QString& canonicalSource, FileKind kind,
    const std::vector<QString>& companions)
{
  const QFileInfo src{canonicalSource};
  const QDir sourceDir = src.dir();
  QString name = sanitizeFileName(src.fileName());
  detail::CompanionNames names{kind, src.fileName(), name};
  if(!names.sourceUi.isEmpty())
  {
    // Sanitizing the script can put either half on top of a literal import.
    // Move the pair together, never the import.
    const auto conflicts = [&](const QString& rel) {
      if(rel == names.sourceUi)
        return false;
      const QString first = rel.section('/', 0, 0);
      return first.compare(name, Qt::CaseInsensitive) == 0
             || first.compare(names.destinationUi, Qt::CaseInsensitive) == 0;
    };
    const QString stem = name.chopped(4);
    for(int i = 1; ossia::any_of(companions, conflicts); ++i)
    {
      name = stem + QStringLiteral(" (%1).qml").arg(i);
      names.destinationUi = detail::qmlUiPath(name);
    }
  }
  const QString folder = sanitizeFileName(
      sourceDir.isRoot() ? src.completeBaseName() : sourceDir.dirName());
  const QString base
      = m_opts.useKindSubfolders ? m_root + '/' + mediaSubfolder(kind) : m_root;

  const auto holdsTheSameFiles = [&](const QString& dir) {
    const auto matches = [&](const QString& from, const QString& to) {
      // A link out of the bundle will break when the originals go away.
      if(!names.sourceUi.isEmpty()
         && !isUnderFolder(QFileInfo{to}.canonicalFilePath(), dir))
        return false;
      return sameFileContents(from, to);
    };
    if(!matches(canonicalSource, dir + '/' + name))
      return false;
    // A previous copy with a UI is not a match for a script without one.
    if(!names.sourceUi.isEmpty() && !ossia::contains(companions, names.sourceUi)
       && QFileInfo::exists(dir + '/' + names.destinationUi))
      return false;
    for(const QString& rel : companions)
    {
      const QString from = sourceDir.filePath(rel);
      if(QFileInfo::exists(from)
         && !matches(from, dir + '/' + names.destinationFor(rel)))
        return false;
    }
    return true;
  };

  Placement out;
  for(int i = 0;; ++i)
  {
    const QString dir
        = base + '/'
          + (i == 0 ? folder : QString{folder + QStringLiteral(" (%1)").arg(i)});
    const QString claim = dir.toLower();
    if(m_claimed.contains(claim) || m_fileFolders.contains(claim))
      continue;

    if(QFileInfo::exists(dir))
    {
      if(!holdsTheSameFiles(dir))
        continue;
      out.reused = true;
    }

    out.destination = dir + '/' + name;
    m_claimed.insert(claim);
    m_placed.insert(canonicalSource, out);
    return out;
  }
}

static std::filesystem::path toStdPath(const QString& s)
{
#if defined(_WIN32)
  return std::filesystem::path{reinterpret_cast<const wchar_t*>(s.utf16())};
#else
  return std::filesystem::path{s.toStdString()};
#endif
}

bool materializeFile(
    const QString& source, const QString& destination, CopyMode mode, QString& error)
{
  const QFileInfo dst{destination};
  if(!QDir{}.mkpath(dst.absolutePath()))
  {
    error = QObject::tr("Could not create folder %1").arg(dst.absolutePath());
    return false;
  }

  if(QFileInfo::exists(destination))
  {
    error = QObject::tr("%1 already exists").arg(destination);
    return false;
  }

  std::error_code ec;
  switch(mode)
  {
    case CopyMode::Copy:
      if(!QFile::copy(source, destination))
      {
        error = QObject::tr("Could not copy %1 to %2").arg(source, destination);
        return false;
      }
      return true;

    case CopyMode::Symlink:
      // Not QFile::link: on Windows that writes a .lnk shortcut, which no
      // media decoder will ever open.
      std::filesystem::create_symlink(toStdPath(source), toStdPath(destination), ec);
      break;

    case CopyMode::Hardlink:
      std::filesystem::create_hard_link(toStdPath(source), toStdPath(destination), ec);
      break;
  }

  if(ec)
  {
    error = QObject::tr("Could not link %1 to %2: %3")
                .arg(source, destination, QString::fromStdString(ec.message()));
    return false;
  }
  return true;
}
}

namespace score
{
QString pickerStartFolder(
    const QString& current, const PathRoots& roots, const QString& userDocuments,
    const QString& workingDir) noexcept
{
  const auto existingDir = [](const QString& p) { return !p.isEmpty() && QDir{p}.exists(); };

  // Where the current file is, if it still is there
  if(!current.isEmpty())
  {
    const QFileInfo fi{locateFilePath(current, roots)};
    if(fi.isDir())
      return fi.absoluteFilePath();
    if(fi.exists())
      return fi.absolutePath();
  }

  if(const auto p = roots.documentFolder(); existingDir(p))
    return p;
  if(existingDir(roots.library))
    return roots.library;
  if(existingDir(userDocuments))
    return userDocuments;
  return workingDir;
}
}
