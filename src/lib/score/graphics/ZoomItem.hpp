#pragma once
#include <QGraphicsItem>

#include <score_lib_base_export.h>

#include <utility>
#include <vector>

#include <verdigris>

namespace score
{
class QGraphicsPixmapButton;
//! The zoom tools of a view of nodes, with the icons of those beside the document

class SCORE_LIB_BASE_EXPORT ZoomItem
    : public QObject
    , public QGraphicsItem
{
  W_OBJECT(ZoomItem)
public:
  ZoomItem(QGraphicsItem* parent);
  ~ZoomItem();

  QRectF boundingRect() const override;
  void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
      override;

  //! In the corner of the part of `area` which is shown, both in the
  //! coordinates of the parent. Smaller where it is low, then side by side.
  void keepIn(const QRectF& area, const QRectF& shown);
  //! What they take of the width of the area, with the space around them
  [[nodiscard]] double reach() const noexcept;

  void zoom() E_SIGNAL(SCORE_LIB_BASE_EXPORT, zoom)
  void dezoom() E_SIGNAL(SCORE_LIB_BASE_EXPORT, dezoom)
  void recenter() E_SIGNAL(SCORE_LIB_BASE_EXPORT, recenter)
  void rescale() E_SIGNAL(SCORE_LIB_BASE_EXPORT, rescale)

private:
  void loadIcons();
  void arrange(int rows, int icon);

  std::vector<std::pair<QGraphicsPixmapButton*, const char*>> m_buttons;
  int m_rows{1};
  int m_icon{};
};

}
