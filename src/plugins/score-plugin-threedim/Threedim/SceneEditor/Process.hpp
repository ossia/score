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

private:
  void init();
  QString prettyName() const noexcept override;

  SceneData m_scene;
};

using ProcessFactory = Process::ProcessFactory_T<Gfx::SceneEditor::Model>;
}
