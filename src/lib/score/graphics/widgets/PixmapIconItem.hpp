#pragma once
#include <score/widgets/ApplicationStyle.hpp>

#include <QGraphicsPixmapItem>

#include <score_lib_base_export.h>

namespace score
{
//! Of a button in `item`: pressed as long as `item` holds the mouse
[[nodiscard]] SCORE_LIB_BASE_EXPORT ButtonTile
buttonTile(const QGraphicsItem& item, bool hovered) noexcept;

/**
 * @brief A pixmap which is an icon that can be pressed.
 */
class SCORE_LIB_BASE_EXPORT PixmapIconItem : public QGraphicsPixmapItem
{
public:
  PixmapIconItem(const QPixmap& pixmap, QGraphicsItem* parent);
  ~PixmapIconItem() override;

  //! As if it was pressed: what it shows is there
  void setHeld(bool held);

  void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
      override;

protected:
  void hoverEnterEvent(QGraphicsSceneHoverEvent* event) override;
  void hoverLeaveEvent(QGraphicsSceneHoverEvent* event) override;

private:
  bool m_hovered{};
  bool m_held{};
};
}
