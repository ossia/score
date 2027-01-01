#pragma once
#include <State/Address.hpp>

#include <score/command/Command.hpp>
#include <score/model/path/Path.hpp>

#include <Dataflow/Commands/CableHelpers.hpp>

#include <Gfx/CommandFactory.hpp>

#include <Threedim/SceneEditor/Process.hpp>

#include <vector>

namespace Gfx
{
/**
 * Replaces the scene of a Scene Editor: every edit made in its window is one
 * of these (add, delete, move, rename, change a property). Ongoing, it
 * follows a drag: the scene before the drag is kept, the scene after is
 * updated as the mouse moves, and the whole drag is one undo step.
 */
class SetSceneEditorScene final : public score::Command
{
  SCORE_COMMAND_DECL(CommandFactoryName(), SetSceneEditorScene, "Edit a scene")

public:
  SetSceneEditorScene(const SceneEditor::Model& model, const SceneEditor::SceneData& scene);
  ~SetSceneEditorScene() override;

  void undo(const score::DocumentContext& ctx) const override;
  void redo(const score::DocumentContext& ctx) const override;
  void update(const SceneEditor::Model& model, const SceneEditor::SceneData& scene);

private:
  void serializeImpl(DataStreamInput& stream) const override;
  void deserializeImpl(DataStreamOutput& stream) override;

  Path<SceneEditor::Model> m_path;
  SceneEditor::SceneData m_old, m_new;
  //! The cables of the inlets of the Input nodes this edit removes: taken
  //! away with them, put back when it is undone.
  Dataflow::SerializedCables m_cables;

  //! What the user set on those inlets.
  struct InletSettings
  {
    int32_t node{};
    bool scriptable{};
    QString exposed;
    State::AddressAccessor address;
  };
  std::vector<InletSettings> m_inlets;
};
}
