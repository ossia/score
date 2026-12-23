#pragma once
#include <score/graphics/widgets/Constants.hpp>

#include <QGraphicsItem>
#include <QObject>
#include <QString>

#include <score_lib_base_export.h>

#include <verdigris>

namespace score
{

struct RightClickImpl;
template <typename T>
struct QGraphicsSliderBase : public QGraphicsItem
{
  QGraphicsSliderBase(QGraphicsItem* parent);
  ~QGraphicsSliderBase();

  bool isInHandle(QPointF p);
  double getHandleX() const;
  double getExecHandleX() const;
  QRectF sliderRect() const;
  QRectF handleRect() const;
  QRectF execHandleRect() const;

  void setRect(const QRectF& r);
  QRectF boundingRect() const override;

  //! Drawn right after the value: " dB", "%"
  void setSuffix(const QString& s)
  {
    m_suffix = s;
    update();
  }

  QRectF m_rect{defaultSliderSize};
  RightClickImpl* impl{};
  QString m_suffix;
};

}
