#pragma once
#include <Threedim/SceneEditor/ViewGeometry.hpp>

#include <ossia/dataflow/geometry_port.hpp>
#include <ossia/detail/hash_map.hpp>

#include <QDateTime>
#include <QObject>
#include <QString>
#include <QVector3D>

#include <memory>
#include <vector>

#include <verdigris>

namespace score
{
struct DocumentContext;
}
namespace Gfx::SceneEditor
{
//! What tells that a file was written again.
struct FileStamp
{
  qint64 size{-1};
  QDateTime modified;

  static FileStamp of(const QString& path);
  bool operator==(const FileStamp&) const = default;
};

//! A file as the Scene Editor uses it: the scene its parser made, and what
//! the 3D view draws for it.
struct LoadedAsset
{
  //! Null when the file could not be read or no parser takes it.
  std::shared_ptr<const ossia::scene_state> state;
  //! Bounds of everything in it, in the asset's own space. min > max: none.
  QVector3D boundsMin{1.f, 1.f, 1.f}, boundsMax{-1.f, -1.f, -1.f};
  //! What the shaded view draws: triangles, textures, points. Null with state.
  std::shared_ptr<const ViewGeometry> view;
  //! A thinned-out wireframe: pairs of points.
  std::vector<QVector3D> edges;
  //! The file as it was when it was read.
  FileStamp stamp;

  bool ok() const noexcept { return bool(state); }
  bool hasBounds() const noexcept { return boundsMin.x() <= boundsMax.x(); }
};

/**
 * The files the Asset nodes of a document name. Finding one asks the file
 * system where the document is: once per path here, not at every repaint.
 */
class AssetPaths
{
public:
  explicit AssetPaths(const score::DocumentContext& ctx)
      : m_context{ctx}
  {
  }
  //! The file, from the path a node stores: paths are kept relative to the
  //! document when the file is in its folder.
  QString operator()(const QString& stored);

private:
  const score::DocumentContext& m_context;
  //! Where the document was: the paths are found again when it is saved
  //! somewhere else.
  QString m_document;
  ossia::hash_map<QString, QString> m_files;
};

/**
 * The files of the Asset nodes, parsed once each, away from the GUI thread.
 * Used from the GUI thread only: get() answers at once with what is there,
 * starts the loading when nothing is, and changed() says when to ask again.
 *
 * It shares what is loaded and does not keep it: a file is let go when nobody
 * has it any more. The process whose nodes show a file keeps it (see Model);
 * whoever asks for one that no process shows has to keep what changed()
 * announces, or the next get() reads the file again.
 */
class AssetCache final : public QObject
{
  W_OBJECT(AssetCache)
public:
  static AssetCache& instance();

  //! Null while the file loads; afterwards an entry, whose state is null
  //! when the loading failed.
  std::shared_ptr<const LoadedAsset> get(const QString& path);
  //! Forgets a file, so that the next get() reads it again.
  void reload(const QString& path);
  //! The same, if the file was written since it was read.
  void reloadIfChanged(const QString& path);

  void changed(QString path) W_SIGNAL(changed, path);

  //! Reads and parses a file, on the calling thread.
  static std::shared_ptr<const LoadedAsset> load(const QString& path);
  //! Bounds, wireframe and view geometry of a scene, with the state itself.
  static std::shared_ptr<const LoadedAsset>
  describe(std::shared_ptr<const ossia::scene_state> state, FileStamp stamp = {});

  //! What turns the bytes of a file into a scene. The plug-in sets it to the
  //! Asset Loader's dispatch; tests set their own.
  using Parser = std::shared_ptr<const ossia::scene_state> (*)(
      std::string_view bytes, std::string_view filename);
  static void setParser(Parser p) noexcept;

private:
  AssetCache();
  struct Entry
  {
    std::weak_ptr<const LoadedAsset> asset;
    bool loading{};
  };
  ossia::hash_map<QString, Entry> m_assets;
};
}
