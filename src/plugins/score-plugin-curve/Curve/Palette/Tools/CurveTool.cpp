// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "CurveTool.hpp"

#include <Curve/Palette/CurvePalette.hpp>

#include <score/statemachine/GraphicsSceneTool.hpp>

namespace Curve
{
CurveTool::CurveTool(const Curve::ToolPalette& csm)
    : GraphicsSceneTool<Curve::Point>{csm.scene()}
    , m_parentSM{csm}
{
}

const score::DocumentContext& CurveTool::context() const noexcept
{
  return m_parentSM.presenter().context();
}

score::SelectionStack& CurveTool::selectionStack() const noexcept
{
  return m_parentSM.selectionStack();
}

bool CurveTool::picksNearest() const noexcept
{
  return m_parentSM.presenter().picksNearest();
}

QGraphicsItem* CurveTool::itemUnderMouse(QPointF scenePoint) const
{
  if(picksNearest())
    return m_parentSM.presenter().pick(scenePoint);
  return GraphicsSceneTool::itemUnderMouse(scenePoint);
}
}
