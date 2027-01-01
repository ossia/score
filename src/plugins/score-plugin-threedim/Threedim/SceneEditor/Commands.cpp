#include "Commands.hpp"

#include <Process/Dataflow/Port.hpp>

#include <score/document/DocumentInterface.hpp>
#include <score/model/path/PathSerialization.hpp>

#include <core/document/Document.hpp>

#include <algorithm>

namespace Gfx
{
SetSceneEditorScene::SetSceneEditorScene(
    const SceneEditor::Model& model, const SceneEditor::SceneData& scene)
    : m_path{model}
    , m_old{model.scene()}
    , m_new{scene}
{
  QObjectList gone;
  const auto kept = m_new.inputs();
  for(int32_t node : m_old.inputs())
    if(std::find(kept.begin(), kept.end(), node) == kept.end())
      if(auto* inlet = model.inputInlet(node))
      {
        gone.push_back(inlet);
        m_inlets.push_back(
            {.node = node,
             .scriptable = inlet->scriptable(),
             .exposed = inlet->exposed(),
             .address = inlet->address()});
      }
  if(!gone.empty())
    if(auto* doc = score::IDocument::try_documentFromObject(model))
      m_cables = Dataflow::saveCables(gone, doc->context());
}

SetSceneEditorScene::~SetSceneEditorScene() = default;

void SetSceneEditorScene::undo(const score::DocumentContext& ctx) const
{
  auto& model = m_path.find(ctx);
  model.setScene(m_old);
  // The inlets are back, under the ids they had.
  for(const auto& s : m_inlets)
  {
    if(auto* inlet = model.inputInlet(s.node))
    {
      if(inlet->exposed() != s.exposed)
        inlet->setExposed(s.exposed);
      inlet->setScriptable(s.scriptable);
      inlet->setAddress(s.address);
    }
  }
  if(!m_cables.empty())
    (void)Dataflow::restoreCables(m_cables, ctx);
}

void SetSceneEditorScene::redo(const score::DocumentContext& ctx) const
{
  if(!m_cables.empty())
    Dataflow::removeCables(m_cables, ctx);
  m_path.find(ctx).setScene(m_new);
}

void SetSceneEditorScene::update(
    const SceneEditor::Model&, const SceneEditor::SceneData& scene)
{
  m_new = scene;
}

void SetSceneEditorScene::serializeImpl(DataStreamInput& stream) const
{
  stream << m_path << m_old << m_new << m_cables << (int32_t)m_inlets.size();
  for(const auto& s : m_inlets)
    stream << s.node << s.scriptable << s.exposed << s.address;
}

void SetSceneEditorScene::deserializeImpl(DataStreamOutput& stream)
{
  stream >> m_path >> m_old >> m_new >> m_cables;
  int32_t inlets{};
  stream >> inlets;
  m_inlets.resize(inlets);
  for(auto& s : m_inlets)
    stream >> s.node >> s.scriptable >> s.exposed >> s.address;
}
}
