#pragma once
#include <score/graphics/GraphicsLayout.hpp>
#include <score/graphics/RectItem.hpp>
#include <score/graphics/widgets/QGraphicsLineEdit.hpp>

#include <algorithm>

namespace oscr
{
//! The row of a control whose line edit wraps its text (halp's dynamic_size),
//! e.g. an expression: the editor takes the width of the column it is in,
//! never less than the width it was made with.
class LineEditRow final
    : public score::EmptyRectItem
    , public score::FillsWidth
{
public:
  LineEditRow(QGraphicsItem& row, score::QGraphicsLineEdit& edit)
      : score::EmptyRectItem{nullptr}
      , m_row{row}
      , m_edit{edit}
      , m_minWidth{edit.textWidth()}
  {
    setPos(row.pos());
    row.setParentItem(this);
    row.setPos(0., 0.);
    fitChildrenRect();
  }

  void fillWidth(qreal width) override
  {
    const qreal left = m_edit.mapToItem(this, QPointF{}).x();
    const qreal w = std::max(m_minWidth, width - left);
    if(w == m_edit.textWidth())
      return;
    m_edit.setTextWidth(w);
    if(auto row = dynamic_cast<score::EmptyRectItem*>(&m_row))
      row->fitChildrenRect();
    fitChildrenRect();
  }

private:
  QGraphicsItem& m_row;
  score::QGraphicsLineEdit& m_edit;
  qreal m_minWidth{};
};
}
