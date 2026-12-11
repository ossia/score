#include "Commands.hpp"

#include <score/model/path/PathSerialization.hpp>

namespace Gfx
{
SetSceneEditorScene::SetSceneEditorScene(
    const SceneEditor::Model& model, const SceneEditor::SceneData& scene)
    : m_path{model}
    , m_old{model.scene()}
    , m_new{scene}
{
}

SetSceneEditorScene::~SetSceneEditorScene() = default;

void SetSceneEditorScene::undo(const score::DocumentContext& ctx) const
{
  m_path.find(ctx).setScene(m_old);
}

void SetSceneEditorScene::redo(const score::DocumentContext& ctx) const
{
  m_path.find(ctx).setScene(m_new);
}

void SetSceneEditorScene::update(
    const SceneEditor::Model&, const SceneEditor::SceneData& scene)
{
  m_new = scene;
}

void SetSceneEditorScene::serializeImpl(DataStreamInput& stream) const
{
  stream << m_path << m_old << m_new;
}

void SetSceneEditorScene::deserializeImpl(DataStreamOutput& stream)
{
  stream >> m_path >> m_old >> m_new;
}
}
