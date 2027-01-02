#pragma once
#include <score_plugin_scenario_export.h>
#include <Process/ZoomHelper.hpp>

#include <score/graphics/RectItem.hpp>

#include <QPoint>
#include <QPointF>

#include <vector>

class QPixmap;
class QMenu;
class QGraphicsItem;
class QObject;
namespace Process
{
struct Context;
class ProcessModel;
class LayerPresenter;
class LayerView;
class LayerFactory;
class LayerContextMenuManager;
class GraphicsShapeItem;
}

namespace Scenario
{
class LayerRectItem : public score::ResizeableItem
{
public:
  LayerRectItem(QGraphicsItem* parent);

  void setSize(const QSizeF& r);
  void setWidth(qreal r);
  void setHeight(qreal r);
  QSizeF size() const noexcept;

private:
  QRectF boundingRect() const override;

  void paint(QPainter* painter, const QStyleOptionGraphicsItem* option, QWidget* widget)
      override;

  void hoverEnterEvent(QGraphicsSceneHoverEvent* event) override;
  void hoverLeaveEvent(QGraphicsSceneHoverEvent* event) override;
  void mousePressEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseMoveEvent(QGraphicsSceneMouseEvent* event) override;
  void mouseReleaseEvent(QGraphicsSceneMouseEvent* event) override;

private:
  QSizeF m_size{};
};

class LayerData
{
public:
  struct Layer
  {
    Process::LayerPresenter* presenter{};
    Scenario::LayerRectItem* container{};
    Process::LayerView* view{};
  };
  LayerData() noexcept = default;
  LayerData(const LayerData&) = delete;
  LayerData(LayerData&&) noexcept = default;
  LayerData& operator=(const LayerData&) = delete;
  LayerData& operator=(LayerData&&) noexcept = default;
  LayerData(const Process::ProcessModel* m);

  SCORE_PLUGIN_SCENARIO_TEST_EXPORT Process::LayerPresenter* mainPresenter() const noexcept;
  SCORE_PLUGIN_SCENARIO_EXPORT Process::LayerView* mainView() const noexcept;

  void cleanup();
  void addView(
      Process::LayerFactory& factory, ZoomRatio zoomRatio,
      const Process::Context& context, QGraphicsItem* parentItem, QObject* parent);
  void setupView(
      Layer& layer, int idx, qreal parentWidth, qreal parent_default_width, qreal w,
      qreal h);

  std::size_t count() const noexcept { return m_layers.size(); }
  void removeView(int i);

  // Presenter API
  bool focused() const;
  void setFocus(bool focus) const;
  void on_focusChanged() const;

  void setFullView() const;

  void setWidth(qreal width, qreal defaultWidth);
  void setHeight(qreal height) const;
  //! How much of the width is drawn, whatever the width is
  void setVisibleWidth(qreal width);

  void putToFront() const;
  void putBehind() const;

  void on_zoomRatioChanged(
      const Process::Context& lst, ZoomRatio r, qreal parentWidth,
      qreal parent_default_width, qreal slot_height, QGraphicsItem* parentItem,
      QObject* parent);

  void updateLoops(
      const Process::Context& lst, ZoomRatio r, qreal parentWidth,
      qreal parent_default_width, qreal slot_height, QGraphicsItem* parentItem,
      QObject* parent);

  void parentGeometryChanged() const;

  void fillContextMenu(
      QMenu& m, QPoint pos, QPointF scenepos,
      const Process::LayerContextMenuManager& mgr) const;

  Process::GraphicsShapeItem* makeSlotHeaderDelegate() const;

  // View API
  /*
  void updatePositions(qreal y, qreal instancewidth);

  void updateXPositions(qreal instancewidth) const;

  void updateContainerWidths(qreal w) const;
*/
  void updateYPositions(qreal y);

  void updateContainerHeights(qreal h) const;

  void updateStartOffset(double x) const;
  void updateLayerWidth(const Layer& layer) const;
  //! The last pass, at the end of what is shown
  void cutLast(qreal width);

  void update() const;

  void setZValue(qreal z) const;

  //! What is seen of the process in its slot; of a long slot, in the window
  SCORE_PLUGIN_SCENARIO_TEST_EXPORT QPixmap pixmap() const noexcept;

  const Process::ProcessModel& model() const noexcept { return *m_model; }

  //! Layers made with the factory's full view (LayerFactory::makeFullView):
  //! the process shown alone in the main view.
  void setProcessFullView(bool b) noexcept { m_processFullView = b; }

  //! See LayerPresenter::setContentFirst
  void setContentFirst(bool b) noexcept { m_contentFirst = b; }

  const std::vector<Layer>& layers() const noexcept { return m_layers; }

  static void disconnect(const Process::ProcessModel& proc, QObject& intervalPresenter);

private:
  const Process::ProcessModel* m_model{};

  std::vector<Layer> m_layers;
  qreal m_slotY{};
  qreal m_width{};
  qreal m_defaultWidth{};
  qreal m_visibleWidth{-1.};
  bool m_processFullView{};
  bool m_contentFirst{};
};

}
