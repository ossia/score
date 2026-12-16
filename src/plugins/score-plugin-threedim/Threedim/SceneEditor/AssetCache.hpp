#pragma once
#include <Threedim/SceneEditor/ViewGeometry.hpp>

#include <ossia/dataflow/geometry_port.hpp>

#include <QObject>
#include <QString>
#include <QVector3D>

#include <map>
#include <memory>
#include <vector>

#include <verdigris>

namespace Gfx::SceneEditor
{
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

  bool ok() const noexcept { return bool(state); }
  bool hasBounds() const noexcept { return boundsMin.x() <= boundsMax.x(); }
};

/**
 * The files of the Asset nodes, parsed once each, away from the GUI thread.
 * Used from the GUI thread only: get() answers at once with what is there,
 * starts the loading when nothing is, and changed() says when to ask again.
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

  void changed(QString path) W_SIGNAL(changed, path);

  //! Reads and parses a file, on the calling thread.
  static std::shared_ptr<const LoadedAsset> load(const QString& path);
  //! Bounds, wireframe and view geometry of a scene, with the state itself.
  static std::shared_ptr<const LoadedAsset>
  describe(std::shared_ptr<const ossia::scene_state> state);

  //! What turns the bytes of a file into a scene. The plug-in sets it to the
  //! Asset Loader's dispatch; tests set their own.
  using Parser = std::shared_ptr<const ossia::scene_state> (*)(
      std::string_view bytes, std::string_view filename);
  static void setParser(Parser p) noexcept;

private:
  AssetCache();
  std::map<QString, std::shared_ptr<const LoadedAsset>> m_assets;
  //! A null entry: loading.
};
}
