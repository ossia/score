#pragma once
#include <Process/GenericProcessFactory.hpp>
#include <Process/Process.hpp>

#include <Gfx/CommandFactory.hpp>

#include <Threedim/SceneEditor/AssetCache.hpp>
#include <Threedim/SceneEditor/Metadata.hpp>
#include <Threedim/SceneEditor/SceneData.hpp>

#include <optional>

class QImage;
namespace Gfx::SceneEditor
{
struct ViewRequest;

//! A scene as JSON: in a saved score, in a preset, on the clipboard.
QByteArray sceneToJson(const SceneData& scene);
//! Fields it does not know are skipped, those it does not find have their
//! default value; nothing when the text is not a scene.
std::optional<SceneData> sceneFromJson(const QByteArray& json);

/**
 * The picture of the editing view, taken where the score plays.
 *
 * While the score plays, what the Input nodes receive only exists in the
 * running render graph, on its device. The execution of the process puts a
 * view of its output there, and the editor asks it for its picture instead of
 * drawing the scene of the document on its own: it then shows what goes out,
 * live content included. Only while the process itself plays: its interval
 * may not have started, be over, or be paused.
 */
struct LiveView
{
  virtual ~LiveView();
  //! Whether the process plays now: there is no picture otherwise.
  virtual bool running() = 0;
  //! The latest picture of this view; null until there is one. Asking is
  //! what makes the next one: a view nobody asks is not rendered.
  virtual QImage render(const ViewRequest& request) = 0;
};

/**
 * A scene made by hand: primitives, lights and cameras placed in a 3D view,
 * sent out as scene graph nodes for the Scene Preprocessor and the renderers.
 * The document is a SceneData; it is edited in the editor window (Editor.hpp)
 * and every edit goes through the SetScene command.
 */
class Model final : public Process::ProcessModel
{
  SCORE_SERIALIZE_FRIENDS
  PROCESS_METADATA_IMPL(Gfx::SceneEditor::Model)
  W_OBJECT(Model)

public:
  Model(const TimeVal& duration, const Id<Process::ProcessModel>& id, QObject* parent);

  template <typename Impl>
  Model(Impl& vis, QObject* parent)
      : Process::ProcessModel{vis, parent}
  {
    vis.writeTo(*this);
    init();
  }

  ~Model() override;

  //! The files of the Asset nodes: collected, relinked and archived with
  //! the project like those of the other processes.
  void mapExternalFiles(Process::ExternalFileMap& map) override;

  const SceneData& scene() const noexcept { return m_scene; }
  void setScene(const SceneData& scene);
  void sceneChanged() W_SIGNAL(sceneChanged);

  /**
   * The inlet of an Input node; null when the node is not one.
   *
   * Each Input node of the scene has one inlet, whose id is made from the id
   * of the node: a node that is renamed, moved in the tree or put under
   * another parent keeps its inlet and its cables, and a node that comes
   * back (undo) gets the inlet it had.
   */
  Process::Inlet* inputInlet(int32_t node) const noexcept;
  static Id<Process::Port> inputInletId(int32_t node) noexcept
  {
    return Id<Process::Port>{10000 + node};
  }

  //! Set by the execution of the process while the score plays, null
  //! otherwise. GUI thread.
  LiveView* liveView() const noexcept { return m_liveView; }
  void setLiveView(LiveView* v);
  void liveViewChanged() W_SIGNAL(liveViewChanged);

  //! A preset is the whole scene.
  void loadPreset(const Process::Preset& preset) override;
  Process::Preset savePreset() const noexcept override;
  bool presetChangesPorts(const Process::Preset& preset) const noexcept override;

private:
  void init();
  //! Makes the inlets those of the Input nodes of the scene, in their order.
  //! removeCables: the cables of the inlets that go away go with them.
  void syncInlets(bool removeCables);
  //! Keeps the files the Asset nodes show, and lets go of the others.
  void holdAssets();
  QString prettyName() const noexcept override;

  SceneData m_scene;
  std::vector<std::shared_ptr<const LoadedAsset>> m_assets;
  //! None outside of a document.
  std::optional<AssetPaths> m_files;
  LiveView* m_liveView{};
};

using ProcessFactory = Process::ProcessFactory_T<Gfx::SceneEditor::Model>;
}
