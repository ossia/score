#pragma once
#include <Dataflow/CurveInlet.hpp>
#include <score/graphics/GraphicsLayout.hpp>
#include <score/graphics/RectItem.hpp>

#include <algorithm>

namespace oscr
{
//! Keep the native curve editor and its port in one width-filling row.
class CurveRow final : public score::EmptyRectItem, public score::FillsWidth
{
public:
  CurveRow(score::EmptyRectItem& row, QGraphicsItem& editor, QSizeF minimum)
      : score::EmptyRectItem{nullptr}
      , m_row{row}
      , m_editor{editor}
      , m_minimum{minimum}
  {
    setPos(row.pos());
    row.setParentItem(this);
    row.setPos(0., 0.);
    fillWidth(0.);
  }

  void fillWidth(qreal width) override
  {
    const auto left = m_editor.mapToItem(this, QPointF{}).x();
    const QSizeF size{std::max(m_minimum.width(), width - left - 10.), m_minimum.height()};
    if(size != m_editor.boundingRect().size())
    {
      Dataflow::setCurveItemRect(m_editor, QRectF{{}, size});
      m_row.fitChildrenRect();
    }
    fitChildrenRect();
  }

private:
  score::EmptyRectItem& m_row;
  QGraphicsItem& m_editor;
  QSizeF m_minimum;
};
}
