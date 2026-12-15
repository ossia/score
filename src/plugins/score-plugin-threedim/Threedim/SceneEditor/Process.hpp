#pragma once
#include <Process/GenericProcessFactory.hpp>
#include <Process/Process.hpp>

#include <Gfx/CommandFactory.hpp>

#include <Threedim/SceneEditor/Metadata.hpp>
#include <Threedim/SceneEditor/SceneData.hpp>

namespace Gfx::SceneEditor
{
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

private:
  void init();
  //! Makes the inlets those of the Input nodes of the scene, in their order.
  //! removeCables: the cables of the inlets that go away go with them.
  void syncInlets(bool removeCables);
  QString prettyName() const noexcept override;

  SceneData m_scene;
};

using ProcessFactory = Process::ProcessFactory_T<Gfx::SceneEditor::Model>;
}
