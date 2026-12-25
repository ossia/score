#pragma once
#include <score/graphics/TypeInWidget.hpp>
#include <score/graphics/widgets/Constants.hpp>
#include <score/graphics/widgets/QGraphicsSpinbox.hpp>

#include <ossia-qt/value_metatypes.hpp>

#include <QGraphicsItem>
#include <QObject>

#include <score_lib_base_export.h>

#include <verdigris>

namespace score
{
class SCORE_LIB_BASE_EXPORT QGraphicsXYZChooser final
    : public QObject
    , public QGraphicsItem
{
  W_OBJECT(QGraphicsXYZChooser)
  SCORE_GRAPHICS_ITEM_TYPE(280)
  QRectF m_rect{0., 0., 140., 100.};

private:
  ossia::vec3f m_value{}, m_min{}, m_max{}, m_init{};
  ossia::vec3f prev_v{};
  bool m_grab{};

public:
  explicit QGraphicsXYZChooser(QGraphicsItem* parent);
  ~QGraphicsXYZChooser();

  void setPoint(const QPointF& r);
  void setValue(ossia::vec3f v);
  void setRange(
      ossia::vec3f min = {0.f, 0.f, 0.f}, ossia::vec3f max = {1.f, 1.f, 1.f},
      ossia::vec3f init = {});
  ossia::vec3f value() const;

  bool moving = false;

public:
  void sliderMoved() E_SIGNAL(SCORE_LIB_BASE_EXPORT, sliderMoved)
  void sliderReleased() E_SIGNAL(SCORE_LIB_BASE_EXPORT, sliderReleased)

private:
  //! Right-click: three boxes to type x, y and z into, the way a right-click
  //! puts one box on a slider. See QGraphicsXYChooser.
  void showTypeIn(QPointF scenePos);
  QPointer<QGraphicsProxyWidget> m_typeIn;

  //! Drag position -> the normalized components it drives. `link`: a drag on
  //! the z strip carries x and y with it.
  void trackDrag(QPointF p, bool link) noexcept;
  void rescale() noexcept;
  ossia::vec3f scaledValue(float x, float y, float z) const noexcept;
  void mouseDoubleClickEvent(QGraphicsSceneMouseEvent* event) override;
  void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseMoveEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;
  bool sceneEvent(QEvent* event) override;
  QRectF boundingRect() const override;
  void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
      override;
};
}
